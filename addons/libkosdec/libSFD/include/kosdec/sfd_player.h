/* Copyright (C) 2026 Joseph Black */
/* Owner-serviced Sofdec program playback with borrowed output. */
#ifndef KOSDEC_SFD_PLAYER_H
#define KOSDEC_SFD_PLAYER_H
#include <kosdec/sfd.h>
#include <kosdec/sfd_mpeg.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_player;
struct kosdec_adx_joint;
struct kosdec_sfd_present;
struct kosdec_sfd_player_config {
    void *picture_workspace;
    size_t picture_workspace_bytes;
    uint8_t *coded, *input_queue;
    size_t coded_bytes, input_queue_bytes;
    bool expose_audio; /* True to loan the selected audio stream. */
    enum kosdec_sfd_picture_profile profile;
    uint8_t audio_stream_id; /* 0 selects C0; otherwise C0 through DF. */
};

enum kosdec_sfd_player_state {
    KOSDEC_SFD_PLAYER_STOPPED, KOSDEC_SFD_PLAYER_PREPARING,
    KOSDEC_SFD_PLAYER_PLAYING, KOSDEC_SFD_PLAYER_PLAYEND, KOSDEC_SFD_PLAYER_FAILED,
    KOSDEC_SFD_PLAYER_STOPPING
};

enum kosdec_sfd_player_result {
    KOSDEC_SFD_PLAYER_OK, KOSDEC_SFD_PLAYER_PROGRESS, KOSDEC_SFD_PLAYER_NEED_INPUT,
    KOSDEC_SFD_PLAYER_VIDEO, KOSDEC_SFD_PLAYER_AUDIO, KOSDEC_SFD_PLAYER_DONE,
    KOSDEC_SFD_PLAYER_FULL, KOSDEC_SFD_PLAYER_PAUSED, KOSDEC_SFD_PLAYER_BUSY,
    KOSDEC_SFD_PLAYER_INVALID, KOSDEC_SFD_PLAYER_ERROR,
    KOSDEC_SFD_PLAYER_SEGMENT_END
};

struct kosdec_sfd_player_info {
    enum kosdec_sfd_player_state state;
    bool paused;
    size_t video_frames, input_queued;
    size_t input_room; /* Total free push-ring bytes across wrap, zero for memory. */
    enum kosdec_sfd_demux_result demux_error;
    enum kosdec_sfd_mpeg_stream_result picture_error;
    int source_error; /* errno from a terminal input read or retirement. */
};

union kosdec_sfd_player_output {
    struct kosdec_sfd_mpeg_frame video;
    struct kosdec_sfd_packet audio;
};

size_t kosdec_sfd_player_workspace_size(void);
size_t kosdec_sfd_player_workspace_alignment(void);

/* Use disjoint caller-owned writable buffers through stop. Keep input,
   configuration and output objects disjoint from those buffers. Serialize calls
   on one owner. A NULL/zero queue omits push, file and owned-joint input.
   The picture workspace follows the decoder's size and alignment contract.
   Cache, MMU, presentation and device initialization belong to the caller. */
struct kosdec_sfd_player *kosdec_sfd_player_init(void *workspace,
    size_t workspace_bytes, const struct kosdec_sfd_player_config *config);

/* Read status with the matching presenter on the same owner. Use for
   a video-only title. PLAYEND requires decoder/source completion and
   all pictures accounted for. A retained final redraw may still be
   owned. Abandoned pictures or an owned draw error prevent PLAYEND.
   The query does no work. False leaves state unchanged. */
bool kosdec_sfd_title_get_status(const struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, enum kosdec_sfd_player_state *state);

/* Stop a video-only title with its matching presenter. Close picture
   admission and leave any CPU picture, draw or surface loan owned.
   Release or retire the loan, then retry BUSY. Success also checks source
   retirement. Reinitialize or restart the presenter for the next title. */
enum kosdec_sfd_player_result kosdec_sfd_title_stop(struct kosdec_sfd_player *player,
    struct kosdec_sfd_present *present);

