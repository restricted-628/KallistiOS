/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x.h>
#include <kosdec/tm2x_avi.h>
#include <kosdec/tm2x_afs.h>
#include <kosdec/tm2x_disc.h>
#include <stdalign.h>
#include <errno.h>
#include "../src/audio.h"
#include "../src/picture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) return __LINE__; } while(0)

static uint8_t buf[68000], a[128], b[128];
static kosdec_tm2x_t c;
static unsigned used;

static void le(unsigned at, unsigned v) {
    for(unsigned i = 0; i < 4; ++i)
        buf[at+i] = v >> (8*i);
}

/* The original short vectors have independently known mask values. */
static void record(unsigned tag, const uint8_t *p, unsigned n) {
    uint8_t header[] = { 160,0,1,tag,0,n>>16,n>>8,n };
    memcpy(buf+used, header, 8);
    used += 8;
    unsigned mask = 0;
    if(tag != 6 && tag != 10) {
        unsigned len = buf[9]*65536u + buf[10]*256u + buf[11];
        if(len == 4 || len == 7 || len == 9)
            mask = len == 4 ? 36 : len == 7 ? 63 : 73;
        else {
            mask = len;
            for(int j = 0; j < 3; ++j)
                mask = (mask << 1) | (1 ^ (mask & 1) ^ ((mask >> 1) & 1));
        }
    }
    for(unsigned j = 0; j < n; ++j) {
        buf[used++] = p[j] ^ (mask >> (24 - 8*(j & 3)));
    }
}

static void fixture(int inter, int contour) {
    used = 0;
    uint8_t data[] = {0,0,0,0, 0,inter ? 2 : 1,0,0, 1,2,1,0,0};
    data[3] = inter ? 4 : contour ? 9 : 7;
    record(6, data, 4 + data[3]);
    uint8_t info[18] = {0,8,0,8,1,25,0,0,inter ? 2 : 0};
    record(21, info, sizeof(info));
    record(9, (uint8_t[]){8,1,1}, 3);
    if(!inter) {
        record(2, (uint8_t[]){0,3,0,0,0,7,0,8}, 8);
        record(2, (uint8_t[]){1,3,0,0,0,1,255,255}, 8);
    }
    if(contour) {
        uint8_t s[18] = {8,1,0,7,0,1};
        record(18, s, sizeof(s));
    }
    uint8_t mode[] = {inter ? 0 : contour ? 24 : 12,0,1,0};
    record(11, mode, 4);
    uint8_t book[520] = {8,0,0,2,0,1,0,1};
    for(unsigned i = 0; i < 256; ++i) {
        book[8 + i*2] = 1;
        book[9 + i*2] = i;
    }
    record(10, book, sizeof(book));
}

/* Decode the same predictive block into word-aligned and byte-aligned
   planes. Vary the deltas to exercise wrapping, luma-only rows and
   chroma cells shared across multiple luma samples. */
static int paired_rows(void) {
    static const struct { uint8_t mode, luma, chroma; } cases[] = {
        {4,32,4}, {6,16,4}, {7,8,4}, {8,8,4}, {9,4,4},
        {10,2,1}, {11,2,1}, {12,1,1}, {16,32,8}, {17,8,2},
        {18,8,2}, {19,4,1}, {21,16,1}
    };
    alignas(4) uint8_t planes[2][132], reference[128];
    for(unsigned i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        uint8_t data[64] = {0};
        data[3] = 2 + cases[i].luma + 2 * cases[i].chroma;
        for(unsigned j = 6; j < 4u + data[3]; ++j)
            data[j] = (j + j/3) % 3;
        used = 0;
        record(6, data, 4 + data[3]);
        record(21, (uint8_t[18]){0,8,0,8,1,25}, 18);
        record(9, (uint8_t[]){8,1,1}, 3);
        record(2, (uint8_t[]){0,3,0,97,255,179,0,9}, 8);
        record(2, (uint8_t[]){1,3,255,158,0,113,0,5}, 8);
        record(11, (uint8_t[]){cases[i].mode,0,1,0}, 4);
        uint8_t book[520] = {8,0,0,2,0,1,0,1};
        for(unsigned j = 0; j < 256; ++j) {
            book[8+2*j] = 1;
            book[9+2*j] = j;
        }
        record(10, book, sizeof(book));
        for(unsigned off = 0; off < 4; ++off) {
            const uint8_t *out;
            memset(planes, 0xa5, sizeof(planes));
            CHECK(!kosdec_tm2x_init(&c, 8, 8, planes[0]+off, planes[1]+off, 128));
            CHECK(!kosdec_tm2x_decode(&c, buf, used, &out));
            if(off)
                CHECK(!memcmp(reference, out, 128));
            else
                memcpy(reference, out, 128);
            CHECK(out[128] == 0xa5);
            buf[11+data[3]] = 3;
            CHECK(kosdec_tm2x_decode(&c, buf, used, &out) == KOSDEC_TM2X_INVALID && !out);
            buf[11+data[3]] = data[3+data[3]];
        }
    }
    return 0;
}

