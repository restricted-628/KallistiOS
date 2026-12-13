/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_TM2X_DISC_H
#define KOSDEC_TM2X_DISC_H

#include <kosdec/tm2x_avi.h>
#include <dc/fs_iso9660.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Direct ISO9660 input. Only bytes is for caller use after initialization. */
typedef struct {
    file_t fd;
    uint32_t bytes;
    uint8_t *cache;
    size_t capacity;
    uint32_t first, end;
    uint32_t offset, length, timeout;
    cdrom_request_t *request;
    size_t pending;
    uint32_t wanted;
    int waiting, closing, cancelled, fault;
} kosdec_tm2x_disc_t;

/** Borrow a contiguous /cd file and a rolling DMA cache. Supply 32-byte
    aligned main RAM in multiples of 2048 bytes. Keep the immutable
    medium, exclusive open descriptor, reader and scratch live through
    playback close. Reinitialize on media change. All calls are serialized
    in thread context. Returns 0 or -1 with errno; no BIOS fallback. */
int kosdec_tm2x_disc_init(kosdec_tm2x_disc_t *disc, file_t fd,
                          void *cache, size_t capacity);

/** Synchronous libAFS/libACX read-at callback. Returns bytes read, 0 at EOF,
    -1 on error. Destination must not overlap the reader or its scratch.
    No DMA outstanding on return. Discard any partial output on failure. */
ptrdiff_t kosdec_tm2x_disc_read_at(void *disc, uint64_t offset,
                                  void *dst, size_t bytes);

/** Open a standalone AVI on this reader. For an archive use the read-at
    callback with kosdec_afs_open, then kosdec_tm2x_open_afs. */
int kosdec_tm2x_open_disc(kosdec_tm2x_avi_t *movie, kosdec_tm2x_disc_t *disc);

/** Open a logical AVI extent, e.g. 0..disc.bytes or an AFS member's offset
    and byte count. Setup reads metadata synchronously. Thereafter the
    player polls direct DMA and reads ahead without waiting for I/O. Give
    a nonzero per-command timeout in milliseconds. Exclusively loan the
    initialized disc until disc_close; do not mix in synchronous reads. */
int kosdec_tm2x_open_disc_async(kosdec_tm2x_avi_t *movie, kosdec_tm2x_disc_t *disc,
                                uint32_t offset, uint32_t bytes, uint32_t timeout_ms);

/** After player close (also on skip/failure), cancel and poll retirement.
    0 releases the descriptor and cache to the caller; 1 means retry later;
    -1 means a driver error, still retain and retry. Reinit before reuse. */
int kosdec_tm2x_disc_close(kosdec_tm2x_disc_t *disc);

#ifdef __cplusplus
}
#endif
#endif
