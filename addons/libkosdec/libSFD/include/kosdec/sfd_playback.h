/* Copyright (C) 2026 Joseph Black */

#ifndef KOSDEC_SFD_PLAYBACK_H
#define KOSDEC_SFD_PLAYBACK_H
#include <kosdec/sfd_audio_stream.h>
#include <kosdec/sfd_workspace.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_playback;

struct kosdec_sfd_playback_config {
    struct kosdec_sfd_title_config title;
    size_t audio_coded_bytes, pcm_frames;
    uint32_t ring_frames;
    enum kosdec_sfd_vsync_cadence cadence;
};

struct kosdec_sfd_playback_parts {
    struct kosdec_sfd_title_parts title;
    struct kosdec_sfd_audio *audio;
    struct kosdec_sfd_audio_stream *stream;
    struct kosdec_sfd_playback *playback;
};

/* Include the audio decoder, stereo-capable PCM FIFO, stream and playback
   owner in a title's workspace. Set title.expose_audio. ring_frames
   specifies the device geometry and sizes only the CPU work; initialize
   the sound runtime separately. For a managed linked external joint, a
   separate title input queue of at least 4 KiB supplies compressed video
   read-ahead. Keep that queue disjoint from the joint storage. Audio can
   advance one program ahead of picture decode, with backpressure when
   the queue fills. False leaves requirements unchanged. */
bool kosdec_sfd_playback_measure(const struct kosdec_sfd_playback_config *config,
    struct kosdec_sfd_workspace_requirements *requirements);

/* Create fresh stopped parts under the same storage and optional render
   backend contract as title_init. Start a source after initialization.
   This call performs no allocation or device work. Link with libADX.
   False leaves out unchanged. */
bool kosdec_sfd_playback_workspace_init(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_playback_config *config,
    const struct kosdec_sfd_render_backend *backend, struct kosdec_sfd_playback_parts *out);

size_t kosdec_sfd_playback_workspace_size(void);
size_t kosdec_sfd_playback_workspace_alignment(void);

/* Combine a started title exposing its selected audio track, a fresh audio decoder and its
   retained stream attached to this presenter. All resources and disjoint
   buffers remain owned by one caller through successful stop. The caller
   presents and releases pictures using the presenter's pull interface.
   Reserve enough picture slots for the E0 prefix before audio starts.
   With linked program input, every segment must provide the selected track with a first
   PTS and the original sample rate and channel count. Reserve enough
   slots for pictures preceding that timestamp in each segment. */
struct kosdec_sfd_playback *kosdec_sfd_playback_init(void *workspace, size_t bytes,
    struct kosdec_sfd_player *player, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    enum kosdec_sfd_vsync_cadence cadence);

/* After successful stop, bind a prepared title, fresh audio decoder,
   stream and presenter. Carry the last volume request. Before the new
   ADX header is known, pan readback still shows the prior title's values.
   Header discovery establishes the defaults for the new channel count.
   Binding performs no device work. The caller supplies fresh resources. */
bool kosdec_sfd_playback_restart(struct kosdec_sfd_playback *playback,
    struct kosdec_sfd_player *player, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    enum kosdec_sfd_vsync_cadence cadence);

/* Select audio output before starting the player, or stage the setting
   after a successful playback stop for the next bind. With audio disabled
   the combined owner consumes audio without opening output and uses the
   qualified field clock for nominal audio synchronization. The caller
   keeps using the normal picture service and checked stop. A title with
   an admitted source cannot change this setting. */
bool kosdec_sfd_playback_set_audio_enabled(struct kosdec_sfd_playback *playback, bool enabled);

/* Request a presentation clock. Owner service applies the most recent
   request when the selected source can be qualified. Requests can precede
   audio start and survive checked stop/restart. Audio transport continues
   independently. An audio request with an exhausted source selects the
   field clock unless audio already led the natural tail. */
bool kosdec_sfd_playback_request_sync(struct kosdec_sfd_playback *playback,
    enum kosdec_sfd_sync_mode mode);

/* Enable normal synchronization (audio with qualified field fallback),
   or select immediate presentation. Uses the same request lifetime. */
bool kosdec_sfd_playback_set_synchronized(struct kosdec_sfd_playback *playback, bool enabled);

/* Enable adaptive decode scheduling from this owner's selected clock.
   lead_ticks is the display lead in 90 kHz ticks. This option is off
   by default. Disabling it suspends timed skips and preserves reference
   recovery already in progress. Checked restart retains the option. */