/* Read the clock for a title and its caller-bound presenter. Active
   titles use the last qualified observation, including during a clock
   hold, temporary loss of position or source retirement. Immediate
   playback and inactive, unready or failed titles report 0/1. An
   already qualified audio clock or explicitly selected field clock may
   precede the first decoded picture.
   The owner supplies a presenter for the same title epoch and owns
   pause and service. A false return leaves both outputs untouched. */
bool kosdec_sfd_title_get_time(const struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, uint64_t *count, uint32_t *units_per_second);

/* Apply these settings to future picture decodes. The title retains
   them through successful stop and source replacement. Leave adjust_y16
   off when using the standard limited-range RGB565 converter. */
bool kosdec_sfd_player_set_decode_controls(struct kosdec_sfd_player *player,
    const struct kosdec_sfd_decode_controls *controls);

/* Set a cutoff in the active program stream's 33-bit, 90 kHz PTS domain.
   The owner supplies an observed deadline. Only B pictures with a valid
   PTS strictly before the cutoff are skipped before reconstruction.
   Missing, equal and half-cycle-ambiguous PTS retain normal decoding.
   Disable with enabled=false. New titles start with skipping disabled.
   Outstanding picture loans are unaffected. Raw MPV has no PES PTS. */
bool kosdec_sfd_player_set_skip_before_pts(struct kosdec_sfd_player *player,
    bool enabled, uint64_t pts);

/* Supply a qualified 33-bit PTS cutoff for the active program stream
   or raw MPV title. Raw MPV needs a usable coded time before reconstruction.
   I/P/B pictures strictly older than it may be discarded, up to
   max_consecutive timed discards before a decoded picture resets the limit.
   A missing observation or zero limit suspends new timed discards.
   After an I/P discard the decoder must recover its references even if the
   cutoff is later disabled. A new title resets the policy. Linked clips
   retain the cutoff and start their own reference history. */
bool kosdec_sfd_player_set_adaptive_skip(struct kosdec_sfd_player *player,
    bool qualified, uint64_t pts, unsigned max_consecutive);

/* Update adaptive scheduling before servicing an active title. Supply its presenter and the measured display lead in 90 kHz
   ticks. An immediate or unqualified presenter suspends timed discards. */
bool kosdec_sfd_title_observe_decode_clock(struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, uint32_t lead_ticks);

/* Select whether to skip B pictures with the recognized full-frame
   zero-motion, residual-free slice pattern. Applies to future pictures
   of the active title regardless of PTS. New sources begin disabled. */
bool kosdec_sfd_player_set_skip_empty_b(struct kosdec_sfd_player *player, bool enabled);

/* Select whether future selected audio packets are loaned or consumed without output.
   Initial value comes from expose_audio. An outstanding loan remains valid.
   After skipping selected audio payload, re-enable is available on successful stop or
   replacement of the source. These calls manage input admission only.
   For video-only playback the presentation owner can bind a field clock. */
bool kosdec_sfd_player_set_audio_enabled(struct kosdec_sfd_player *player, bool enabled);
bool kosdec_sfd_player_audio_enabled(const struct kosdec_sfd_player *player);

