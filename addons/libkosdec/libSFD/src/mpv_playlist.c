/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_mpv_playlist.h>
#include "mpeg_internal.h"
#include "player_disc_internal.h"
#include "mpv_playlist_internal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#define FILES KOSDEC_SFD_MPV_PLAYLIST_MAX_FILES

struct entry {
    file_t fd;
    uint32_t offset, bytes, video_bytes;
    bool vfs;
};

struct kosdec_sfd_mpv_playlist {
    struct kosdec_sfd_player *player;
    struct kosdec_sfd_disc_file *source, *next;
    struct entry slots[FILES], current;
    size_t head, count, frames;
    uint64_t pts;
    int error, prefetch_error;
    bool running, ended, repeat, released, closing, borrowed;
    bool prepared, counted, owns_current;
};

size_t kosdec_sfd_mpv_playlist_workspace_size(void) {
    return sizeof(struct kosdec_sfd_mpv_playlist);
}

size_t kosdec_sfd_mpv_playlist_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_mpv_playlist);
}

struct kosdec_sfd_mpv_playlist *kosdec_sfd_mpv_playlist_init(void *workspace, size_t bytes,
    struct kosdec_sfd_player *player, struct kosdec_sfd_disc_file *first,
    struct kosdec_sfd_disc_file *next) {
    if(!workspace || bytes < sizeof(struct kosdec_sfd_mpv_playlist) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_mpv_playlist) ||
       first == next || !kosdec_sfd_private_disc_idle(first) || !kosdec_sfd_private_disc_idle(next) ||
       kosdec_sfd_private_file_ready(player, "/cd") != KOSDEC_SFD_PLAYER_OK)
        return NULL;
    struct kosdec_sfd_player_info status;
    kosdec_sfd_player_get_info(player, &status);
    if(status.state != KOSDEC_SFD_PLAYER_STOPPED)
        return NULL;
    struct kosdec_sfd_mpv_playlist *p = workspace;
    *p = (struct kosdec_sfd_mpv_playlist){.player = player, .source = first, .next = next};
    return p;
}

static int io_error(void) {
    return errno ? errno : EIO;
}

static int read_at(const struct entry *entry, uint32_t offset, uint8_t *output, size_t bytes) {
    uint32_t position = entry->offset + offset;
    if(fs_seek64(entry->fd, position, SEEK_SET) != position)
        return io_error();
    while(bytes) {
        ssize_t n = fs_read(entry->fd, output, bytes);
        if(n <= 0)
            return n < 0 ? io_error() : EBADMSG;
        output += n;
        bytes -= n;
    }
    return 0;
}

static int inspect(struct entry *entry) {
    static const uint8_t start[] = {0, 0, 1, 0xb3};
    static const uint8_t end[] = {0, 0, 1, 0xb7};
    static const char marker[] = KOSDEC_SFD_MPV_METADATA_MARKER;
    uint8_t header[12], tail[sizeof(marker)];
    if(entry->bytes < sizeof(header) + sizeof(end))
        return EBADMSG;
    int error = read_at(entry, 0, header, sizeof(header));
    if(error)
        return error;
    if(memcmp(header, start, sizeof(start)))
        return EBADMSG;
    unsigned width = header[4] * 16u + (header[5] >> 4);
    unsigned height = (header[5] & 15u) * 256u + header[6];
    unsigned rate = header[7] & 15u;
    if(width != 320 || height != 240 || (rate != 4 && rate != 5) || (header[11] & 3u))
        return ENOTSUP;
    entry->video_bytes = entry->bytes;
    if(entry->bytes >= sizeof(header) + 2 * sizeof(end) + KOSDEC_SFD_MPV_METADATA_BYTES) {
        error = read_at(entry, entry->bytes - sizeof(tail), tail, sizeof(tail));
        if(error)
            return error;
        if(!memcmp(tail, marker, sizeof(marker))) {
            entry->video_bytes -= KOSDEC_SFD_MPV_METADATA_BYTES + sizeof(end);
            error = read_at(entry, entry->video_bytes, tail, sizeof(end) + 4);
            static const uint8_t zero[4];
            if(error || memcmp(tail, end, sizeof(end)) || memcmp(tail + sizeof(end), zero, 4))
                return error ? error : EBADMSG;
        }
    }
    error = read_at(entry, entry->video_bytes - sizeof(end), tail, sizeof(end));
    return error ? error : memcmp(tail, end, sizeof(end)) ? EBADMSG : 0;
}

size_t kosdec_sfd_mpv_playlist_count(const struct kosdec_sfd_mpv_playlist *p) {
    return p ? p->count + p->counted : 0;
}

static void append(struct kosdec_sfd_mpv_playlist *p, struct entry entry) {
    p->slots[(p->head + p->count) % FILES] = entry;
    ++p->count;
}

