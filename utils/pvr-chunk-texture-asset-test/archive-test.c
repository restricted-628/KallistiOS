/* KallistiOS ##version##
   Standalone and AFS-backed texture archive round trip.
   Copyright (C) 2026 Joseph Black
*/
#ifdef __sh__
#include <kos.h>
#endif
#include <dc/pvr_texture_archive.h>
#include <kosdec/afs.h>
#include <assert.h>
#include <errno.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#include "archive-data.h"

static alignas(32) uint8_t staging[4096];
static uint8_t directory[4097];
static size_t lower, upper = sizeof(disc), transferred;

static ptrdiff_t read_at(void *ctx, uint64_t pos, void *dst, size_t n) {
    assert(pos >= lower && pos <= upper && n <= upper - pos);
    if(n > 37)
        n = 37;
    memcpy(dst, (uint8_t *)ctx + pos, n);
    transferred += n;
    return n;
}

static ptrdiff_t read_member(void *ctx, uint64_t pos, void *dst, size_t n) {
    struct kosdec_afs_member *member = ctx;
    size_t used;
    if(pos > member->bytes ||
       kosdec_afs_read(member, pos, dst, n, &used) != KOSDEC_AFS_OK)
        return -1;
    return used;
}

#ifdef __sh__
static void upload(const pvr_txr_archive_entry_t *entry, bool native) {
    static alignas(32) uint8_t copy[sizeof(staging)];
    pvr_txr_surface_t prototype, storage, *surface;
    pvr_txr_residency_slot_t slot;
    pvr_txr_residency_handle_t handle;
    pvr_txr_residency_t cache;
    uint32_t id = entry->image.identifier;
    if(native)
        assert(!pvr_chunk_texture_image_surface_init_native(&entry->image, &prototype));
    else
        assert(!pvr_chunk_texture_image_surface_init(&entry->image, &prototype));
    assert(!pvr_txr_residency_init(&cache, &slot, &storage, 1, &prototype));
    assert(!pvr_txr_residency_reserve(&cache, id, &handle, &surface));
    if(entry->color_count)
        assert(!pvr_txr_archive_apply_palette(entry));
    bool indexed_mips = id == 20 || id == 46;
    if(indexed_mips) {
        pvr_txr_request_t *request;
        assert(surface->mipmapped);
        if(native) {
            pvr_ptr_t address;
            assert(surface->layout == PVR_TXR_SURFACE_VQ);
            assert(surface->byte_size == (id == 20 ? 216u : 2224u));
            assert(pvr_txr_surface_pvr_format(surface) & PVR_TXRFMT_VQ_ENABLE);
            assert(!pvr_txr_surface_get_texture_address(surface, &address));
            assert((uintptr_t)address + 2048 ==
                   (uintptr_t)surface->vram + surface->codebook_size);
        }
        else {
            assert(surface->layout == PVR_TXR_SURFACE_TWIDDLED);
            assert(surface->byte_size == (id == 20 ? 684u : 1368u));
        }
        assert(pvr_txr_archive_upload_async(entry, surface, &request) < 0 &&
               errno == ENOTSUP && !request);
    }
    if(id == 20) {
        /* A bad final compact index must fail before any VRAM writes. */
        volatile uint32_t *first = surface->vram;
        uint8_t *last = staging + entry->image.data_size - 1;
        uint8_t saved = *last;
        *first = 0x12345678u;
        *last = 0;
        assert(pvr_chunk_texture_image_upload(&entry->image, surface,
                                              PVR_TXR_TRANSFER_CPU) < 0 &&
               errno == EILSEQ);
        assert(*first == 0x12345678u);
        *last = saved;
    }
    if(indexed_mips || (entry->image.data_size & 31u)) {
        assert(!pvr_chunk_texture_image_upload(&entry->image, surface,
                                               PVR_TXR_TRANSFER_CPU));
    }
    else {
        pvr_txr_request_t *request;
        pvr_txr_request_status_t status;
        assert(!pvr_txr_archive_upload_async(entry, surface, &request));
        assert(!pvr_txr_request_wait(request, 0, &status));
        assert(status.state == PVR_TXR_REQUEST_COMPLETE);
        assert(!pvr_txr_request_destroy(request));
    }
    assert(!pvr_txr_residency_publish(&cache, handle));
    assert(!pvr_txr_residency_unpin(&cache, handle));
    assert(!pvr_txr_residency_acquire(&cache, id, &handle, &surface));
    assert(!pvr_txr_surface_readback(surface, copy, surface->byte_size));
    if(native && indexed_mips) {
        pvr_txr_request_t *request = (void *)1;
        unsigned shared = id == 20 ? 0 : 5;
        pvr_txr_level_info_t level;
        assert(!memcmp(copy, staging, entry->image.data_size));
        for(size_t i = entry->image.data_size; i < surface->byte_size; ++i)
            assert(copy[i] == staging[entry->image.data_size - 1]);
        assert(!pvr_txr_surface_get_level(surface, shared, &level));
        assert(pvr_txr_surface_upload_level(surface, shared, staging,
            level.byte_size, PVR_TXR_TRANSFER_CPU) < 0 && errno == ENOTSUP);
        assert(pvr_txr_surface_upload_level_async(surface, shared, staging,
            level.byte_size, &request) < 0 && errno == ENOTSUP && !request);
        assert(!pvr_txr_surface_readback_level(surface, shared, copy, level.byte_size));
        assert(!memcmp(copy, staging + level.offset, level.byte_size));
    }
    else if(indexed_mips) {
        unsigned slots = entry->image.codebook_entries;
        for(size_t i = 0; i < surface->byte_size; ++i) {
            unsigned code = staging[slots * 8 + i / 8];
            assert(code >= 256 - slots);
            assert(copy[i] == staging[(code + slots - 256) * 8 + i % 8]);
        }
    }
    else
        assert(!memcmp(copy, staging, entry->image.data_size));
    assert(!pvr_txr_residency_unpin(&cache, handle));
    assert(!pvr_txr_residency_destroy(&cache));
}
#endif