/* Two previous-picture blocks share dy=-1. The top reference is a
   single neutral block, not a full-width row from the reference plane. */
static int neutral_run(void) {
    alignas(8) uint8_t planes[2][256];
    const uint8_t *out;
    CHECK(!kosdec_tm2x_init(&c, 16, 8, planes[0], planes[1], 256));
    for(unsigned inter = 0; inter <= 1; ++inter) {
        used = 0;
        uint8_t key[] = {0,0,0,10, 0,0,0,0, 1,2,1,1,2,1};
        uint8_t motion[] = {0,0,0,6, 0,2,0,1, 0,0};
        if(inter)
            record(6, motion, sizeof(motion));
        else
            record(6, key, sizeof(key));
        record(21, (uint8_t[18]){0,8,0,16,1,25,0,0,inter ? 2 : 0}, 18);
        record(9, (uint8_t[]){8,2,1}, 3);
        record(2, (uint8_t[]){0,3,0,0,0,7,0,8}, 8);
        record(2, (uint8_t[]){1,3,0,0,0,1,255,255}, 8);
        record(11, (uint8_t[]){inter ? 0 : 12,0,1,0}, 4);
        uint8_t book[520] = {8,0,0,2,0,1,0,1};
        for(unsigned i = 0; i < 256; ++i) {
            book[8+2*i] = 1;
            book[9+2*i] = i;
        }
        record(10, book, sizeof(book));
        CHECK(!kosdec_tm2x_decode(&c, buf, used, &out));
    }
    for(unsigned j = 0; j < 32; ++j)
        CHECK(out[j] == 128);
    CHECK(!memcmp(out + 32, planes[0], 224));
    return 0;
}

static int video(void) {
    const uint8_t *out;
    CHECK(!kosdec_tm2x_bytes(0, 8) && !kosdec_tm2x_bytes(7, 8));
    CHECK(!kosdec_tm2x_bytes(8, 1025) && kosdec_tm2x_bytes(384, 224) == 172032);
    CHECK(kosdec_tm2x_init(&c, 8, 8, a, b, 127) == KOSDEC_TM2X_NO_SPACE);
    CHECK(kosdec_tm2x_init(&c, 8, 8, a, a+1, 128) == KOSDEC_TM2X_INVALID);
    CHECK(!kosdec_tm2x_init(&c, 8, 8, a, b, 128));
    fixture(1, 0);
    CHECK(kosdec_tm2x_decode(&c, buf, used, &out) == KOSDEC_TM2X_NEED_KEY && !out);
    fixture(0, 0);
    for(unsigned i = 0; i < used; ++i)
        CHECK(kosdec_tm2x_decode(&c, buf, i, &out) && !out);
    CHECK(!kosdec_tm2x_decode(&c, buf, used, &out) && out == a);
    for(unsigned i = 0; i < 128; i += 4)
        CHECK(!memcmp(out+i, (uint8_t[]){129,135,127,135}, 4));
    buf[18] = 3;
    CHECK(kosdec_tm2x_decode(&c, buf, used, &out) && !out);
    fixture(1, 0);
    buf[14] = 4;
    CHECK(kosdec_tm2x_decode(&c, buf, used, &out) && !out);
    buf[14] = 0;
    CHECK(!kosdec_tm2x_decode(&c, buf, used, &out) && out == b);
    CHECK(!memcmp(a, b, sizeof(a)));
    fixture(0, 1);
    CHECK(!kosdec_tm2x_decode(&c, buf, used, &out));
    CHECK(out[1] == 135 && out[3] == 136 && out[17] == 136 && out[127] == 137);
    buf[19] = 1; /* Missing horizontal contour. */
    CHECK(kosdec_tm2x_decode(&c, buf, used, &out) && !out);
    fixture(0, 0);
    memmove(buf+1, buf, used);
    CHECK(!kosdec_tm2x_decode(&c, buf+1, used, &out));
    buf[used-511] = 9; /* Vector length above dictionary maximum. */
    CHECK(kosdec_tm2x_decode(&c, buf+1, used, &out) && !out);
    return 0;
}