int kosdec_sfd_private_mpv_entry_ready(const struct kosdec_sfd_mpv_playlist *p) {
    if(!p)
        return EINVAL;
    if(p->closing || p->ended || p->error)
        return EBUSY;
    return kosdec_sfd_mpv_playlist_count(p) == FILES ? ENOSPC : 0;
}

static int open_vfs(const char *path, file_t *out, uint32_t *bytes) {
    file_t fd = fs_open(path, O_RDONLY);
    if(fd == FILEHND_INVALID)
        return io_error();
    int64_t length = fs_total64(fd);
    if(length <= 0 || (uint64_t)length > UINT32_MAX) {
        int error = length < 0 ? io_error() : !length ? ENODATA : EFBIG;
        (void)fs_close(fd);
        return error;
    }
    *out = fd;
    *bytes = (uint32_t)length;
    return 0;
}

int kosdec_sfd_private_mpv_entry_range(struct kosdec_sfd_mpv_playlist *p, const char *path,
    const struct kosdec_sfd_mpv_range *range, bool vfs) {
    struct entry entry = {.vfs = vfs};
    int error = vfs ? open_vfs(path, &entry.fd, &entry.bytes) :
        kosdec_sfd_private_disc_open(path, &entry.fd, &entry.bytes);
    if(error)
        return error;
    if(range) {
        if(entry.bytes != range->archive_bytes || range->offset > entry.bytes ||
           range->bytes > entry.bytes - range->offset) {
            (void)fs_close(entry.fd);
            return ESTALE;
        }
        entry.offset = range->offset;
        entry.bytes = range->bytes;
    }
    error = inspect(&entry);
    if(error) {
        (void)fs_close(entry.fd);
        return error;
    }
    append(p, entry);
    return 0;
}

static int entry_file(struct kosdec_sfd_mpv_playlist *p, const char *path, bool vfs) {
    if(!path || !*path)
        return EINVAL;
    int error = kosdec_sfd_private_mpv_entry_ready(p);
    return error ? error : kosdec_sfd_private_mpv_entry_range(p, path, NULL, vfs);
}

int kosdec_sfd_mpv_playlist_entry_file(struct kosdec_sfd_mpv_playlist *p, const char *path) {
    return entry_file(p, path, false);
}

int kosdec_sfd_mpv_playlist_entry_vfs_file(struct kosdec_sfd_mpv_playlist *p, const char *path) {
    return entry_file(p, path, true);
}

bool kosdec_sfd_mpv_playlist_set_repeat(struct kosdec_sfd_mpv_playlist *p, bool repeat) {
    if(!p || p->closing || p->ended || p->error)
        return false;
    p->repeat = repeat;
    return true;
}

static int prepare(struct kosdec_sfd_mpv_playlist *p) {
    if(p->prepared)
        return 0;
    struct entry *entry = &p->slots[p->head];
    if(fs_seek64(entry->fd, entry->offset, SEEK_SET) != entry->offset)
        return io_error();
    if(entry->vfs)
        kosdec_sfd_private_disc_attach_vfs(p->next, entry->fd, entry->bytes);
    else if(entry->offset)
        kosdec_sfd_private_disc_attach_range(p->next, entry->fd, entry->bytes);
    else
        kosdec_sfd_private_disc_attach(p->next, entry->fd, entry->bytes, false);
    p->prepared = true;
    return 0;
}

static int advance(struct kosdec_sfd_mpv_playlist *p) {
    if(p->prefetch_error)
        return p->prefetch_error;
    int error = prepare(p);
    if(error)
        return error;
    struct entry entry = p->slots[p->head];
    enum kosdec_sfd_player_result r = kosdec_sfd_private_start_mpv(p->player, p->next,
        &kosdec_sfd_private_disc_ops, entry.video_bytes, p->pts);
    if(r != KOSDEC_SFD_PLAYER_OK)
        return r == KOSDEC_SFD_PLAYER_ERROR ? io_error() : EBUSY;
    struct kosdec_sfd_disc_file *old = p->source;
    p->source = p->next;
    p->next = old;
    p->prepared = false;
    p->current = entry;
    p->owns_current = p->counted = true;
    p->head = (p->head + 1) % FILES;
    --p->count;
    return 0;
}

int kosdec_sfd_mpv_playlist_start(struct kosdec_sfd_mpv_playlist *p) {
    if(!p)
        return EINVAL;
    if(p->running || p->closing || p->ended || p->error)
        return EBUSY;
    int error = p->count ? advance(p) : 0;
    p->running = !error;
    return error;
}

int kosdec_sfd_mpv_playlist_start_repeat(struct kosdec_sfd_mpv_playlist *p, const char *path) {
    if(!p || !path || !*path)
        return EINVAL;
    if(p->running || p->count || p->closing || p->ended || p->error) {
        int error = kosdec_sfd_mpv_playlist_stop(p);
        if(error)
            return error;
    }
    int error = kosdec_sfd_mpv_playlist_entry_file(p, path);
    if(error)
        return error;
    p->repeat = true;
    return kosdec_sfd_mpv_playlist_start(p);
}

