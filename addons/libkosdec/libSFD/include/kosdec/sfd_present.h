/* Copyright (C) 2026 Joseph Black */
/* Caller-owned display-order picture staging and presentation scheduling. */
#ifndef KOSDEC_SFD_PRESENT_H
#define KOSDEC_SFD_PRESENT_H
#include <kosdec/sfd_mpeg.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_present;

enum kosdec_sfd_present_result {
    KOSDEC_SFD_PRESENT_OK,
    KOSDEC_SFD_PRESENT_FRAME,
    KOSDEC_SFD_PRESENT_UNTIMED,
    KOSDEC_SFD_PRESENT_EMPTY,
    KOSDEC_SFD_PRESENT_FULL,
    KOSDEC_SFD_PRESENT_NO_CLOCK,
    KOSDEC_SFD_PRESENT_EARLY,
    KOSDEC_SFD_PRESENT_PAUSED,
    KOSDEC_SFD_PRESENT_BUSY,
    KOSDEC_SFD_PRESENT_INVALID,
    KOSDEC_SFD_PRESENT_RETRY,
    KOSDEC_SFD_PRESENT_RENDER_ERROR
};

enum kosdec_sfd_vsync_cadence {
    KOSDEC_SFD_VSYNC_NTSC, /* 60000/1001 field events/sec */
    KOSDEC_SFD_VSYNC_PAL,  /* 50 field events/sec */
    KOSDEC_SFD_VSYNC_VGA   /* 60 field events/sec */
};

enum kosdec_sfd_scanout_format {
    KOSDEC_SFD_SCANOUT_RGB555,
    KOSDEC_SFD_SCANOUT_RGB565,
    KOSDEC_SFD_SCANOUT_RGB888_PACKED,
    KOSDEC_SFD_SCANOUT_RGB0888
};

/* Describe the mode already selected by the application. One interlaced
   update count spans two fields. Latency 2 uses two movie texture slots;
   latency 1 or 3 uses three. Scanout format describes the framebuffer. */
struct kosdec_sfd_display_mode {
    enum kosdec_sfd_vsync_cadence cadence;
    enum kosdec_sfd_scanout_format format;
    uint16_t width, height, update_count;
    uint8_t latency;
    bool interlaced;
};

/* Apply to one presenter. Window/auto drawing uses the supplied viewport.
   Existing picture loans, texture contents and render receipts survive.
   A renderer requires enough reserved slots. A shrink that would strand
   an owned upload or exceed the new limit must be retried after retirement.
   A successful call begins a new display-field observation epoch.
   Bind or re-anchor the media clock separately when its cadence changes. */
bool kosdec_sfd_present_set_display_mode(struct kosdec_sfd_present *present,
    const struct kosdec_sfd_display_mode *mode);
bool kosdec_sfd_present_get_display_mode(const struct kosdec_sfd_present *present,
    struct kosdec_sfd_display_mode *mode);

/* Supply physical display fields even when media time is audio-driven or
   immediate. New picture decisions require a qualified field separated
   from the previous decision by the update interval. A repeated sample
   cannot advance the interval. Redraw and retirement remain available. */
bool kosdec_sfd_present_observe_display_field(struct kosdec_sfd_present *present,
    bool qualified, uint32_t field_counter);

/* Sample one expected picture opportunity after the producer's service
   turn. Supported for NTSC interlace with one picture per field pair.
   Returns true when a new qualified opportunity has no queued picture.
   Call only while expecting more video. Managed playback calls this
   itself. Repeated observations and renderer backpressure do not count. */
bool kosdec_sfd_present_note_display_opportunity(struct kosdec_sfd_present *present);

/* Read this title epoch's decoder-starvation count. Returns false
   for other scanout modes or invalid arguments, leaving out untouched. */
bool kosdec_sfd_present_get_starvation_count(const struct kosdec_sfd_present *present, uint64_t *out);

enum kosdec_sfd_sync_mode {
    KOSDEC_SFD_SYNC_IMMEDIATE,
    KOSDEC_SFD_SYNC_VSYNC,
    KOSDEC_SFD_SYNC_AUDIO
};

/* Same-title positions measured from first_pts. The field counter is
   the raw observation at elapsed_fields. A zero audio_hz means that
   audio timing is unavailable, so AUDIO selects the field clock. */