static int interrupt_picture(void *context) {
    unsigned *calls = context;
    return ++*calls == 2;
}

/* One five-symbol dictionary vector per neutral 8x8 block. The 16x16
   picture instead uses distinct luma steps in two vertical tiles. */
static int dimensions(void) {
    static const unsigned sizes[][2] = {
        {16,16}, {160,120}, {256,192}, {320,224}, {320,240}, {320,480},
        {352,240}, {352,288}, {384,224}, {480,360}, {512,384}, {640,448},
        {640,480}, {704,480}, {720,480}, {720,576}, {800,600}, {1024,768},
        {1024,1024}, {1280,720}, {1920,1080}, {2048,2048}
    };
    CHECK(!kosdec_tm2x_bytes(2056, 8));
    CHECK(kosdec_tm2x_init_pitched(&c, 8, 8, 15, a, b, 128));
    CHECK(kosdec_tm2x_init_pitched(&c, 8, 8, UINT32_MAX, a, b, 128));
    CHECK(kosdec_tm2x_init_pitched(&c, 8, 8, 17, a, b, 128));
    for(unsigned i = 0; i < sizeof(sizes)/sizeof(*sizes); ++i) {
        unsigned w = sizes[i][0], h = sizes[i][1], pitch = w*2 + 17;
        size_t bytes = pitch*h;
        uint8_t *mem = malloc(2*bytes);
        CHECK(mem);
        memset(mem, 0xa5, 2*bytes);
        CHECK(!kosdec_tm2x_init_pitched(&c, w, h, pitch, mem, mem+bytes, bytes));
        used = 0;
        unsigned n = w*h/64;
        static uint8_t data[65540];
        data[1] = n>>16;
        data[2] = n>>8;
        data[3] = n;
        data[4] = !i;
        data[6] = !i;
        data[7] = !i;
        record(6, data, 4+n);
        uint8_t info[18] = {h>>8,h,w>>8,w,1,25};
        record(21, info, sizeof(info));
        record(9, (uint8_t[]){8,i ? 255 : 1,2}, 3);
        record(2, (uint8_t[]){0,2,0,0,0,7}, 6);
        record(2, (uint8_t[]){1,1,0,0}, 4);
        record(11, (uint8_t[]){12,0,1,0}, 4);
        uint8_t book[274] = {8,0,0,1,10,1,0,5, 5,0,0,0,0,0, 5,0,0,0,0,1};
        record(10, book, sizeof(book));
        const uint8_t *out;
        if(w == 640 && h == 480) {
            unsigned calls = 0, previous = c.active;
            CHECK(tm2x_decode_serviced(&c, buf, used, &out,
                                       interrupt_picture, &calls) != KOSDEC_TM2X_OK);
            CHECK(!out && calls == 2 && c.active == previous);
            CHECK(!c.count[0] && !c.count[1]);
        }
        CHECK(!kosdec_tm2x_decode(&c, buf, used, &out));
        for(unsigned y = 0; y < h; ++y) {
            for(unsigned x = 0; x < pitch; ++x) {
                unsigned expected = x < 2*w ? 128 : 0xa5;
                if(!i && x < 2*w && (x & 1))
                    expected += (x >= 16 && y >= 8) ? 14 : 7;
                CHECK(out[y*pitch+x] == expected);
            }
        }
        free(mem);
    }
    return 0;
}

