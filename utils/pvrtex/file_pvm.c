/* KallistiOS ##version##
   Offline PVM texture archive import. Encoded image data stays opaque. */
#include "file_pvm.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
	PVM_NAMES = 1, PVM_CATEGORY = 2, PVM_STATUS = 4, PVM_GLOBAL = 8,
	PVM_TEXTURES = 0x100, PVM_BANK = 0x400, PVM_PALETTES = 0x800
};

typedef struct {
	const uint8_t *data;
	size_t size;
} Span;

typedef struct {
	Span name, chunk;
} Palette;

typedef struct {
	unsigned flags, count, stride, textures;
	const uint8_t *table;
	Span *images;
	Palette *palettes;
	size_t palette_count;
} Archive;

static unsigned le16(const uint8_t *p) {
	return p[0] | (unsigned)p[1] << 8;
}

static uint32_t le32(const uint8_t *p) {
	return le16(p) | (uint32_t)le16(p + 2) << 16;
}

static const char *read_table(Archive *a, const uint8_t *data, size_t len) {
	if (len < 4)
		return "short PVMH header";
	unsigned flags = le16(data);
	a->flags = flags;
	a->count = le16(data + 2);
	a->table = data + 4;
	/* The palette bank shares the index word, even in bank-only archives. */
	a->stride = 2 + ((flags & PVM_NAMES) ? 28 : 0)
		+ ((flags & PVM_CATEGORY) ? 2 : 0) + ((flags & PVM_STATUS) ? 2 : 0)
		+ ((flags & (PVM_GLOBAL | PVM_BANK)) ? 4 : 0);
	if (flags & ~0x1fffU)
		return "unsupported PVMH flags";
	if (a->count > (len - 4) / a->stride)
		return "short PVMH entry table";
	if (!a->count)
		return NULL;

	a->images = calloc(a->count, sizeof(*a->images));
	if (!a->images)
		return "out of memory";

	/* Table order is the model's texture list. IDs index the physical PVRTs. */
	for (unsigned i = 0; i < a->count; i++) {
		unsigned id = le16(a->table + i * a->stride);
		if (id >= a->count || a->images[id].size)
			return "invalid or repeated texture ID";
		a->images[id].size = 1;  /* Visited until replaced by the actual chunk. */
	}
	return NULL;
}

static const char *parse(Archive *a, const uint8_t *p, size_t left) {
	Span name = {0};
	size_t capacity = 0;

	while (left) {
		if (left < 8 || le32(p + 4) > left - 8)
			return "truncated chunk";
		/* Length includes any padding before the following chunk. */
		size_t len = le32(p + 4);
		Span chunk = {p, len + 8};
		const uint8_t *data = p + 8;
		p += chunk.size;
		left -= chunk.size;

		if (!memcmp(chunk.data, "COMM", 4))
			continue;
		if (!memcmp(chunk.data, "PVMH", 4)) {
			if (a->table)
				return "duplicate PVMH";
			const char *error = read_table(a, data, len);
			if (error)
				return error;
		} else if (!a->table) {
			return "expected PVMH";
		} else if (!memcmp(chunk.data, "PVRT", 4)) {
			if (a->textures == a->count)
				return "too many textures";
			if (len <= 8 || !le16(data + 4) || !le16(data + 6))
				return "invalid PVRT header or empty texture";
			a->images[a->textures++] = chunk;
		} else if (!memcmp(chunk.data, "PVPN", 4)) {
			if (name.data || a->textures)
				return "misplaced palette name";
			name = (Span){data, len};
		} else if (!memcmp(chunk.data, "PVPL", 4)) {
			if (a->textures || len < 8)
				return "misplaced or short palette";
			unsigned format = le16(data), bank = le16(data + 2);
			unsigned start = le16(data + 4), count = le16(data + 6);
			/* ARGB8888 appears as palette mode 3 or texture category 6. */
			unsigned bytes = (format == 3 || format == 6) ? 4 : 2;
			if ((format > 3 && format != 6) || bank >= 64 || !count
					|| bank * 16 + start + count > 1024 || count > (len - 8) / bytes)
				return "invalid palette range or format";
			if (a->palette_count == capacity) {
				if (capacity > SIZE_MAX / 2 / sizeof(Palette))
					return "too many palettes";
				capacity = capacity ? 2 * capacity : 4;
				Palette *items = realloc(a->palettes, capacity * sizeof(*items));
				if (!items)
					return "out of memory";
				a->palettes = items;
			}
			a->palettes[a->palette_count++] = (Palette){name, chunk};
			name = (Span){0};
		}
		/* Other chunks carry authoring data or application extensions. */
	}
	if (!a->table)
		return "missing PVMH";
	if (name.data || ((a->flags & PVM_PALETTES) && !a->palette_count))
		return "missing palette";
	if ((a->textures || (a->flags & PVM_TEXTURES)) && a->textures != a->count)
		return "texture count mismatch";
	return NULL;
}

/* Names are bytes in the source tool's encoding. Escape non-ASCII bytes
   individually so callers can recover them without guessing a code page. */