bool kosdec_sfd_playback_set_adaptive_sync(struct kosdec_sfd_playback *playback,
    bool enabled, uint32_t lead_ticks);

/* Change cached requests for this title. Accept them during prepare,
   play and after checked stop. A pending stop rejects changes. Volume
   uses tenths of a decibel and clamps to -999..0. Pan uses the configured
   channel count and clamps to -15..15. Channel discovery resets pan to
   the discovered width's defaults. Control application is an owner
   operation through the audio sink. */
bool kosdec_sfd_playback_request_volume(struct kosdec_sfd_playback *playback,
    int tenths_db);
bool kosdec_sfd_playback_request_pan(struct kosdec_sfd_playback *playback,
    unsigned channel, int pan);

/* Read requested volume and channel pan. A fresh title starts with the
   stereo pan defaults until format discovery. A checked stop preserves
   the final tuple even after the caller reuses old audio storage.
   This query is independent of device acknowledgement. */
bool kosdec_sfd_playback_get_requested_output(const struct kosdec_sfd_playback *playback,
    struct kosdec_sfd_audio_output *out);

/* Hold or resume an active Flycast-pause title on the audio clock.
   The first hold freezes device playback and title service at the same
   source boundary. Repeating the hold is idempotent. EAGAIN allows
   ordinary service before retrying. ETIMEDOUT leaves a pending cut:
   retry the same hold or checked stop. Resume starts at the first
   unread source frame. Returns a positive errno on failure. */
int kosdec_sfd_playback_set_paused(struct kosdec_sfd_playback *playback,
    bool paused, uint32_t timeout_ms);

/* Advance one picture while an active A/V title is held. Supply
   one picture's duration in source PCM frames, carrying any fractional
   remainder across successful steps. Pass out for caller rendering.
   FRAME or UNTIMED grants a loan and commits the matching source advance.
   Pass NULL for managed rendering. OK reserves the step, and only a
   successful draw retirement commits it. Resume waits for that receipt
   or cancellation. If the picture or audio is still being prepared, a
   bounded producer turn may run and return RETRY. The sound stays held. */
enum kosdec_sfd_present_result kosdec_sfd_playback_step(struct kosdec_sfd_playback *playback,
    uint32_t samples_per_picture, struct kosdec_sfd_mpeg_frame *out);

/* Read the combined title's last qualified count and units per second.
   A pending STOP holds the count until ownership retires. Checked stop
   and failed or unready playback report 0/1. The query performs no
   device or input work. A false return leaves both outputs untouched. */
bool kosdec_sfd_playback_get_time(const struct kosdec_sfd_playback *playback,
    uint64_t *count, uint32_t *units_per_second);

/* Service bounded input, decode and output once. Sample display fields on
   the same owner and service at sub-ring cadence. Long MPEG pulls check
   buffered audio against a monotonic timer. Zero includes ordinary
   backpressure. Positive errno is a latched failure except when stopping.
   ENOBUFS means the pre-audio picture queue prevented further input.
   After the final valid source clock, display fields pace remaining video. */
int kosdec_sfd_playback_service(struct kosdec_sfd_playback *playback,
    bool field_valid, uint32_t field_counter);

/* Read combined title status without servicing the input or devices.
   PLAYEND requires natural source EOF, checked audio stop after
   all-channel source output end, and logical picture drain.
   STOPPING persists through retryable explicit stop. False leaves
   state unchanged. */
bool kosdec_sfd_playback_get_status(const struct kosdec_sfd_playback *playback,
    enum kosdec_sfd_player_state *state);

/* True while the combined title reports natural PLAYEND. */
bool kosdec_sfd_playback_finished(const struct kosdec_sfd_playback *playback);

/* Close picture admission and stop the input and sound owners. Release
   any caller-held picture and poll outstanding draw and surface receipts
   before retrying EAGAIN. Retry a failed stop before freeing workspaces,
   source or callback buffers. The retained sound backend keeps its
   played allocation after checked stop. */
int kosdec_sfd_playback_stop(struct kosdec_sfd_playback *playback, uint32_t timeout_ms);

/* Destroy the current combined title after joining its existing input,
   picture and audio ownership. Pass parts for its current live binding.
   An unsuccessful call preserves those parts and blocks restart.
   Release held loans, poll outstanding receipts and retry. A successful
   call clears all parts and expires the component references. An empty
   collection succeeds. The sound backend keeps played allocations. */
int kosdec_sfd_playback_destroy(struct kosdec_sfd_playback_parts *parts, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