static int read_at(void *user, uint32_t pos, void *dst, size_t n) {
    unsigned limit = *(unsigned *)user;
    if(pos > limit || n > limit - pos)
        return -1;
    memcpy(dst, buf+pos, n);
    return 0;
}

static unsigned begin(const char *tag, const char *type, unsigned n) {
    unsigned pos = used;
    memcpy(buf + used, tag, 4);
    used += 8;
    if(type) {
        memcpy(buf+used, type, 4);
        used += 4;
    }
    used += n;
    return pos;
}

static void finish(unsigned pos) {
    le(pos + 4, used-pos-8);
    used += used & 1;
}

static ptrdiff_t archive_read(void *user, uint64_t at, void *dst, size_t n) {
    unsigned limit = *(unsigned *)user;
    if(at > limit || n > limit - at)
        return -1;
    if(n > 7)
        n = 7; /* Exercise libAFS short-read completion. */
    memcpy(dst, buf + at, n);
    return (ptrdiff_t)n;
}

static iso9660_file_info_t info;
static unsigned pos, transfers, short_io;
static fs_iso9660_backend_t backend;
static alignas(32) uint8_t cache[4096];

fs_iso9660_backend_t fs_iso9660_get_backend(void) {
    return backend;
}

int fs_iso9660_get_file_info(file_t fd, iso9660_file_info_t *out) {
    *out = info;
    return fd == 7 ? 0 : -1;
}

off_t fs_seek(file_t fd, off_t offset, int whence) {
    if(fd != 7 || whence != SEEK_SET || offset < 0 || offset % 2048)
        return -1;
    return pos = offset;
}

ssize_t fs_iso9660_read_direct(file_t fd, void *dst, size_t sectors) {
    if(fd != 7 || pos >= info.size || pos % 2048 || (uintptr_t)dst % 32 ||
       !sectors || sectors > sizeof(cache)/2048)
        return -1;
    size_t n = sectors * 2048;
    if(n > info.size - pos)
        n = info.size - pos;
    ++transfers;
    memset(dst, 0, sectors * 2048);
    memcpy(dst, buf + pos, n);
    pos += n;
    return short_io ? n-1 : n;
}

struct cdrom_request {
    void *dst;
    size_t bytes;
    unsigned ticks, busy, cancelled;
};
static struct cdrom_request transfer;
static unsigned submits, cancels, io_error;

cdrom_request_t *fs_iso9660_read_direct_async(file_t fd, void *dst, size_t sectors,
        uint32_t timeout, cdrom_request_callback_t cb, void *arg) {
    if(fd != 7 || !sectors || sectors > 16 || timeout != 4000 ||
       cb || arg || transfer.dst || (uintptr_t)dst % 32 || pos % 2048)
        return NULL;
    ++submits;
    transfer = (struct cdrom_request){dst, sectors * 2048, 1, 1, 0};
    return &transfer;
}

int cdrom_request_get_status(cdrom_request_t *r, cdrom_request_status_t *s) {
    if(r != &transfer || !r->dst)
        return -1;
    if(r->ticks) {
        --r->ticks;
        s->state = CDROM_REQUEST_RUNNING;
        return 0;
    }
    size_t n = info.size - pos;
    if(n > r->bytes)
        n = r->bytes;
    memset(r->dst, 0, r->bytes);
    memcpy(r->dst, buf+pos, n);
    *s = (cdrom_request_status_t){
        .state = r->cancelled ? CDROM_REQUEST_CANCELLED : CDROM_REQUEST_COMPLETE,
        .backend = CDROM_REQUEST_BACKEND_DIRECT,
        .data_bytes = n, .completed_bytes = n,
        .requested_bytes = r->bytes, .io_bytes = r->bytes,
        .io_completed_bytes = r->bytes - io_error
    };
    return 0;
}

