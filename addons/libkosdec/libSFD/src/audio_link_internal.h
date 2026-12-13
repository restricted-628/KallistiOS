#ifndef KOSDEC_SFD_AUDIO_LINK_INTERNAL_H
#define KOSDEC_SFD_AUDIO_LINK_INTERNAL_H

#include <kosdec/sfd_audio_stream.h>

struct kosdec_sfd_playback;
/* One ADX group carries up to 32 source frames per channel. */
enum { SFD_AUDIO_CHECK_GROUPS = 32 };
int sfd_playback_service_clocked(struct kosdec_sfd_playback *playback,
    bool valid, uint32_t field, const volatile uint32_t *live_field);
int sfd_playback_audio_due(struct kosdec_sfd_playback *playback, uint32_t field);

int sfd_audio_next_record(struct kosdec_sfd_audio *audio);
bool sfd_audio_first_pts(const struct kosdec_sfd_audio *audio, uint64_t *pts);
uint32_t sfd_audio_poll_period_ms(const struct kosdec_sfd_audio_stream *stream);
bool sfd_audio_refill_pending(const struct kosdec_sfd_audio_stream *s);
void sfd_audio_stream_link(struct kosdec_sfd_audio_stream *stream, bool read_ahead);
void sfd_audio_stream_link_finish(struct kosdec_sfd_audio_stream *stream);
int sfd_audio_stream_next_record(struct kosdec_sfd_audio_stream *stream, uint64_t *anchor);
bool sfd_audio_stream_origin(const struct kosdec_sfd_audio_stream *stream,
    uint64_t *pts, uint32_t *hz);
/* Service an active device cut on the playback owner. */
int sfd_audio_stream_pause(struct kosdec_sfd_audio_stream *stream, bool paused,
    uint32_t timeout, int *fault);
bool sfd_audio_stream_can_step(const struct kosdec_sfd_audio_stream *stream, uint32_t frames);
void sfd_audio_stream_commit_step(void *stream, uint32_t frames);

#endif
