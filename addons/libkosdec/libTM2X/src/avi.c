/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x_avi.h>
#include <kosdec/tm2x.h>
#include "input.h"
#include <string.h>

typedef kosdec_tm2x_avi_t movie_t;
typedef struct {
    uint8_t tag[4];
    uint32_t start, end, next;
} chunk_t;

static unsigned half(const uint8_t *p) {
    return p[0] | p[1] << 8;
}

static uint32_t little(const uint8_t *p) {
    return half(p) | ((uint32_t)half(p+2) << 16);
}

static int chunk(movie_t *m, uint32_t pos, uint32_t limit, chunk_t *c) {
    uint8_t *h = m->header;
    if(pos > limit || limit - pos < 8)
        return -1;
    int rc = tm_fill(m, pos, h, 8, &m->header_used);
    if(rc)
        return rc < 0 ? -1 : 2;
    memcpy(c->tag, h, 4);
    uint32_t n = little(h+4);
    c->start = pos + 8;
    if(n > limit - c->start || (n == limit - c->start && (n & 1)))
        return -1;
    c->end = c->start + n;
    c->next = c->end + (n & 1);
    if(!memcmp(h, "LIST", 4)) {
        if(n < 4)
            return -1;
        rc = tm_fill(m, pos, h, 12, &m->header_used);
        if(rc)
            return rc < 0 ? -1 : 2;
        memcpy(c->tag, h+8, 4);
        m->header_used = 0;
        c->start += 4;
        return 1;
    }
    m->header_used = 0;
    return 0;
}

static int stream(movie_t *m, chunk_t list) {
    if(++m->streams > 100)
        return -1;
    unsigned type = 0;
    chunk_t c;
    uint8_t h[40];
    for(uint32_t pos = list.start; pos < list.end; pos = c.next) {
        int nested = chunk(m, pos, list.end, &c);
        if(nested < 0)
            return -1;
        if(nested)
            continue;
        if(!memcmp(c.tag, "strh", 4)) {
            if(type || c.end - c.start < 28 || m->read(m->user, c.start, h, 28))
                return -1;
            if(!m->video && !memcmp(h, "vidsTM2X", 8)) {
                type = 1;
                m->scale = little(h+20);
                m->rate = little(h+24);
                if(!m->rate || !m->scale)
                    return -1;
            }
            else if(!m->audio && !memcmp(h, "auds", 4))
                type = 2;
            else
                return 0;
        }
        if(type && !memcmp(c.tag, "strf", 4)) {
            unsigned need = type == 1 ? 40 : 16;
            if(c.end - c.start < need || m->read(m->user, c.start, h, need))
                return -1;
            if(type == 1) {
                m->width = little(h+4);
                m->height = little(h+8);
                if(little(h) < 40 || little(h) > c.end - c.start ||
                   memcmp(h+16, "TM2X", 4) || !kosdec_tm2x_bytes(m->width, m->height))
                    return -1;
                m->video = m->streams;
            }
            else {
                m->audio = m->streams;
                m->audio_tag = half(h);
                m->channels = half(h+2);
                m->sample_rate = little(h+4);
                m->block_bytes = half(h+12);
                m->sample_bits = half(h+14);
            }
            return 0;
        }
    }
    return -1;
}

int kosdec_tm2x_open(movie_t *m, kosdec_tm2x_read_t read, void *user, uint32_t size) {
    uint8_t h[12];
    if(!m || !read || size < 12 || read(user, 0, h, sizeof(h)) ||
       memcmp(h, "RIFF", 4) || memcmp(h+8, "AVI ", 4) ||
       little(h+4) < 4 || little(h+4) > size - 8)
        return -1;
    *m = (movie_t){ .read = read, .user = user };
    uint32_t end = 8 + little(h+4);
    chunk_t c, sub;
    for(uint32_t pos = 12; pos < end; pos = c.next) {
        int nested = chunk(m, pos, end, &c);
        if(nested < 0)
            return -1;
        if(!nested)
            continue;
        if(!memcmp(c.tag, "hdrl", 4)) {
            for(uint32_t i = c.start; i < c.end; i = sub.next) {
                int list = chunk(m, i, c.end, &sub);
                if(list < 0 || (list && !memcmp(sub.tag, "strl", 4) && stream(m, sub)))
                    return -1;
            }
        }
        if(!memcmp(c.tag, "movi", 4) && m->video) {
            m->cursor = c.start;
            m->end = c.end;
            return 0;
        }
    }
    return -1;
}

enum kosdec_tm2x_packet kosdec_tm2x_next(movie_t *m, uint32_t *offset, uint32_t *bytes) {
    if(!m || !offset || !bytes || !m->read || !m->video)
        return KOSDEC_TM2X_AVI_ERROR;
    while(m->cursor < m->end) {
        if(m->record_end && m->cursor == m->record_end) {
            m->cursor = m->resume;
            m->record_end = 0;
            continue;
        }
        chunk_t c;
        int list = chunk(m, m->cursor, m->record_end ? m->record_end : m->end, &c);
        if(list == 2)
            return KOSDEC_TM2X_WAIT;
        if(list < 0)
            return KOSDEC_TM2X_AVI_ERROR;
        if(list && !memcmp(c.tag, "rec ", 4)) {
            if(m->record_end)
                return KOSDEC_TM2X_AVI_ERROR;
            m->record_end = c.end;
            m->resume = c.next;
            m->cursor = c.start;
            continue;
        }
        m->cursor = c.next;
        if(list || (unsigned)(c.tag[0]-'0') > 9 || (unsigned)(c.tag[1]-'0') > 9)
            continue;
        unsigned id = (c.tag[0]-'0') * 10 + (c.tag[1]-'0') + 1;
        *offset = c.start;
        *bytes = c.end - c.start;
        if(id == m->video && c.tag[2] == 'd' && (c.tag[3] == 'c' || c.tag[3] == 'b'))
            return *bytes ? KOSDEC_TM2X_VIDEO : KOSDEC_TM2X_REPEAT;
        if(id == m->audio && *bytes && !memcmp(c.tag+2, "wb", 2))
            return KOSDEC_TM2X_AUDIO;
    }
    return KOSDEC_TM2X_END;
}
