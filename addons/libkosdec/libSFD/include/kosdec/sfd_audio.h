/* Copyright (C) 2026 Joseph Black */
/* Optional Sofdec audio-to-ADX PCM adapter. Link this consumer with libADX. */
#ifndef KOSDEC_SFD_AUDIO_H
#define KOSDEC_SFD_AUDIO_H
#include <kosdec/sfd.h>
#include <kosdec/adx_joint_reader.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_audio;

struct kosdec_sfd_audio_info {
    struct kosdec_adx_info adx;
    uint64_t record_bytes; /* Validated/consumed bytes, without mux suffix. */
    uint32_t frames_decoded;
    bool has_first_pts;
    uint64_t first_pts; /* Raw 33-bit C0 timestamp in 90 kHz ticks. */
};

size_t kosdec_sfd_audio_workspace_size(void);
size_t kosdec_sfd_audio_workspace_alignment(void);

/* The caller owns and serializes all disjoint buffers through close.
   Initialize unused or successfully closed storage. The compressed ring
   holds one finite, loop-free ADX record incrementally. */
struct kosdec_sfd_audio *kosdec_sfd_audio_init(void *workspace, size_t workspace_bytes,
    uint8_t *coded, size_t coded_bytes);

/* Submit an event for the selected audio track from the title, or an accurately described suffix of
   that event. OK may be short. While the ring is full, read PCM before
   retrying. Advance data, bytes and offset by consumed before retrying.
   Release the title's event after all its bytes have been accepted. After
   ADX DONE, further bytes for that track are consumed as mux suffix without copying. */
enum kosdec_adx_joint_status kosdec_sfd_audio_write(struct kosdec_sfd_audio *audio,
    const struct kosdec_sfd_packet *packet, size_t *consumed);

/* Seal after the last event for that track. A missing end record reports truncation
   through read. The end of the ADX record can precede program EOF. */
enum kosdec_adx_joint_status kosdec_sfd_audio_finish(struct kosdec_sfd_audio *audio);

/* Read at most one ADX group. Reserve two channels until metadata is known.
   Output is caller-owned interleaved PCM16. DONE means codec completion. */
struct kosdec_adx_joint_read_result kosdec_sfd_audio_read(struct kosdec_sfd_audio *audio,
    int16_t *pcm, size_t frames);

/* Returns ADX DONE when metadata is available. The first PTS is recorded
   only if the first nonempty audio submission begins a packet carrying PTS.
   This is source timing, independent of a device playback cursor. */
enum kosdec_adx_status kosdec_sfd_audio_get_info(const struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_info *info);

/* Renderer controls have their own software state and never change the
   decoded PCM or clock. Volume clamps to -999..0 tenths of a decibel.
   Pan clamps to -15..15. Pan access requires a known active channel
   from ADX metadata. Initial pan is center for mono or L/R for stereo. */
bool kosdec_sfd_audio_set_volume(struct kosdec_sfd_audio *audio, int tenths_db);
bool kosdec_sfd_audio_get_volume(const struct kosdec_sfd_audio *audio, int *tenths_db);
bool kosdec_sfd_audio_set_pan(struct kosdec_sfd_audio *audio, unsigned channel, int pan);
bool kosdec_sfd_audio_get_pan(const struct kosdec_sfd_audio *audio, unsigned channel, int *pan);

struct kosdec_sfd_audio_output {
    int16_t tenths_db;
    int8_t pan[2];
    unsigned channels;
};

/* Read the software requests without touching the sink. Before channel
   discovery, return the requested volume with zero channels and pan.
   A NULL adapter denotes an audio-free title and returns a neutral tuple.
   A closed adapter returns false with the output untouched. */
bool kosdec_sfd_audio_get_requested_output(const struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_output *out);

/* Bind one callback/context at the first attempt in each audio epoch.
   A different pair returns EBUSY. Invoke outside device fill on the owner.
   The sink receives a borrowed tuple and returns zero for checked success,
   EAGAIN only before any write, or a positive terminal errno. Never reenter
   the audio adapter from this callback. It must not retain the tuple pointer.
   Service returns EAGAIN for incomplete metadata or a no-write retry. A
   terminal sink error is sticky, invalidates applied settings and requires
   the owner to retire the sink before rebuilding the audio epoch. */
typedef int (*kosdec_sfd_audio_apply_fn)(void *context,
    const struct kosdec_sfd_audio_output *settings);
int kosdec_sfd_audio_service_output(struct kosdec_sfd_audio *audio,
    kosdec_sfd_audio_apply_fn apply, void *context);
/* Snapshot of the last sink-confirmed tuple. False leaves out untouched. */
bool kosdec_sfd_audio_get_applied_output(const struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_output *out);

/* Retires reader and compressed input loans. Retry a failed close before
   freeing or rebinding storage. No audio device or producer is owned here. */
enum kosdec_adx_joint_status kosdec_sfd_audio_close(struct kosdec_sfd_audio *audio);

#ifdef __cplusplus
}
#endif
#endif
