#include "vq_shared_dc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct vq_shared_dc {
    pvr_ptr_t allocation;
    size_t bytes, count;
    enum { READY, COLLECTING, SUBMITTED, UNCERTAIN } state;
    pvr_render_ticket_t ticket;
    vq_shared_dc_view_t views[];
};

static int bind_views(vq_shared_dc_t *g, pvr_ptr_t storage,
                      const vq_shared_t *asset) {
    for (size_t i = 0; i < asset->count; ++i) {
        const vq_shared_view_t *view = &asset->views[i];
        pvr_txr_surface_t surface;
        pvr_ptr_t address;
        if (pvr_txr_surface_bind_vq(&surface, storage, asset->bytes,
                view->width, view->height, PVR_TXR_SURFACE_RGB565,
                view->declared_entries, false) < 0 ||
            pvr_txr_surface_get_texture_address(&surface, &address) < 0)
            return -errno;
        g->views[i] = (vq_shared_dc_view_t){
            address, view->width, view->height, pvr_txr_surface_pvr_format(&surface)
        };
    }
    return 0;
}

int vq_shared_dc_open(vq_shared_dc_t **out, const vq_shared_t *asset) {
    if (!out || *out)
        return -EINVAL;
    int rc = vq_shared_validate(asset);
    if (rc)
        return rc;
    vq_shared_dc_t *g = calloc(1, sizeof(*g) + asset->count * sizeof(*g->views));
    if (!g)
        return -ENOMEM;
    g->count = asset->count;
    size_t prefix = 0;
    for (;;) {
        g->bytes = prefix + asset->bytes;
        g->allocation = pvr_mem_malloc(g->bytes);
        if (!g->allocation) {
            free(g);
            return -ENOMEM;
        }
        void *storage = (uint8_t *)g->allocation + prefix;
        rc = bind_views(g, storage, asset);
        if (!rc) {
            /* Same synchronous CPU policy as checked PVR surface
             * upload; the destination remains private until return. */
            memcpy(storage, asset->data, asset->bytes);
            *out = g;
            return 0;
        }
        pvr_mem_free(g->allocation);
        if (rc != -ERANGE || prefix || !asset->min_vram_offset) {
            free(g);
            return rc;
        }
        prefix = asset->min_vram_offset;
    }
}

int vq_shared_dc_sample(vq_shared_dc_t *g, size_t index, vq_shared_dc_view_t *view) {
    if (!g || !view || index >= g->count)
        return -EINVAL;
    if (g->state != READY && g->state != COLLECTING)
        return -EBUSY;
    *view = g->views[index];
    g->state = COLLECTING;
    return 0;
}

int vq_shared_dc_finish(vq_shared_dc_t *const *groups, size_t count,
                        pvr_render_ticket_t *ticket) {
    if (!groups || !count || !ticket)
        return -EINVAL;
    for (size_t i = 0; i < count; ++i)
        if (!groups[i] || groups[i]->state != COLLECTING)
            return -EINVAL;
    if (pvr_scene_finish_tracked(ticket) < 0) {
        int rc = -errno;
        for (size_t i = 0; i < count; ++i)
            groups[i]->state = UNCERTAIN;
        return rc;
    }
    for (size_t i = 0; i < count; ++i) {
        groups[i]->ticket = *ticket;
        groups[i]->state = SUBMITTED;
    }
    return 0;
}

int vq_shared_dc_retire(vq_shared_dc_t *g) {
    if (!g)
        return -EINVAL;
    if (g->state == READY)
        return 0;
    if (g->state != SUBMITTED)
        return -EBUSY;
    pvr_render_stage_t stage;
    if (pvr_render_ticket_get_stage(&g->ticket, &stage) < 0)
        return -errno;
    if (stage < PVR_RENDER_STAGE_COMPLETE)
        return -EBUSY;
    g->state = READY;
    return 0;
}

int vq_shared_dc_close(vq_shared_dc_t **group) {
    if (!group)
        return -EINVAL;
    if (!*group)
        return 0;
    int rc = vq_shared_dc_retire(*group);
    if (rc)
        return rc;
    pvr_mem_free((*group)->allocation);
    free(*group);
    *group = NULL;
    return 0;
}

size_t vq_shared_dc_reserved_bytes(const vq_shared_dc_t *g) {
    return g ? g->bytes : 0;
}