int cdrom_request_destroy(cdrom_request_t *r) {
    if(r->busy) {
        r->busy = 0;
        errno = EBUSY;
        return -1;
    }
    pos += r->bytes;
    r->dst = NULL;
    return 0;
}

int cdrom_request_cancel(cdrom_request_t *r) {
    ++cancels;
    r->cancelled = 1;
    return 0;
}

static int disc_io(void) {
    kosdec_tm2x_disc_t d;
    uint8_t out[4100];
    info.size = 4104;
    CHECK(kosdec_tm2x_disc_init(&d, 7, cache, sizeof(cache)) && errno == ENOTSUP);
    backend = FS_ISO9660_BACKEND_DIRECT;
    CHECK(kosdec_tm2x_disc_init(&d, 7, cache+1, sizeof(cache)));
    CHECK(kosdec_tm2x_disc_init(&d, 7, cache, 2047));
    info.flags = ISO9660_FILE_MULTI_EXTENT;
    CHECK(kosdec_tm2x_disc_init(&d, 7, cache, sizeof(cache)));
    info.flags = 0;
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, sizeof(cache)));
    for(unsigned i = 0; i < info.size; ++i)
        buf[i] = i * 37 + i / 2048;
    CHECK(kosdec_tm2x_disc_read_at(&d, 2045, out+1, 6) == 6);
    CHECK(!memcmp(out+1, buf+2045, 6) && transfers == 1);
    CHECK(kosdec_tm2x_disc_read_at(&d, 0, out, 8) == 8 && transfers == 1);
    short_io = 1;
    CHECK(kosdec_tm2x_disc_read_at(&d, 4096, out, 8) < 0 && errno == EIO);
    short_io = 0;
    CHECK(kosdec_tm2x_disc_read_at(&d, 2048, out, 8) == 8 && transfers == 3);
    CHECK(!memcmp(out, buf+2048, 8));
    CHECK(kosdec_tm2x_disc_read_at(&d, 5, out, sizeof(out)) == 4099);
    CHECK(!memcmp(out, buf+5, 4099));
    CHECK(kosdec_tm2x_disc_read_at(&d, 2047, out, 2) == 2);
    CHECK(!memcmp(out, buf+2047, 2)); /* Last partial sector evicted 0..2047. */
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, 2048));
    CHECK(kosdec_tm2x_disc_read_at(&d, 5, out, sizeof(out)) == 4099);
    CHECK(!memcmp(out, buf+5, 4099));
    CHECK(!kosdec_tm2x_disc_read_at(&d, UINT64_MAX, out, 1));
    return 0;
}