struct kosdec_sfd_sync_clock {
    uint64_t first_pts, elapsed_fields, source_frames;
    uint32_t field_counter, audio_hz;
    enum kosdec_sfd_vsync_cadence cadence;
    bool field_valid, audio_valid;
};

/* Select the clock for future presentation decisions. Immediate accepts
   NULL. A timed selection needs a qualified observation from its effective
   source. The new clock uses its own elapsed position. This can run with
   pictures queued or borrowed, and leaves admitted draws and their receipts
   owned. Held or closing presenters reject changes. Failure leaves the
   current clock and deadlines intact. The caller owns source retirement. */
bool kosdec_sfd_present_set_sync_mode(struct kosdec_sfd_present *present,
    enum kosdec_sfd_sync_mode mode, const struct kosdec_sfd_sync_clock *clock);

size_t kosdec_sfd_present_workspace_size(size_t slots);
size_t kosdec_sfd_present_workspace_alignment(void);

/* The queue and its copied planes fit in this one caller-owned workspace.
   Initialize once per title epoch after any previous loans have retired.
   Serialize all calls and keep other objects disjoint from the workspace. */
struct kosdec_sfd_present *kosdec_sfd_present_init(void *workspace,
    size_t bytes, size_t slots);

size_t kosdec_sfd_present_workspace_size_for_profile(size_t slots,
    enum kosdec_sfd_picture_profile profile);
struct kosdec_sfd_present *kosdec_sfd_present_init_profile(void *workspace,
    size_t bytes, size_t slots, enum kosdec_sfd_picture_profile profile);

/* Copy matching-profile planes and timing from a display-order frame.
   Full-alpha copies opacity into the same slot as color.
   After OK the decoder's loan can be released. FULL preserves the queue
   and the caller's input loan. A queued head on loan still uses its slot. */
enum kosdec_sfd_present_result kosdec_sfd_present_stage(
    struct kosdec_sfd_present *present, const struct kosdec_sfd_mpeg_frame *frame);
/* Number of occupied slots, including loans, renders and any retained picture. */
size_t kosdec_sfd_present_queued(const struct kosdec_sfd_present *present);
/* True when no staged picture is waiting for its first presentation
   decision to retire. A retained picture and an admitted refresh may
   remain. Use checked stop before reclaiming renderer storage. */
bool kosdec_sfd_present_drained(const struct kosdec_sfd_present *present);

/* Select a single clock mode per initialized title. On success, immediate
   mode admits queued pictures without a clock or a PTS deadline. */
bool kosdec_sfd_present_set_immediate(struct kosdec_sfd_present *present);

/* Bind the movie's PTS origin to a qualified field counter from the active
   display. The owner samples it once per poll (e.g. pvr_get_vbl_count on KOS)
   and keeps the display/counter epoch alive. Use the measured cadence of
   field events, independent of how often the renderer changes its image. */
bool kosdec_sfd_present_bind_vsync(struct kosdec_sfd_present *present,
    uint64_t first_pts, enum kosdec_sfd_vsync_cadence cadence, uint32_t field_counter);

/* Extend the field counter across a 32-bit wrap. Consecutive qualified samples
   must be less than 2^31 field events apart. An invalid or backwards reading
   withholds running time until the next qualified sample. The first qualified
   sample after a hold resets the raw baseline without adding held fields. */
bool kosdec_sfd_present_observe_vsync(struct kosdec_sfd_present *present,
    bool qualified, uint32_t field_counter);

struct kosdec_sfd_vsync_audio_sample {
    uint64_t source_frames;
    bool qualified;
};

/* Observe one field counter across an owner's title slots. The optional
   audio array supplies same-epoch source samples by slot. A missing field
   invalidates field-paced observers and leaves audio-led clocks alone.
   A missing audio array leaves audio-led clocks to their audio owners.
   On a qualified field, an unqualified audio sample invalidates only its
   matching audio-led clock. Immediate, unbound, paused and stopped slots
   need no observation.

   Each updated entry reports whether that slot accepted an observation.
   Holes report false. Bad arrays, duplicate presenters or a count above
   KOSDEC_SFD_PRESENT_UPLOAD_SLOTS reject the whole pass. A zero count is
   allowed. Serialize the titles, with arrays disjoint from the results
   and workspace storage. This pass performs no device work. */