int main(void) {
    struct kosdec_afs afs;
    struct kosdec_afs_member member;
    pvr_txr_archive_t archive;
    pvr_txr_archive_entry_t entry;
    pvr_chunk_texture_section_view_t view;
    size_t needed;
    const struct {
        uint16_t id, bank, colors;
    } expected[] = {
        {2, 0, 0}, {7, 0, 0}, {19, 4, 16}, {20, 5, 16},
        {45, 3, 256}, {46, 2, 256}, {72, 0, 0}
    };

    assert(!kosdec_afs_open(&afs, read_at, disc, sizeof(disc)));
    assert(!kosdec_afs_find(&afs, "all.ptx", &member) && member.id == 1);
    uint8_t *ptx = disc + member.offset;
    assert(!pvr_chunk_texture_section_open(ptx, member.bytes, &view));
    upper = member.bytes;
    assert(!pvr_txr_archive_open(&archive, read_at, ptx, upper,
                                 directory + 1, sizeof(directory) - 1, &needed));
    assert(!pvr_txr_archive_read(&archive, 7, staging, sizeof(staging), &entry));
    assert(entry.image.codebook_entries == 64);

    lower = member.offset;
    upper = lower + member.bytes;
    assert(pvr_txr_archive_open(&archive, read_member, &member, member.bytes,
                                NULL, 0, &needed) < 0 && errno == ENOSPC);
    transferred = 0;
    assert(!pvr_txr_archive_open(&archive, read_member, &member, member.bytes,
                                 directory + 1, needed, NULL));
    assert(transferred == 64 + needed);
    assert(archive.count == sizeof(expected) / sizeof(expected[0]));
    assert(pvr_txr_archive_find(&archive, 3, &entry) < 0 && errno == ENOENT);
    assert(pvr_txr_archive_read(&archive, 2, staging, 1, &entry) < 0 &&
           errno == ENOSPC);
    assert(transferred == 64 + needed);
#ifdef __sh__
    assert(!pvr_init_defaults());
    pvr_set_pal_format(PVR_PAL_ARGB8888);
#endif
    for(size_t i = 0; i < archive.count; ++i) {
        pvr_chunk_texture_image_t image;
        uint16_t id = expected[i].id;
        assert(!pvr_chunk_texture_section_entry_get(&view, i, &image));
        assert(!pvr_txr_archive_get(&archive, i, &entry));
        assert(entry.image.identifier == id && !entry.image.data);
        transferred = 0;
        assert(!pvr_txr_archive_find(&archive, id, &entry));
        assert(!pvr_txr_archive_read(&archive, id, staging, sizeof(staging), &entry));
        assert(transferred == image.data_size && entry.image.data == staging);
        assert(!memcmp(staging, image.data, image.data_size));
        assert(entry.color_count == expected[i].colors);
        if(entry.color_count)
            assert(entry.bank == expected[i].bank);
        else
            assert(!entry.colors);
#ifdef __sh__
        upload(&entry, false);
        if(id == 20 || id == 46)
            upload(&entry, true);
#endif
    }

    ptx[member.bytes - 32] ^= 1;
    assert(pvr_txr_archive_read(&archive, 72, staging, sizeof(staging), &entry) < 0 &&
           errno == EILSEQ);
    assert(!pvr_txr_archive_read(&archive, 7, staging, sizeof(staging), &entry));
    ptx[member.bytes - 32] ^= 1;
    ptx[64 + 32 * archive.count + 8] ^= 1;
    assert(pvr_txr_archive_open(&archive, read_member, &member, member.bytes,
                                directory, sizeof(directory), NULL) < 0 &&
           errno == EILSEQ);
    puts("PTX1 standalone and AFS PASS");
    return 0;
}