static int container(void) {
    used = 0;
    memset(buf, 0, sizeof(buf));
    unsigned riff = begin("RIFF", "AVI ", 0);
    unsigned hdr = begin("LIST", "hdrl", 0);
    unsigned list = begin("LIST", "strl", 0);
    unsigned h = begin("strh", "vids", 24);
    memcpy(buf+h+12, "TM2X", 4);
    le(h+28, 1);
    le(h+32, 24);
    finish(h);
    unsigned f = begin("strf", NULL, 40);
    le(f+8, 40);
    le(f+12, 8);
    le(f+16, 8);
    memcpy(buf+f+24, "TM2X", 4);
    finish(f);
    finish(list);
    finish(hdr);
    unsigned movi = begin("LIST", "movi", 0);
    unsigned rec = begin("LIST", "rec ", 0);
    unsigned v = begin("00dc", NULL, 3);
    finish(v);
    finish(rec);
    finish(begin("00db", NULL, 0));
    finish(movi);
    finish(begin("idx1", "00dc", 12));
    finish(riff);
    kosdec_tm2x_avi_t m;
    uint32_t at, len;
    CHECK(kosdec_tm2x_open(&m, read_at, &used, used-1));
    CHECK(!kosdec_tm2x_open(&m, read_at, &used, used) && m.rate == 24);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_VIDEO && at == v+8 && len == 3);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_REPEAT);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_END);
    kosdec_tm2x_disc_t d;
    /* Place the first movi LIST across a sector; an audio cursor polls
       the same request from a different sector before video resumes. */
    unsigned start = 2048 - rec - 6;
    memmove(buf+start, buf, used);
    info.size = start + used;
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, 2048));
    CHECK(!kosdec_tm2x_open_disc_async(&m, &d, start, used, 4000));
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_WAIT);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_WAIT && submits == 1);
    uint8_t byte = 0;
    for(unsigned i = 0; i < 3; ++i)
        CHECK(!m.pull(&d, 0, &byte, 1));
    CHECK(submits == 1 && !transfer.dst);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_VIDEO && at == v+8);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_REPEAT);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_END);
    CHECK(!m.pull(&d, 0, &byte, 1) && submits == 2);
    CHECK(kosdec_tm2x_disc_close(&d) == 1 && transfer.dst);
    CHECK(kosdec_tm2x_disc_close(&d) == 1 && transfer.dst && cancels == 1);
    CHECK(!kosdec_tm2x_disc_close(&d) && !transfer.dst && cancels == 1);
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, 2048));
    CHECK(!kosdec_tm2x_open_disc_async(&m, &d, start, used, 4000));
    io_error = 1;
    for(unsigned i = 0; i < 4; ++i)
        CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_WAIT);
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_AVI_ERROR && d.fault);
    CHECK(!kosdec_tm2x_disc_close(&d) && !transfer.dst);
    io_error = 0;
    memmove(buf, buf+start, used);
    info.size = used;
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, sizeof(cache)));
    CHECK(!kosdec_tm2x_open_disc(&m, &d));
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_VIDEO && at == v+8);
    le(v+4, 5);
    CHECK(!kosdec_tm2x_open(&m, read_at, &used, used));
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_AVI_ERROR);
    le(v+4, 3);
    memmove(buf+2048, buf, used);
    memset(buf, 0, 2048);
    memcpy(buf, "AFS", 3);
    le(4, 2);
    le(8, 2048);
    le(12, used);
    le(16, 4096);
    le(20, 8);
    unsigned limit = 4104;
    struct kosdec_afs archive;
    struct kosdec_afs_member member;
    CHECK(!kosdec_afs_open(&archive, archive_read, &limit, limit));
    CHECK(!kosdec_afs_get(&archive, 0, &member));
    CHECK(!kosdec_tm2x_open_afs(&m, &member));
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_VIDEO && at == v+8);
    uint8_t temp[8];
    CHECK(!m.read(m.user, at, temp, len));
    CHECK(m.read(m.user, used-1, temp, 2));
    CHECK(m.read(m.user, UINT32_MAX, temp, 2));
    info.size = limit;
    CHECK(!kosdec_tm2x_disc_init(&d, 7, cache, sizeof(cache)));
    CHECK(!kosdec_afs_open(&archive, kosdec_tm2x_disc_read_at, &d, d.bytes));
    CHECK(!kosdec_afs_get(&archive, 0, &member));
    CHECK(!kosdec_tm2x_open_afs(&m, &member));
    CHECK(kosdec_tm2x_next(&m, &at, &len) == KOSDEC_TM2X_VIDEO && at == v+8);
    CHECK(m.read(m.user, used-1, temp, 2));
    CHECK(!kosdec_afs_open(&archive, archive_read, &limit, limit));
    le(12, used-1); /* Bytes still present in the archive, outside this member. */
    CHECK(!kosdec_afs_get(&archive, 0, &member));
    CHECK(kosdec_tm2x_open_afs(&m, &member));
    CHECK(!kosdec_afs_get(&archive, 1, &member));
    CHECK(kosdec_tm2x_open_afs(&m, &member));
    return 0;
}

/* A copied run followed by a new displacement and, finally, a predicted
   block which needs the last copied pixel's delta. Vary row alignment. */
