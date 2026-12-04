#include "vq_shared_dc.h"
#include <assert.h>
#include <errno.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

static alignas(32) uint8_t vram[8192];
static unsigned allocations, frees, submissions, fail_submit;
static size_t at, reserved;
static uint64_t completed;

pvr_ptr_t pvr_mem_malloc(size_t bytes) {
    assert(!reserved && !(bytes % 32) && at + bytes <= sizeof(vram));
    reserved = bytes;
    ++allocations;
    return vram + at;
}
void pvr_mem_free(pvr_ptr_t ptr) {
    assert(reserved && ptr == vram + at);
    reserved = 0;
    ++frees;
}
int pvr_txr_surface_bind_vq(pvr_txr_surface_t *s, pvr_ptr_t base, size_t bytes,
                          uint32_t w, uint32_t h, int fmt, uint16_t entries,
                          bool mips) {
    assert(w == 8 && h == 8 && fmt == PVR_TXR_SURFACE_RGB565 && !mips);
    size_t offset = (uint8_t *)base - vram, bias = 2048 - 8 * entries;
    assert(bytes >= (size_t)8 * entries + 16);
    if (offset < bias) {
        errno = ERANGE;
        return -1;
    }
    s->address = vram + offset - bias;
    return 0;
}
int pvr_txr_surface_get_texture_address(const pvr_txr_surface_t *s, pvr_ptr_t *out) {
    *out = s->address;
    return 0;
}
uint32_t pvr_txr_surface_pvr_format(const pvr_txr_surface_t *s) {
    assert(s->address);
    return 7;
}
int pvr_scene_finish_tracked(pvr_render_ticket_t *ticket) {
    if (fail_submit) {
        errno = EIO;
        return -1;
    }
    ticket->id = ++submissions;
    return 0;
}
int pvr_render_ticket_get_stage(const pvr_render_ticket_t *ticket,
                               pvr_render_stage_t *stage) {
    assert(ticket->id && ticket->id <= submissions);
    *stage = ticket->id <= completed ? PVR_RENDER_STAGE_COMPLETE : PVR_RENDER_STAGE_RENDERING;
    return 0;
}

int main(void) {
    uint8_t data[96] = {0};
    vq_shared_view_t views[] = {{8,8,32,16,4,252}, {8,8,64,16,8,248}};
    vq_shared_t asset = {.bytes=96, .useful_bytes=64, .min_vram_offset=2016,
        .entries=4, .count=2, .data=data, .views=views};
    vq_shared_dc_t *g = NULL;
    vq_shared_dc_view_t a, b;
    pvr_render_ticket_t ticket;
    assert(vq_shared_dc_open(&g, &asset) == -EINVAL && !g && !allocations);
    memset(data+32,252,16);
    memset(data+64,248,16);
    assert(vq_shared_dc_open(&g, &asset) == 0);
    assert(allocations == 2 && frees == 1 && vq_shared_dc_reserved_bytes(g) == 2112);
    assert(!memcmp(data, vram+2016, sizeof(data)));
    assert(vq_shared_dc_sample(g, 0, &a) == 0 && a.address == vram);
    assert(vq_shared_dc_sample(g, 1, &b) == 0 && b.address == vram+32 && b.format == 7);
    assert(vq_shared_dc_close(&g) == -EBUSY && frees == 1);
    assert(vq_shared_dc_finish(&g, 1, &ticket) == 0 && ticket.id == 1);
    assert(vq_shared_dc_sample(g, 0, &a) == -EBUSY);
    assert(vq_shared_dc_close(&g) == -EBUSY && frees == 1);
    completed = 1;
    assert(vq_shared_dc_retire(g) == 0);
    assert(vq_shared_dc_sample(g, 1, &b) == 0);
    assert(vq_shared_dc_finish(&g, 1, &ticket) == 0 && ticket.id == 2);
    assert(vq_shared_dc_close(&g) == -EBUSY && frees == 1);
    completed = 2;
    assert(vq_shared_dc_close(&g) == 0 && !g && frees == 2);
    at = 4096;
    assert(vq_shared_dc_open(&g, &asset) == 0);
    assert(vq_shared_dc_reserved_bytes(g) == 96 && allocations == 3);
    assert(vq_shared_dc_sample(g, 0, &a) == 0);
    fail_submit = 1;
    assert(vq_shared_dc_finish(&g, 1, &ticket) == -EIO);
    assert(vq_shared_dc_close(&g) == -EBUSY && frees == 2);
    /* Fixture teardown substitutes for a full PVR shutdown. The public
       live-device API intentionally still refuses to free this handle. */
    puts("libVQ shared owner: placement fallback, one copy, exact ticket, failed-submit retention passed");
    /* ASan leak detectors see this retained owner through a static root. */
    static vq_shared_dc_t *volatile retained;
    retained = g;
    assert(retained);
    return 0;
}