/* Successful start replaces the previous source and resets its counters.
   A held output loan makes replacement BUSY. Input begins at the first
   MPEG-1 pack. Memory remains borrowed and immutable through successful
   replacement or stop. When a playback owner is attached, check its
   stop before replacing the source and bind it to fresh output state. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_memory(
    struct kosdec_sfd_player *player, const uint8_t *input, size_t bytes);
enum kosdec_sfd_player_result kosdec_sfd_player_start_stream(
    struct kosdec_sfd_player *player);

/* Open a regular VFS file, using the configured input queue for read-ahead.
   Playback accepts a program stream or a single raw MPEG video sequence
   with a complete sequence end and optional recognized MPV footer.
   Service selects the input format from its leading bytes.
   No queue or held output loan prevents admission. An open/preflight error
   leaves the previous source intact and returns ERROR with errno set.
   The player owns the descriptor through EOF, stop or replacement. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_file(
    struct kosdec_sfd_player *player, const char *path);

/* Start from a caller-owned memory, ring or JOIN/SEPARATE queue joint.
   Link with libADX.
   Serialize the title and joint on the same owner. The player is the sole
   DATA consumer until done, checked stop or replacement. The producer may
   publish FREE loans between service calls and seals input with joint_finish.
   The player returns consumed prefixes and restores unused suffixes on stop
   or replacement. A failed retirement retains the joint for a stop retry.
   No internal input queue is needed. input_queued reports the current
   borrowed window's unread bytes. A competing DATA loan returns BUSY.

   A queue loan covers the whole head descriptor. Data processing remains
   bounded to 2048 input bytes at a time. Keep one spare queue node for
   mid-head stop or replacement, including after seal. If settlement needs
   a node and the pool is full, the title returns BUSY and retains the loan.
   On an open queue the owner can detach an unused FREE or auxiliary chunk
   on the same owner before retrying retirement. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint);

/* Expose the title's own ring over the configured input queue. Link with
   libADX. The first call reserves the queue and returns an empty joint.
   Later calls return the same joint without resetting it. Missing or
   invalid queue storage sets EINVAL. The first call returns EBUSY while
   default push or file playback is using the queue. Use start_joint or
   start_linked_mpv_joint to feed the ring as the producer, or start a
   named file and let the player fill and seal the same ring. A named
   file start takes an empty ring after retiring the old source.
   During file playback, use the returned handle only for queries.
   Call only on the player owner. The handle is tied to this player.
   Close and reset are managed by the player.

   Stop, source replacement and natural completion reset a bound owned
   joint after settling its DATA loans. An outstanding FREE loan delays
   retirement. Return it, then retry stop/replacement or service natural
   completion. The joint stays open for the next source. Close it through
   the player, after detaching it and settling all loans, before disposing
   of the buffers or using the configured queue for push playback.
   Close is idempotent. BUSY preserves the ring and its outstanding loans. */
struct kosdec_adx_joint *kosdec_sfd_player_get_input_joint(
    struct kosdec_sfd_player *player);
enum kosdec_sfd_player_result kosdec_sfd_player_close_input_joint(
    struct kosdec_sfd_player *player);

/* Use the same DATA ownership contract for a sequence of complete 320x240
   MPEG-1 video clips, at 30 or 30000/1001 fps. Each clip starts with a sequence
   header and ends with a sequence-end code. The optional MPV footer is
   accepted after each clip. Picture indices and 90 kHz PTS continue across
   clips. Seal the joint after the final complete clip; an empty open joint
   waits for the producer, including between clips. Link with libADX. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_linked_mpv_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint);

/* End the linked title when an observed empty joint follows a complete
   clip, or before the first clip if no input is available. Already queued
   clips remain eligible. The caller retains the writable joint after DONE
   and serializes producer publication with service. A partial clip or
   footer still needs its remaining bytes or explicit producer EOF. */
bool kosdec_sfd_player_release_linked_mpv(struct kosdec_sfd_player *player);

/* Read consecutive complete MPEG-1 program streams from one DATA joint.
   Each stream starts at a pack and includes B9 and its sector padding.
   SEGMENT_END follows the last picture and selected audio span of each segment,
   including the final one. It leaves output untouched with no output loan.
   Video indices and counts are title-wide; SCR/PTS/DTS remain in each
   segment's native clock domain. The owner services and drains each selected audio
   decoder/output epoch at the boundary before servicing the next segment.
   An empty open joint waits. Seal the joint to finish the title. Link
   with libADX. The combined playback owner can handle these boundaries
   when each segment has compatible, timestamped audio. Its optional
   compressed read-ahead keeps the segment events inside that owner. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_linked_program_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint);

/* Request logical end at the next empty DATA observation after a complete
   program. Queued programs still drain. Partial programs or padding
   require the remaining input, or report truncation on producer seal. */
bool kosdec_sfd_player_release_linked_program(struct kosdec_sfd_player *player);