bool kosdec_sfd_present_vsync_pass(struct kosdec_sfd_present *const *titles,
    size_t count, bool qualified, uint32_t field_counter,
    const struct kosdec_sfd_vsync_audio_sample *audio, bool *updated);

/* Bind the first selected audio PTS and nominal source Hz once per title. Do this only
   when the first audio PTS is known. Zero is a valid timestamp. */
bool kosdec_sfd_present_bind_audio(struct kosdec_sfd_present *present,
    uint64_t first_pts, uint32_t source_hz);

/* Report the Audio-qualified monotonic count of real source frames from the
   bound title, excluding silence. Supply false on a missing observation.
   Reject a regressing value and invalidate the running clock. The caller
   checks the audio session/generation and supplies fresh observations.
   The queue ignores observations during a logical hold. */
bool kosdec_sfd_present_observe(struct kosdec_sfd_present *present,
    bool qualified, uint64_t source_frames);

/* Switch picture deadlines to the display fields after a qualified, natural
   output drain. The owner supplies the final played source count and a fresh
   field counter. The count must match the last valid audio observation.
   Continue with observe_vsync; get_time keeps the final real source count. */
bool kosdec_sfd_present_end_audio(struct kosdec_sfd_present *present,
    uint64_t final_source_frames, enum kosdec_sfd_vsync_cadence cadence,
    uint32_t field_counter);

/* Holds presentation and the last known time. Sample the clock at the hold
   boundary before setting paused. Clearing a hold in a clocked mode needs a
   fresh qualified observation before output resumes. The caller owns any
   corresponding pause of the decoder and audio device. */
void kosdec_sfd_present_pause(struct kosdec_sfd_present *present, bool paused);
/* Return a count and units per second. Audio uses source frames and nominal
   Hz, immediate uses 0/1, and VSync uses fields scaled by the cadence
   denominator, with the cadence numerator as units per second. Returns false
   with outputs untouched while a clock is unbound or unqualified. */
bool kosdec_sfd_present_get_time(const struct kosdec_sfd_present *present,
    uint64_t *count, uint32_t *units_per_second);

/* FRAME and UNTIMED borrow the head until release; other results leave out
   unchanged. UNTIMED means missing PTS or, in a clocked mode, an ambiguous
   half-wrap separation. The caller decides how to handle that frame.
   A deadline before the clock anchor is due at elapsed count zero.
   No automatic late-frame dropping.
   Release only after the renderer has finished reading the copied planes.
   The pull/release path is available before binding a texture backend. */
/* Held pixels are contiguous Y, then Cb, then Cr. */
enum kosdec_sfd_present_result kosdec_sfd_present_pull(
    struct kosdec_sfd_present *present, struct kosdec_sfd_mpeg_frame *out);
/* Borrow one staged, timed picture while the caller-presented video queue
   is paused on a qualified VSync clock. Supply one picture's duration in
   integral fields, such as two for 29.97 fps at 59.94 Hz. FRAME advances
   the held clock by that duration and leaves the queue paused. Release the
   loan after rendering, as with pull. Every other result leaves time and
   out untouched. The caller owns decoder service and audio. Available
   before binding a texture backend. */
enum kosdec_sfd_present_result kosdec_sfd_present_step(struct kosdec_sfd_present *present,
    uint32_t fields_per_picture, struct kosdec_sfd_mpeg_frame *out);

enum kosdec_sfd_present_result kosdec_sfd_present_release(
    struct kosdec_sfd_present *present);

/* One backend per title. Callbacks execute synchronously on the owner.
   They may not reenter the presentation queue. Maintain a separate texture
   for each slot, indexed from zero through slots - 1. Backend/context,
   textures and outstanding device work must outlive the queue's ownership. */
enum kosdec_sfd_render_event {
    KOSDEC_SFD_RENDER_OK,
    KOSDEC_SFD_RENDER_RETRY,
    KOSDEC_SFD_RENDER_ERROR,
    KOSDEC_SFD_RENDER_OWNED_ERROR,
    KOSDEC_SFD_RENDER_DROPPED
};

/* Destination quad in pixels. A size of -1 uses the backend's automatic
   size on that axis. Depth is 1 (near) through 65536 (far). Brightness
   modulates RGB and the offset adds the same amount to each channel. */
