/* Copyright (C) 2026 Joseph Black */

#include "demux_internal.h"
#include "mpeg_internal.h"
#include "present_internal.h"
#include "workspace_internal.h"

#include <stdalign.h>

struct title_layout {
    struct kosdec_sfd_workspace_requirements work;
    size_t player, decoder, coded, queue, present, surfaces;
    size_t decoder_bytes, present_bytes, surface_bytes;
};

static bool title_layout(const struct kosdec_sfd_title_config *config, struct title_layout *layout) {
    if(!config || !sfd_mpeg_coded_capacity_valid(config->video_coded_bytes) ||
       (config->audio_stream_id && !sfd_audio_stream_id(config->audio_stream_id)))
        return false;

    layout->decoder_bytes = kosdec_sfd_mpeg_stream_workspace_size_for_profile(config->profile);
    const size_t decoder_alignment = kosdec_sfd_mpeg_stream_workspace_alignment();
    layout->present_bytes = kosdec_sfd_present_workspace_size_for_profile(config->picture_slots, config->profile);
    layout->surface_bytes = kosdec_sfd_surface_workspace_size(config->surface_points);
    if(!layout->present_bytes || (config->surface_points && !layout->surface_bytes))
        return false;

    struct kosdec_sfd_workspace_requirements *work = &layout->work;
    if(!sfd_workspace_take(work, kosdec_sfd_player_workspace_size(),
       kosdec_sfd_player_workspace_alignment(), &layout->player))
        return false;
    if(config->external_decoder) {
        work->decoder_bytes = layout->decoder_bytes;
        work->decoder_alignment = decoder_alignment;
    } else if(!sfd_workspace_take(work, layout->decoder_bytes, decoder_alignment, &layout->decoder))
        return false;

    size_t end;
    return sfd_workspace_take(work, config->video_coded_bytes, 1, &layout->coded) &&
           sfd_workspace_take(work, config->input_queue_bytes, 1, &layout->queue) &&
           sfd_workspace_take(work, layout->present_bytes, kosdec_sfd_present_workspace_alignment(),
               &layout->present) &&
           (!layout->surface_bytes || sfd_workspace_take(work, layout->surface_bytes,
               alignof(struct kosdec_sfd_surface_point), &layout->surfaces)) &&
           sfd_workspace_take(work, 0, work->alignment, &end);
}

bool kosdec_sfd_title_measure(const struct kosdec_sfd_title_config *config,
    struct kosdec_sfd_workspace_requirements *requirements) {
    struct title_layout layout = {0};
    if(!requirements || !title_layout(config, &layout))
        return false;
    *requirements = layout.work;
    return true;
}

bool kosdec_sfd_title_init(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_title_config *config,
    const struct kosdec_sfd_render_backend *backend, struct kosdec_sfd_title_parts *out) {
    struct title_layout layout = {0};
    if(!out || !title_layout(config, &layout) ||
       !sfd_workspace_storage_valid(storage, &layout.work) ||
       (backend && !sfd_present_backend_valid(backend)) ||
       (config->surface_points && (!backend || !backend->submit_surfaces)))
        return false;

    uint8_t *base = storage->memory;
    const struct kosdec_sfd_player_config player_config = {
        .picture_workspace = config->external_decoder ? storage->decoder_memory : base + layout.decoder,
        .picture_workspace_bytes = layout.decoder_bytes,
        .coded = base + layout.coded,
        .coded_bytes = config->video_coded_bytes,
        .input_queue = config->input_queue_bytes ? base + layout.queue : NULL,
        .input_queue_bytes = config->input_queue_bytes,
        .expose_audio = config->expose_audio, .profile = config->profile,
        .audio_stream_id = config->audio_stream_id
    };
    struct kosdec_sfd_player *player = kosdec_sfd_player_init(base + layout.player,
        kosdec_sfd_player_workspace_size(), &player_config);
    struct kosdec_sfd_present *present = kosdec_sfd_present_init_profile(base + layout.present,
        layout.present_bytes, config->picture_slots, config->profile);
    if(!player || !present ||
       (backend && !kosdec_sfd_present_bind_renderer(present, backend)) ||
       (layout.surface_bytes && !kosdec_sfd_present_set_surfaces(present, base + layout.surfaces,
           layout.surface_bytes, config->surface_points)))
        return false;

    *out = (struct kosdec_sfd_title_parts){.player = player, .present = present};
    return true;
}
