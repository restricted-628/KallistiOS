/* Copyright (C) 2026 Joseph Black */
/* Optional Dreamcast retained PCM output for Sofdec audio. */
#ifndef KOSDEC_SFD_AUDIO_STREAM_H
#define KOSDEC_SFD_AUDIO_STREAM_H
#include <kosdec/sfd_audio.h>
#include <kosdec/sfd_present.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_audio_stream;

struct kosdec_sfd_audio_stream_status {
    size_t queued_frames;
    uint64_t committed_frames;
    uint64_t source_frames; /* Qualified source position, including explicit steps. */
    uint64_t discarded_frames; /* Real frames skipped by successful held steps. */
    bool codec_end; /* End of the current record, which may be one of several. */
    bool clock_valid;
    bool source_output_end;
};

size_t kosdec_sfd_audio_stream_workspace_size(void);
size_t kosdec_sfd_audio_stream_workspace_alignment(void);

/* One serialized owner supplies disjoint storage and a fresh audio decoder.
   pcm has space for two samples per frame, even for an unknown channel count.
   ring_frames is the device ring per channel and is at most pcm_frames.
   If present is supplied, the stream supplies qualified audio time.
   Start binds audio by default. An explicitly selected alternate
   presentation clock keeps its own source and clock position.
   Keep all these resources alive through successful stop. */
struct kosdec_sfd_audio_stream *kosdec_sfd_audio_stream_init(
    void *workspace, size_t workspace_bytes, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_present *present, int16_t *pcm, size_t pcm_frames,
    uint32_t ring_frames);

/* Feed the selected track using kosdec_sfd_audio_write and finish the compressed input
   after its final packet. Decode here on the owner, outside device fill.
   Each call decodes at most one group. All operations return positive errno.
   EAGAIN means the producer needs compressed bytes or room in the PCM ring. */
int kosdec_sfd_audio_stream_decode(struct kosdec_sfd_audio_stream *stream);

/* Opt into checked device volume before start. This profile covers
   44.1 kHz with an 8192-frame mono ring or a 20480-frame mono or stereo
   ring and requires observed raw TL support. For stereo, applied volume
   advances after both channels acknowledge. The owner applies the normal
   volume request in start and poll. */
int kosdec_sfd_audio_stream_enable_gain(struct kosdec_sfd_audio_stream *stream);

/* Last checked volume setting for the active lease. This is historical
   while a newer request is pending. No device access. False leaves the
   output untouched. */
bool kosdec_sfd_audio_stream_get_applied_volume(const struct kosdec_sfd_audio_stream *stream,
    int *tenths_db);

/* Opt into checked device pan before start. Uses the same rate and ring
   profile as checked volume. The two controls can be enabled together.
   The owner applies the normal pan requests in start and poll. */
int kosdec_sfd_audio_stream_enable_pan(struct kosdec_sfd_audio_stream *stream);

/* Last checked signed pan setting for an active channel. This is
   historical while a newer request is pending. No device access.
   False leaves the output untouched. */
bool kosdec_sfd_audio_stream_get_applied_pan(const struct kosdec_sfd_audio_stream *stream,
    unsigned channel, int *pan);

/* Opt into active pause before START on a Flycast-pause build of both
   libSFD and Audio. This profile uses a 16384-frame device ring and
   44.1 kHz Sofdec audio. It uses the normal volume and pan defaults.
   Give it 4 * ring_frames int16_t scratch samples, disjoint from the
   audio FIFO. Keep scratch alive through successful stop. */
int kosdec_sfd_audio_stream_enable_flycast_pause(struct kosdec_sfd_audio_stream *stream,
    int16_t *scratch, size_t samples);

/* Start after the PCM FIFO contains a full device ring or a finite shorter
   record has decoded. EAGAIN before lease acquisition asks for more decode.
   A presenter requires a first selected audio PTS. Initialize the KOS sound runtime
   before start. Stop after any failed start that acquired a lease. */
int kosdec_sfd_audio_stream_start(struct kosdec_sfd_audio_stream *stream);

/* Service on the same owner at sub-ring cadence, interleaving decode and
   output. EAGAIN after successful start permits a later poll. Update the
   presenter's clock only from this lease's qualified played source count. */
int kosdec_sfd_audio_stream_poll(struct kosdec_sfd_audio_stream *stream);

/* Snapshot of the last service result. Source output end requires a sealed
   generation and a qualified cursor crossing on every channel. */
bool kosdec_sfd_audio_stream_get_status(const struct kosdec_sfd_audio_stream *stream,
    struct kosdec_sfd_audio_stream_status *status);

/* Stop closes admission. On error retain the stream, decoder, buffers and
   presentation state and retry stop. Success releases the callback's
   context dependency. Audio retains its played device reservation. */
int kosdec_sfd_audio_stream_stop(struct kosdec_sfd_audio_stream *stream,
    uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