struct kosdec_sfd_display {
    float x, y, width, height, depth;
    uint8_t brightness, brightness_offset;
    bool visible, bilinear;
};

/* Settings belong to one presentation epoch. They can be staged before
   binding a renderer and apply to submit_picture or submit_surfaces on the
   next draw attempt, including for already uploaded textures. Invalid
   values, a bound unstyled renderer, and closing epochs leave them unchanged. */
bool kosdec_sfd_present_set_display(struct kosdec_sfd_present *present,
    const struct kosdec_sfd_display *display);
bool kosdec_sfd_present_get_display(const struct kosdec_sfd_present *present,
    struct kosdec_sfd_display *display);

/* Four points per quad in top-left, top-right, bottom-left, bottom-right
   strip order. x/y are destination pixels, depth ranges from 1 to 65536,
   and image_x/y are source pixel coordinates. Colors are packed ARGB8
   for per-vertex modulation (including alpha) and additive offset. */
struct kosdec_sfd_surface_point {
    float x, y, depth, image_x, image_y;
    uint32_t argb, offset_argb;
};

enum kosdec_sfd_draw_mode {
    KOSDEC_SFD_DRAW_SURFACES,
    KOSDEC_SFD_DRAW_WINDOW,
    KOSDEC_SFD_DRAW_AUTO
};

/* Destination and source rectangles in pixels. Width and height are
   coordinate spans, as used to build the four quad corners. */
struct kosdec_sfd_auto_layout {
    float x, y, width, height;
    float image_x, image_y, image_width, image_height;
};

/* Compute default AUTO placement and sampling for a source and viewport.
   The viewport clips the submitted quad as usual. Any zero dimension
   returns false and leaves the output untouched. The geometry calculation
   can be used by other renderers independently of libSFD's decoder. */
bool kosdec_sfd_layout_auto(uint16_t source_width, uint16_t source_height,
    uint16_t viewport_width, uint16_t viewport_height,
    struct kosdec_sfd_auto_layout *layout);

/* After binding submit_surfaces, select geometry for subsequent draws
   or configure the next epoch after checked stop. A pending stop rejects
   mode changes. SURFACES is the default and uses the attached points.
   WINDOW builds one quad. A size of -1 uses the viewport extent.
   AUTO derives size from the fixed source geometry and centers the sharp
   2x mapping. A nonzero display origin overrides both default coordinates.
   WINDOW and AUTO default to bilinear until display settings are supplied.
   SURFACES may use a zero viewport. */
bool kosdec_sfd_present_set_draw_mode(struct kosdec_sfd_present *present,
    enum kosdec_sfd_draw_mode mode, uint16_t viewport_width, uint16_t viewport_height);

/* Storage for a positive multiple of four points. Zero means invalid. */
size_t kosdec_sfd_surface_workspace_size(size_t points);

/* Attach after binding submit_surfaces. Each quad begins at the same
   origin at native image size with full image coordinates and the current
   display depth and colors. The presenter owns the aligned, disjoint
   workspace until successful replacement or successful stop_render.
   Failed attachment preserves the previous points and storage. */
bool kosdec_sfd_present_set_surfaces(struct kosdec_sfd_present *present,
    void *workspace, size_t bytes, size_t points);
/* Replace or read a single point. Failed calls preserve their outputs
   and the configuration. Edits take effect at the next draw attempt. */
bool kosdec_sfd_present_set_surface_point(struct kosdec_sfd_present *present,
    size_t index, const struct kosdec_sfd_surface_point *point);
bool kosdec_sfd_present_get_surface_point(const struct kosdec_sfd_present *present,
    size_t index, struct kosdec_sfd_surface_point *point);

enum kosdec_sfd_surface_color_kind {
    KOSDEC_SFD_SURFACE_MODULATION,
    KOSDEC_SFD_SURFACE_OFFSET
};

struct kosdec_sfd_surface_color {
    float alpha, red, green, blue;
};

/* Each component is in [0, 1]. Setting a color multiplies each component
   by 255 and truncates to a byte. Reading divides the stored bytes by 255.
   Only the selected color changes. Invalid calls leave state and output
   untouched, with the same draw and storage lifetime as other point edits. */