/* Copy as much of the offered stream input as fits. FULL leaves a suffix.
   Paused or borrowed states permit writes. finish_input seals only a push
   stream after all its bytes were copied. Input must not alias the queue. */
enum kosdec_sfd_player_result kosdec_sfd_player_write(
    struct kosdec_sfd_player *player, const uint8_t *data, size_t bytes,
    size_t *consumed);
enum kosdec_sfd_player_result kosdec_sfd_player_finish_input(
    struct kosdec_sfd_player *player);

/* Each service call runs picture service, then advances at most one demux
   window, coded-input write, synchronous file read or joint data borrow.
   A queue can borrow a larger descriptor while processing up to 2048 input
   bytes at a time. Direct file service can additionally submit/poll one
   read or copy at most 2048 preloaded bytes into the input queue.
   Transient file reads and empty unsealed joints return
   NEED_INPUT for another service call.
   VIDEO and AUDIO select the union
   member and leave it valid until release. Further service and stop return
   BUSY while an output loan is held. A paused title holds its decode position.
   DONE follows complete program input, picture drain and output release. */
enum kosdec_sfd_player_result kosdec_sfd_player_service(
    struct kosdec_sfd_player *player, union kosdec_sfd_player_output *output);
enum kosdec_sfd_player_result kosdec_sfd_player_release(
    struct kosdec_sfd_player *player);
enum kosdec_sfd_player_result kosdec_sfd_player_pause(
    struct kosdec_sfd_player *player, bool paused);
/* BUSY can also indicate pending direct-file retirement, an outstanding
   owned-joint producer loan or queue settlement waiting for a node. In that case the state is STOPPING. Keep
   the source alive and retry before rebinding. */
enum kosdec_sfd_player_result kosdec_sfd_player_stop(
    struct kosdec_sfd_player *player);
void kosdec_sfd_player_get_info(const struct kosdec_sfd_player *player,
    struct kosdec_sfd_player_info *info);

/* Borrow the initialized decoder for read-only inspection on the player
   owner. The same pointer is available before start and after checked stop.
   Starting a source resets its counters in place. NULL or a title whose
   destruction has started returns NULL. Stop using the view before destroy
   or reinitialization of the player workspace. */
const struct kosdec_sfd_mpeg_stream *kosdec_sfd_player_get_decoder(
    const struct kosdec_sfd_player *player);

/* Counts completed video decodes for this title, including pictures held
   for reordering. Holds through pause, PLAYEND, failure and stop. A
   successful start resets it for the new title. */
size_t kosdec_sfd_player_decoded_pictures(const struct kosdec_sfd_player *player);

/* Count coded pictures consumed by the decoder's skip path. Holds
   through pause, PLAYEND, failure and checked stop. Start resets it. */
size_t kosdec_sfd_player_skipped_pictures(const struct kosdec_sfd_player *player);

struct kosdec_sfd_image_size {
    unsigned width, height;
};

/* Configured image dimensions in source pixels, available after init and
   independent of playback state or viewport size. The full-alpha
   profile reports the color region. False leaves the output untouched. */
bool kosdec_sfd_player_get_image_size(const struct kosdec_sfd_player *player,
    struct kosdec_sfd_image_size *size);

/* Counts decoded pictures still waiting to leave the title. Includes a
   borrowed video frame until release and pending reference-picture output.
   Pictures copied to a renderer and released no longer count. Zero after
   stop, PLAYEND or failure. Query only, including while paused. */
size_t kosdec_sfd_player_pending_pictures(const struct kosdec_sfd_player *player);

/* Read the pending-picture count and natural decoder drain together.
   Drained becomes true when service recognizes the final decoder end
   with all picture loans released. It can precede source retirement
   and stays true until successful stop or replacement. An intermediate
   linked clip or a pre-drain failure does not signal end. This query
   does not service the title. False leaves both outputs untouched. */
bool kosdec_sfd_player_get_decode_pool(const struct kosdec_sfd_player *player,
    size_t *pictures, bool *drained);

#ifdef __cplusplus
}
#endif
#endif
