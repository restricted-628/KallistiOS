#ifndef KOSDEC_SFD_PRESENT_INTERNAL_H
#define KOSDEC_SFD_PRESENT_INTERNAL_H

#include <kosdec/sfd_present.h>

static inline bool sfd_present_backend_valid(const struct kosdec_sfd_render_backend *backend) {
    return backend && backend->upload && backend->retire &&
           !!backend->submit + !!backend->submit_picture + !!backend->submit_surfaces == 1;
}

enum sfd_present_abort {
    SFD_PRESENT_NO_ABORT, SFD_PRESENT_CANCELLED, SFD_PRESENT_FAILED, SFD_PRESENT_TITLE_STOPPING
};

enum sfd_present_abort sfd_present_abort_reason(const struct kosdec_sfd_present *present);
enum kosdec_sfd_present_result sfd_present_stop(struct kosdec_sfd_present *present, bool title_stop);

/* Audio attachment respects a previously selected alternate clock. */
bool sfd_present_start_audio(struct kosdec_sfd_present *present, uint64_t first_pts,
    uint32_t source_hz);

enum kosdec_sfd_present_result sfd_present_stage_unanchored(
    struct kosdec_sfd_present *present, const struct kosdec_sfd_mpeg_frame *frame);
void sfd_present_shift_timing(struct kosdec_sfd_mpeg_timing *timing, uint64_t shift);
void sfd_present_anchor_pictures(struct kosdec_sfd_present *present, uint64_t shift);
bool sfd_present_waiting_for_anchor(const struct kosdec_sfd_present *present);

bool sfd_present_decode_cutoff(const struct kosdec_sfd_present *present,
    uint32_t lead_ticks, uint64_t *pts);

/* Snapshot of last qualified observation, independent of scheduling. */
bool sfd_present_last_time(const struct kosdec_sfd_present *present, bool preparing,
    uint64_t *count, uint32_t *units_per_second);

typedef void (*sfd_present_effect_latch_fn)(void *renderer, size_t slot, bool effect);
bool sfd_present_set_frame_effect(struct kosdec_sfd_present *present,
    kosdec_sfd_frame_effect_fn effect, void *context, sfd_present_effect_latch_fn latch);
bool sfd_present_in_effect(const struct kosdec_sfd_present *present);

typedef void (*sfd_present_step_commit_fn)(void *context, uint32_t ticks);
enum kosdec_sfd_present_result sfd_present_audio_step(struct kosdec_sfd_present *present,
    uint32_t ticks, struct kosdec_sfd_mpeg_frame *out, sfd_present_step_commit_fn commit,
    void *context);
bool sfd_present_audio_step_pending(const struct kosdec_sfd_present *present);

/* Serialized by the renderer's owner. Texture reads are independent of
   CPU frame loans and of the built-in draw's own render receipt. */
const struct kosdec_sfd_render_backend *sfd_present_backend(
    const struct kosdec_sfd_present *present);
/* Binding identity survives ordinary render stop. Discovery closes at destroy. */
const struct kosdec_sfd_render_backend *sfd_present_bound_renderer(
    const struct kosdec_sfd_present *present);
enum kosdec_sfd_present_result sfd_present_pin_surface(
    struct kosdec_sfd_present *present, size_t *slot, size_t *picture);
void sfd_present_unpin_surface(struct kosdec_sfd_present *present);

#endif
