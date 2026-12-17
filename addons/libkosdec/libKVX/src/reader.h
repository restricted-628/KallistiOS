#ifndef KVX_READER_H
#define KVX_READER_H
#include "wire.h"

_Static_assert(HEADER+LEAD*TICK >= RECORD+TICK+LIMIT, "packet workspace");

typedef ptrdiff_t (*kvx_pull)(void *, uint32_t, void *, size_t);
typedef struct {
    kvx_pull pull;
    void *context;
    uint32_t bytes, position, index, frames;
    size_t used;
    uint8_t data[HEADER+LEAD*TICK];
    kvx_op op;
    const uint8_t *audio, *picture;
    unsigned sound_bytes;
} kvx_reader;

/* 0 pending, 1 complete, -1 fault. A partial read can stop at any byte. */
static inline int fill(kvx_reader *r, size_t need) {
    if(r->used >= need)
        return 1;
    size_t left = need - r->used;
    if(left > r->bytes-r->position)
        return -1;
    ptrdiff_t got = r->pull(r->context,r->position,r->data+r->used,left);
    if(got < 0 || (size_t)got > left)
        return -1;
    r->used += got;
    r->position += got;
    return r->used == need;
}

static inline int read_lead(kvx_reader *r) {
    int rc = fill(r,HEADER);
    if(rc != 1) return rc;
    unsigned frames = check_header(r->data,r->bytes);
    if(!frames) return -1;
    rc = fill(r,HEADER+ahead(frames));
    if(rc != 1) return rc;
    if(initial_crc(r->data,frames) != get32(r->data+28))
        return -1;
    r->frames = frames;
    r->audio = r->data+HEADER;
    r->sound_bytes = ahead(frames);
    r->used = 0;
    return 1;
}

static inline int read_tick(kvx_reader *r) {
    if(r->index >= r->frames)
        return -1;
    int rc = fill(r,RECORD);
    if(rc != 1) return rc;
    if(parse(&r->op,r->data,r->index))
        return -1;
#ifdef KVX_BANKED
    unsigned sound = 0;
#else
    unsigned sound = r->frames-r->index > LEAD ? TICK : 0;
#endif
    unsigned bytes = sound+r->op.size;
    rc = fill(r,RECORD+bytes);
    if(rc != 1) return rc;
    const uint8_t *body = r->data+RECORD;
    if((r->index+1 == r->frames) != (r->position == r->bytes) ||
       get32(r->data+8) != ~update(update(~0u,r->data,8),body,bytes))
        return -1;
    r->sound_bytes = sound;
    r->audio = body;
    r->picture = body+sound;
    r->used = 0;
    r->index++;
    return 1;
}
#endif
