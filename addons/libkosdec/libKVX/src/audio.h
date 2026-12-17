#ifndef KVX_AUDIO_H
#define KVX_AUDIO_H
#include "wire.h"
#include <stdalign.h>

/* Each byte is one stereo frame. Never give the driver a short refill:
   PCM-style zero fill would drive both AICA predictors positive. */
enum { RING = 8192, QUEUE = 2*LEAD*TICK };
typedef struct {
    alignas(32) uint8_t buffer[QUEUE];
    size_t head, used;
    unsigned remaining;
    int fault;
} kvx_sound;

static inline int enqueue(kvx_sound *s, const uint8_t *data, unsigned size) {
    if(size > s->remaining || size > QUEUE-s->used)
        return -1;
    if(s->head+s->used+size > QUEUE) {
        memmove(s->buffer,s->buffer+s->head,s->used);
        s->head = 0;
    }
    memcpy(s->buffer+s->head+s->used,data,size);
    s->used += size;
    s->remaining -= size;
    return 0;
}

static inline uint8_t *consume(kvx_sound *s, size_t n) {
    if(!n || n > 2*RING || n%2 || (s->used < n && s->remaining)) {
        s->fault = 1;
        return NULL;
    }
    if(n > s->used) {
        memmove(s->buffer,s->buffer+s->head,s->used);
        s->head = 0;
        /* Packed per-channel 0x80 after the stereo split. */
        for(size_t i = s->used; i < n; i++)
            s->buffer[i] = (i & 1) ? 0x88 : 0;
        s->used = n;
    }
    uint8_t *src = s->buffer+s->head;
    s->head += n;
    s->used -= n;
    return src;
}
#endif