static void json_name(FILE *out, Span name) {
	if (!name.data)
		return;
	fputs(", \"name\":\"", out);
	for (size_t i = 0; i < name.size && name.data[i]; i++) {
		unsigned c = name.data[i];
		if (c < 32 || c >= 127 || c == '"' || c == '\\')
			fprintf(out, "\\u%04x", c);
		else
			fputc(c, out);
	}
	fputc('"', out);
}

static void manifest(FILE *out, const Archive *a) {
	fprintf(out, "{\"flags\":%u, \"textures\":[", a->flags);
	for (unsigned i = 0; i < a->count; i++) {
		const uint8_t *row = a->table + a->stride * i;
		unsigned id = le16(row);
		fprintf(out, "%s\n  {\"slot\":%u, \"id\":%u", i ? "," : "", i, id);
		row += 2;
		if (a->flags & PVM_NAMES) {
			json_name(out, (Span){row, 28});
			row += 28;
		}
		if (a->flags & PVM_CATEGORY) {
			fprintf(out, ", \"category\":%u", le16(row));
			row += 2;
		}
		if (a->flags & PVM_STATUS) {
			fprintf(out, ", \"status\":%u", le16(row));
			row += 2;
		}
		if (a->flags & (PVM_GLOBAL | PVM_BANK)) {
			uint32_t index = le32(row);
			if (a->flags & PVM_BANK) {
				fprintf(out, ", \"bank\":%u", index >> 26);
				index &= 0x03ffffff;
			}
			if (a->flags & PVM_GLOBAL)
				fprintf(out, ", \"global_index\":%u", index);
		}
		if (a->textures) {
			const uint8_t *data = a->images[id].data + 8;
			fprintf(out, ", \"file\":\"%05u.pvr\", \"format\":%u, \"width\":%u, \"height\":%u",
			        id, le32(data), le16(data + 4), le16(data + 6));
		}
		fputc('}', out);
	}
	fputs("\n], \"palettes\":[", out);
	for (size_t i = 0; i < a->palette_count; i++) {
		const uint8_t *data = a->palettes[i].chunk.data + 8;
		fprintf(out, "%s\n  {\"file\":\"%05zu.pvp\", \"format\":%u, \"bank\":%u, "
		        "\"offset\":%u, \"count\":%u", i ? "," : "", i, le16(data),
		        le16(data + 2), le16(data + 4), le16(data + 6));
		json_name(out, a->palettes[i].name);
		fputc('}', out);
	}
	fputs("\n]}\n", out);
}

static void filename(char *path, size_t capacity, const char *dir, const Archive *a, size_t i) {
	if (i < a->textures)
		snprintf(path, capacity, "%s/%05zu.pvr", dir, i);
	else if (i - a->textures < a->palette_count)
		snprintf(path, capacity, "%s/%05zu.pvp", dir, i - a->textures);
	else
		snprintf(path, capacity, "%s/manifest.json", dir);
}

static bool extract(const Archive *a, const char *dir) {
	if (a->count && !a->textures) {
		fprintf(stderr, "PVM has no embedded textures. Use --pvm-list for metadata.\n");
		return false;
	}
	/* Numeric names only. Never use a name from the archive as a path. */
	size_t capacity = strlen(dir) + 32;
	char *path = malloc(capacity);
	if (!path) {
		fprintf(stderr, "Out of memory preparing PVM output\n");
		return false;
	}
	if (mkdir(dir, 0700)) {
		perror(dir);
		free(path);
		return false;
	}
	size_t created = 0, total = a->textures + a->palette_count;
	while (created <= total) {
		size_t i = created;
		filename(path, capacity, dir, a, i);
		FILE *out = fopen(path, "wbx");
		if (!out) {
			perror(path);
			goto fail;
		}
		created++;
		bool ok;
		if (i == total) {
			manifest(out, a);
			ok = !ferror(out);
		} else {
			Span chunk = i < a->textures ? a->images[i] : a->palettes[i - a->textures].chunk;
			ok = fwrite(chunk.data, 1, chunk.size, out) == chunk.size;
		}
		if (fclose(out) || !ok) {
			fprintf(stderr, "Could not write %s\n", path);
			goto fail;
		}
	}
	free(path);
	return true;
fail:
	while (created) {
		filename(path, capacity, dir, a, --created);
		remove(path);
	}
	rmdir(dir);
	free(path);
	return false;
}

int pvm_import(const char *archive, const char *directory) {
	FILE *in = fopen(archive, "rb");
	if (!in) {
		perror(archive);
		return 1;
	}
	Archive a = {0};
	int result = 1;
	uint8_t *data = NULL;
	long size;
	if (fseek(in, 0, SEEK_END) || (size = ftell(in)) < 0 || fseek(in, 0, SEEK_SET)
			|| !(data = malloc(size ? (size_t)size : 1)) || fread(data, 1, size, in) != (size_t)size) {
		fprintf(stderr, "Could not read %s\n", archive);
		goto done;
	}
	const char *error = parse(&a, data, size);
	if (error)
		fprintf(stderr, "%s: %s\n", archive, error);
	else if (directory)
		result = !extract(&a, directory);
	else {
		manifest(stdout, &a);
		result = fflush(stdout) || ferror(stdout);
	}
done:
	fclose(in);
	free(a.palettes);
	free(a.images);
	free(data);
	return result;
}
