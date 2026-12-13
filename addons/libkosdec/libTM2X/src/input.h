/* Copyright (C) 2026 Joseph Black */
#ifndef TM2X_INPUT_H
#define TM2X_INPUT_H
#include <kosdec/tm2x_avi.h>

/* Only the caller retains partial bytes, never the transport. A longer
   target may extend an already complete header (LIST name). */
static inline int tm_fill(kosdec_tm2x_avi_t *m, uint32_t pos, uint8_t *dst,
                          size_t n, size_t *used) {
    if(!m->pull)
        return m->read(m->user, pos, dst, n) ? -1 : 0;
    if(*used >= n)
        return 0;
    ptrdiff_t got = m->pull(m->user, pos + *used, dst + *used, n - *used);
    if(got < 0 || (size_t)got > n - *used)
        return -1;
    *used += got;
    return *used < n;
}
#endif
