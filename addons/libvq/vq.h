/* KallistiOS: optional asset encoder. Copyright (C) 2026 Joseph Black */
#ifndef KOS_ADDON_LIBVQ_H
#define KOS_ADDON_LIBVQ_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Packed vectors in input order. Non-overlapping arrays: points[n*dim],
   book[k*dim], indices[n]. dim=1..64, k=1..256, n=1..16777216.
   Returns 0 on success, -1 for invalid arguments or workspace failure. */
int vq_train_u8(const uint8_t *points, size_t n, unsigned dim, unsigned k,
                uint8_t *book, uint8_t *indices);

/* RGB-only, four texels per vector in caller order: rgb[n*12], groups[n*4].
   Fits group identities as well as colors, then partitions the result.
   Each block first resolves its four IDs (mixed bucket or lowest-ID
   majority); a block group mismatch outweighs any RGB difference.
   Outputs: book[k*12] RGB bytes, indices[n] biased by base, counts[256].
   Uses the same limits and mixed-bucket policy as vq_partition(). */
int vq_train_grouped_rgb(const uint8_t *rgb, const uint8_t *groups, size_t n,
                         unsigned k, unsigned base, int mixed_bucket,
                         uint8_t *book, uint8_t *indices, uint16_t counts[256]);

/* Partition an already fitted book. Entries are opaque byte records. The
   caller supplies one group byte per texel of every input vector. When
   mixed_bucket is 1, multi-group entries use 255; otherwise majority wins,
   ties going to the lower ID. Entries of the same group retain their
   original order. Unused entries follow all live entries in bucket 255.
   Rewrites book and indices together; counts[] holds entries, not pixels.
   All arrays disjoint. Indices use [base,base+k); use base=256-k for a
   high-index compact book. This operation does not retrain the book. */
int vq_partition(uint8_t *book, unsigned bytes, unsigned k, unsigned base,
                 uint8_t *indices, size_t n, const uint8_t *groups,
                 unsigned texels, int mixed_bucket, uint16_t counts[256]);
#ifdef __cplusplus
}
#endif
#endif
