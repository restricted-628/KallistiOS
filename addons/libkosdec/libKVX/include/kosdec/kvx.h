/* KOS Video. Experimental, not an installed SDK ABI. */
#ifndef KOSDEC_KVX_H
#define KOSDEC_KVX_H
#include <dc/fs_iso9660.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    file_t fd;
    uint8_t *cache;
    size_t capacity, pending;
    uint32_t bytes, end;
    cdrom_request_t *request;
    int closing, cancelled, bound;
} kvx_disc;

int kvx_disc_init(kvx_disc *disc, file_t fd, void *cache, size_t capacity);
int kvx_disc_close(kvx_disc *disc);

typedef struct kvx_player kvx_player;
enum kvx_render {
    KVX_PLAIN = 0, KVX_BACKGROUND = 1, KVX_SOFT = 2
};

/* Borrow a freshly initialized, exclusive direct-disc reader until close.
   Caller owns a 640x480 PVR scene, stereo streams and, for
   KVX_SOFT, an enabled presorted translucent list. Flags may be combined. */
#ifdef KVX_BANKED
/* Banked KVX only. Opening reads metadata; polling can wait for a direct bank.
   Service from an ordinary thread, never an IRQ or a nonblocking fiber. */
kvx_player *kvx_open_banked(kvx_disc *disc, unsigned flags);
#else
kvx_player *kvx_open(kvx_disc *disc, unsigned flags);
#endif
/* One serialized owner. 0 continue, 1 done, -1 failure; close in every case. */
int kvx_poll(kvx_player *player);
/* Retry on failure. Only after success call kvx_disc_close until
   retired, then release the descriptor and cache. */
int kvx_close(kvx_player **player);
#endif