static int copy_runs(void) {
    static _Alignas(32) uint8_t images[2][8*128];
    for(unsigned extra = 0; extra <= 8; ++extra) {
        unsigned pitch = 112 + extra;
        memset(images, 0xa5, sizeof(images));
        CHECK(!kosdec_tm2x_init_pitched(&c, 56, 8, pitch,
                                        images[0], images[1], sizeof(images[0])));
        for(unsigned pass = 0; pass < 2; ++pass) {
            uint8_t key[4+35] = {0,0,0,35};
            /* Seven mode-12 blocks; luma steps once per block. */
            for(unsigned j = 0; j < 7; ++j)
                key[4+14+3*j+2] = 1;
            uint8_t inter[] = {0,0,0,23, 0,2,0,0, 0,0, 0,0, 0,0,
                               0,2,3,0, 0,0, 1,1,0,0, 0,0,0};
            used = 0;
            if(pass)
                record(6, inter, sizeof(inter));
            else
                record(6, key, sizeof(key));
            uint8_t info[18] = {0,8,0,56,1,25,0,0,pass ? 2 : 0};
            record(21, info, sizeof(info));
            record(9, (uint8_t[]){8,7,1}, 3);
            if(!pass) {
                record(2, (uint8_t[]){0,2,0,0,0,1}, 6);
                record(2, (uint8_t[]){1,1,0,0}, 4);
            }
            else
                record(11, (uint8_t[]){0,0,1,0}, 4);
            record(11, (uint8_t[]){12,0,1,pass}, 4);
            uint8_t book[520] = {8,0,0,2,0,1,0,1};
            for(unsigned i = 0; i < 256; ++i) {
                book[8+2*i] = 1;
                book[9+2*i] = i;
            }
            record(10, book, sizeof(book));
            const uint8_t *out;
            CHECK(!kosdec_tm2x_decode(&c, buf, used, &out));
            for(unsigned y = 0; y < 8; ++y) {
                for(unsigned x = 0; x < pitch; ++x) {
                    unsigned expected = 0xa5;
                    if(x < 112) {
                        unsigned sx = pass && x >= 64 ? x-4 : x;
                        expected = !(x & 1) ? 128 :
                            pass && x >= 96 ? 134 : 129 + sx/16;
                    }
                    CHECK(out[y*pitch+x] == expected);
                }
            }
        }
    }
    return 0;
}

static int split_audio(void) {
    used = 0;
    unsigned first = begin("01wb", NULL, 3);
    memcpy(buf+first+8, (uint8_t[]){1,0,0}, 3);
    finish(first);
    finish(begin("00db", NULL, 0));
    unsigned last = begin("01wb", NULL, 2);
    memcpy(buf+last+8, (uint8_t[]){0,0x1a}, 2);
    finish(last);
    tm_audio_t a = { .avi = { .read = read_at, .user = &used, .end = used,
        .audio = 2, .video = 1, .channels = 1, .sample_rate = 22050,
        .audio_tag = 0x61, .block_bytes = 5 } };
    uint8_t block[4096];
    int16_t pcm[3];
    size_t n;
    CHECK(tm_supported(&a.avi));
    CHECK(tm_block(&a, block, pcm, 3, &n) == 1 && n == 3);
    CHECK(pcm[0] == 1 && pcm[1] == 3 && pcm[2] == -1);
    CHECK(!tm_block(&a, block, pcm, 3, &n));
    a.avi.cursor = 0;
    le(last+4, 1);
    CHECK(tm_block(&a, block, pcm, 3, &n) < 0);
    a.avi.cursor = 0;
    a.avi.audio_tag = 1;
    a.avi.sample_bits = 16;
    a.avi.block_bytes = 2;
    CHECK(tm_supported(&a.avi));
    CHECK(tm_block(&a, block, pcm, 3, &n) == 1 && n == 2);
    CHECK(pcm[0] == 1 && pcm[1] == 0);
    return 0;
}

int main(void) {
    int rc = neutral_run();
    if(!rc)
        rc = paired_rows();
    if(!rc)
        rc = video();
    if(!rc)
        rc = dimensions();
    if(!rc)
        rc = copy_runs();
    if(!rc)
        rc = disc_io();
    if(!rc)
        rc = container();
    if(!rc)
        rc = split_audio();
    if(rc)
        printf("failed line %d\n", rc);
    else
        puts("TM2X (22 sizes), split audio, AVI and direct-disc AFS: passed");
    return !!rc;
}