bool kosdec_sfd_mpv_playlist_release(struct kosdec_sfd_mpv_playlist *p) {
    if(!p || !p->running || p->closing || p->error)
        return false;
    p->released = true;
    return true;
}

static int close_current(struct kosdec_sfd_mpv_playlist *p) {
    if(p->owns_current) {
        if(fs_close(p->current.fd) < 0)
            return io_error();
        p->owns_current = false;
    }
    return 0;
}

static enum kosdec_sfd_player_result fail(struct kosdec_sfd_mpv_playlist *p, int error) {
    p->error = error;
    return KOSDEC_SFD_PLAYER_ERROR;
}

/* A drained clip leaves no active source. An open playlist can still
   accept an entry. Only a released, empty playlist becomes terminal. */
static enum kosdec_sfd_player_result next_clip(struct kosdec_sfd_mpv_playlist *p) {
    if(p->count) {
        int error = advance(p);
        return error ? fail(p, error) : KOSDEC_SFD_PLAYER_PROGRESS;
    }
    if(!p->released)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    p->ended = true;
    p->running = false;
    return KOSDEC_SFD_PLAYER_DONE;
}

enum kosdec_sfd_player_result kosdec_sfd_mpv_playlist_service(
    struct kosdec_sfd_mpv_playlist *p, struct kosdec_sfd_mpeg_frame *out) {
    if(!p || !out)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(p->borrowed || p->closing)
        return KOSDEC_SFD_PLAYER_BUSY;
    if(p->error)
        return KOSDEC_SFD_PLAYER_ERROR;
    if(p->ended)
        return KOSDEC_SFD_PLAYER_DONE;
    if(!p->running)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(!p->current.video_bytes)
        return next_clip(p);

    union kosdec_sfd_player_output value;
    enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p->player, &value);
    if(r == KOSDEC_SFD_PLAYER_ERROR) {
        struct kosdec_sfd_player_info status;
        kosdec_sfd_player_get_info(p->player, &status);
        return fail(p, status.source_error ? status.source_error : EBADMSG);
    }
    if(r == KOSDEC_SFD_PLAYER_VIDEO)
        p->borrowed = true;
    if(p->counted && kosdec_sfd_private_disc_read_end(p->source)) {
        p->counted = false;
        if(p->repeat) {
            append(p, p->current);
            p->owns_current = false;
        }
    }

    /* The old file can still have cached bytes and pictures. The next
       provider uses a disjoint bank and can seek a requeued descriptor
       only after the prior request no longer owns its file position. */
    if(!p->counted && p->count && !p->prefetch_error) {
        int error = prepare(p);
        if(!error)
            error = kosdec_sfd_private_disc_prefetch(p->next);
        if(error && error != EAGAIN)
            p->prefetch_error = error;
    }
    if(r == KOSDEC_SFD_PLAYER_VIDEO) {
        if(p->frames == SIZE_MAX) {
            (void)kosdec_sfd_mpv_playlist_release_picture(p);
            return fail(p, EOVERFLOW);
        }
        *out = value.video;
        out->index = p->frames++;
    } else if(r == KOSDEC_SFD_PLAYER_DONE) {
        p->pts = kosdec_sfd_private_player_mpv_next_pts(p->player);
        int error = close_current(p);
        if(error)
            return fail(p, error);
        p->current = (struct entry){0};
        return next_clip(p);
    }
    return r;
}

enum kosdec_sfd_player_result kosdec_sfd_mpv_playlist_release_picture(struct kosdec_sfd_mpv_playlist *p) {
    if(!p || !p->borrowed)
        return KOSDEC_SFD_PLAYER_INVALID;
    enum kosdec_sfd_player_result r = kosdec_sfd_player_release(p->player);
    if(r == KOSDEC_SFD_PLAYER_OK)
        p->borrowed = false;
    return r;
}

int kosdec_sfd_mpv_playlist_last_error(const struct kosdec_sfd_mpv_playlist *p) {
    return p ? p->error : EINVAL;
}

int kosdec_sfd_mpv_playlist_stop(struct kosdec_sfd_mpv_playlist *p) {
    if(!p)
        return EINVAL;
    if(p->borrowed)
        return EBUSY;
    p->closing = true;
    enum kosdec_sfd_player_result r = kosdec_sfd_player_stop(p->player);
    if(r != KOSDEC_SFD_PLAYER_OK)
        return r == KOSDEC_SFD_PLAYER_BUSY ? EAGAIN : io_error();
    if(p->prepared) {
        int error = kosdec_sfd_private_disc_ops.close(p->next);
        if(error)
            return error;
        p->prepared = false;
    }
    int error = close_current(p);
    if(error)
        return error;
    while(p->count) {
        if(fs_close(p->slots[p->head].fd) < 0)
            return io_error();
        p->head = (p->head + 1) % FILES;
        --p->count;
    }
    *p = (struct kosdec_sfd_mpv_playlist){.player = p->player, .source = p->source, .next = p->next};
    return 0;
}
