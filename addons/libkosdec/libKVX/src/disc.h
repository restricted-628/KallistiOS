/* Single forward cursor; no archive traversal or codec-specific I/O. */
#ifndef KVX_DISC_H
#define KVX_DISC_H
#include <kosdec/kvx.h>
int kvx_disc_retire(kvx_disc *d);
int kvx_prefetch(kvx_disc *d, uint32_t consumed);
ptrdiff_t kvx_pull_bytes(void *user, uint32_t pos, void *dst, size_t n);
#endif