bool kosdec_sfd_present_set_surface_color(struct kosdec_sfd_present *present,
    size_t index, enum kosdec_sfd_surface_color_kind kind,
    const struct kosdec_sfd_surface_color *color);
bool kosdec_sfd_present_get_surface_color(const struct kosdec_sfd_present *present,
    size_t index, enum kosdec_sfd_surface_color_kind kind,
    struct kosdec_sfd_surface_color *color);

struct kosdec_sfd_render_backend {
    void *context;
    /* Upload is synchronous. No callback result retains a CPU-plane borrow
       or a pending texture write. OK confirms the complete texture copy. */
    enum kosdec_sfd_render_event (*upload)(void *context, size_t texture_slot,
        const struct kosdec_sfd_mpeg_frame *frame);
    /* OK admits a draw and transfers texture use to the backend until retire.
       RETRY or ERROR certifies no texture use began. If ownership cannot be
       ruled out, return OWNED_ERROR to pin the texture and close admission. */
    enum kosdec_sfd_render_event (*submit)(void *context, size_t texture_slot,
        size_t picture_index, bool timed);
    /* OK confirms display and texture retirement. DROPPED confirms retirement
       without display. RETRY and ERROR leave the texture pinned. Match the
       actual draw receipt for this slot, even after a submit OWNED_ERROR. */
    enum kosdec_sfd_render_event (*retire)(void *context, size_t texture_slot);
    /* Supply exactly one submit callback. The display snapshot
       is borrowed for this call. Suppress the built-in quad when invisible
       and return DROPPED if no device work owns the texture. DROPPED releases
       the backend's slot without a retire callback or display credit. If
       other composition uses the texture, report ownership and retire it
       normally, with DROPPED if the movie quad was never shown. */
    enum kosdec_sfd_render_event (*submit_picture)(void *context, size_t texture_slot,
        size_t picture_index, bool timed, const struct kosdec_sfd_display *display);
    /* Same admission and retirement contract as submit_picture. Use the
       supplied points for geometry and colors, and display for visibility
       and filtering. One texture is shared across all quads in the call.
       Copy any borrowed data needed after return before admitting work. */
    enum kosdec_sfd_render_event (*submit_surfaces)(void *context, size_t texture_slot,
        size_t picture_index, bool timed, const struct kosdec_sfd_display *display,
        const struct kosdec_sfd_surface_point *points, size_t point_count);
};

/* One video frame acquired for texture upload. frame_number is the
   zero-based load ordinal. picture_index is the staged decoder index.
   time is signed, relative to the epoch's first timed picture, in 90 kHz
   ticks. units_per_second is zero when that timestamp is unavailable. */
struct kosdec_sfd_effect_frame {
    uint64_t frame_number;
    size_t picture_index;
    int64_t time;
    uint32_t units_per_second;
};

typedef void (*kosdec_sfd_frame_effect_fn)(void *context,
    const struct kosdec_sfd_effect_frame *frame);

struct kosdec_sfd_render_counts {
    size_t decoded_waiting; /* Staged CPU frames waiting for upload. */
    size_t display_waiting; /* Uploaded textures waiting for draw admission. */
    size_t rendering; /* Pending draw decisions and any retained current picture. */
    uint64_t uploaded, displayed; /* Confirmed copies and distinct pictures displayed. */
};

/* Bind once, with no CPU frame loan outstanding. Already staged frames
   remain in order. Copies the backend description. */
bool kosdec_sfd_present_bind_renderer(struct kosdec_sfd_present *present,
    const struct kosdec_sfd_render_backend *backend);

/* Enable repeated submission of the current picture on an empty bound
   renderer with two or more slots. The backend keeps each uploaded texture's
   contents reserved and readable until that slot is uploaded again or
   checked stop returns OK. A successful retirement frees the draw receipt.
   The same texture may be submitted again after that receipt, including
   after a confirmed drop. Restart preserves this backend contract. */
bool kosdec_sfd_present_enable_redraw(struct kosdec_sfd_present *present);

/* Request one timed picture in the paused, renderer-bound video queue
   on a qualified VSync clock. Supply its duration in integral fields.
   OK reserves one step; normal upload, draw and retire service it.
   Held time advances only after a successful display receipt. A dropped
   draw completes without advancing time. A second request while busy
   changes nothing. Clearing pause cancels an unsubmitted request;
   after draw admission wait for retirement before clearing pause.
   The caller owns decoder service and audio. */
