#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sh4der_kos_scene.h>

static unsigned quads;
static int refuse;
int pvr_geometry_sink_emit(pvr_geometry_sink_t *sink, const pvr_vertex_t *v, size_t count) {
    assert(sink && count == 4);
    if(refuse) {
        errno = ENOSPC;
        return -1;
    }
    for(unsigned i = 0; i < 4; ++i) {
        assert(v[i].flags == (i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX));
        assert(v[i].z > 0 && v[i].oargb == 0 && v[i].u >= 0 && v[i].u <= 1);
    }
    ++quads;
    return 0;
}

int main(void) {
    uint32_t rgb[] = {0xff234567};
    sh4der_kos_receiver_t receiver = {rgb, 1};
    pvr_chunk_vertex_attributes_t attr = {.index = 0};
    pvr_vertex_t v = {.argb = 0x82334455, .oargb = 0xaabbccdd, .u = .25f};
    pvr_vertex_t expected = v;
    expected.argb = 0x82234567;
    assert(sh4der_kos_receiver_vertex(NULL, &attr, NULL, &v, &receiver) == 0);
    assert(!memcmp(&v, &expected, sizeof(v)));
    attr.index = 1;
    assert(sh4der_kos_receiver_vertex(NULL, &attr, NULL, &v, &receiver) == -1);
    assert(!memcmp(&v, &expected, sizeof(v)));

    sh4der_impact_t events;
    sh4der_impact_budget_t budget;
    pvr_geometry_sink_t sink = {0};
    const sh4der_spark_view_t view = {
        .right = {1, 0, 0}, .up = {0, 1, 0}, .fwd = {0, 0, 1}, .near_z = .1f, .focal_px = 64};
    const sh4der_spark_screen_t screen = {.cx = 64, .cy = 64, .focal_y_px = 64};
    sh4der_impact_reset(&events);
    sh4der_impact_budget_init(&budget, &events);
    assert(sh4der_kos_impact_emit(&events, &view, &screen, &budget, SH4DER_IMPACT_ADD, 2, &sink) == 0);
    assert(sh4der_impact_spawn(&events, SH4DER_IMPACT_ROCKET, 0, 0, 3));
    sh4der_impact_step(&events, .12f);
    sh4der_impact_budget_init(&budget, &events);
    int n = sh4der_kos_impact_emit(&events, &view, &screen, &budget, SH4DER_IMPACT_ADD, 2, &sink);
    assert(n > 0 && (unsigned)n == quads);
    refuse = 1;
    sh4der_impact_budget_init(&budget, &events);
    assert(sh4der_kos_impact_emit(&events, &view, &screen, &budget, SH4DER_IMPACT_ADD, 2, &sink) < 0 &&
           errno == ENOSPC);
    puts("Scene receiver, impact strip packets and sink refusal PASS");
    return 0;
}