enum kosdec_sfd_present_result kosdec_sfd_present_request_step(
    struct kosdec_sfd_present *present, uint32_t fields_per_picture);

/* One upload from the CPU queue, regardless of the display deadline. */
enum kosdec_sfd_present_result kosdec_sfd_present_upload(struct kosdec_sfd_present *present);
/* One draw from the texture queue when its picture is due. With redraw
   enabled, reuse the idle current picture if no new picture can be selected.
   Untimed pictures are reported through the backend's timed argument. */
enum kosdec_sfd_present_result kosdec_sfd_present_draw(struct kosdec_sfd_present *present);
/* Observe one outstanding draw in submission order. Also runs while paused
   or stopping. RETRY and RENDER_ERROR leave the same draw outstanding. */
enum kosdec_sfd_present_result kosdec_sfd_present_retire(struct kosdec_sfd_present *present);

#define KOSDEC_SFD_PRESENT_UPLOAD_SLOTS 32u
#define KOSDEC_SFD_PRESENT_DRAW_SLOTS 8u

struct kosdec_sfd_draw_pass_result {
    enum kosdec_sfd_present_result retire, draw;
};

/* Separate passes for a caller's title and renderer slot arrays. Upload
   visits ascending title slots, and draw visits descending renderer slots.
   Each visits once and writes results by slot. NULL slots report EMPTY.
   Duplicate presenters, counts above the slot limit and missing arrays
   for a nonempty pass return false before any work. A zero count is a
   successful no-op. Serialize the arrays and presenters through the call;
   results must have count elements disjoint from the input and workspaces. */
bool kosdec_sfd_present_upload_pass(struct kosdec_sfd_present *const *titles,
    size_t count, enum kosdec_sfd_present_result *results);
/* Check one outstanding receipt before attempting one new draw per slot.
   A retire error reports BUSY for that draw. RETRY keeps the older texture
   pinned and allows a new draw from an independent slot. The backend must
   support receipt checks in this phase. The caller owns the scene scope. */
bool kosdec_sfd_present_draw_pass(struct kosdec_sfd_present *const *renderers,
    size_t count, struct kosdec_sfd_draw_pass_result *results);

/* Execute the main presentation pass. Validate both slot arrays before
   doing any work, then upload in ascending title order and retire/draw
   in descending renderer order. Both arrays may reference the same
   presenter once each. A slot fault is recorded in its result and the
   pass continues. False means invalid arguments and leaves both result
   arrays unchanged. Keep the results disjoint from one another, the
   input arrays and all workspaces. The caller services input, stages
   decoded pictures and owns any backend scene scope. */
bool kosdec_sfd_present_service_pass(struct kosdec_sfd_present *const *titles,
    size_t title_count, enum kosdec_sfd_present_result *uploads,
    struct kosdec_sfd_present *const *renderers, size_t renderer_count,
    struct kosdec_sfd_draw_pass_result *draws);

/* Close stage/upload/draw admission. BUSY preserves in-flight ownership,
   so keep polling retire and retry stop. OK discards the remaining CPU
   and upload queue, releases the retained picture and surface storage,
   and preserves totals. */
enum kosdec_sfd_present_result kosdec_sfd_present_stop_render(struct kosdec_sfd_present *present);

/* Begin another render epoch after stop_render returns OK. The owner must
   make the bound backend's slots ready for new uploads, including slots
   from discarded uploads. Keep the backend, viewport, mode and display
   settings. Reset the clock, pause, queue and counters. Bind the new clock
   and attach surface storage again if needed. A failed call changes nothing. */
bool kosdec_sfd_present_restart_render(struct kosdec_sfd_present *present);

/* Count distinct pictures acquired by upload service, including acquisitions
   whose transfer retries or fails. A retry of the same staged picture
   counts once. Checked stop preserves the total and restart resets it.
   False leaves the output untouched. */
bool kosdec_sfd_present_get_load_count(const struct kosdec_sfd_present *present,
    uint64_t *count);

bool kosdec_sfd_present_get_render_counts(const struct kosdec_sfd_present *present,
    struct kosdec_sfd_render_counts *counts);

#ifdef __cplusplus
}
#endif
#endif
