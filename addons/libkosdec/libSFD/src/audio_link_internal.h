#ifndef KOSDEC_SFD_AUDIO_LINK_INTERNAL_H
#define KOSDEC_SFD_AUDIO_LINK_INTERNAL_H

#include <kosdec/sfd_audio_stream.h>

int sfd_audio_next_record(struct kosdec_sfd_audio *audio);
bool sfd_audio_first_pts(const struct kosdec_sfd_audio *audio, uint64_t *pts);
void sfd_audio_stream_link(struct kosdec_sfd_audio_stream *stream, bool read_ahead);
void sfd_audio_stream_link_finish(struct kosdec_sfd_audio_stream *stream);
int sfd_audio_stream_next_record(struct kosdec_sfd_audio_stream *stream, uint64_t *anchor);
bool sfd_audio_stream_origin(const struct kosdec_sfd_audio_stream *stream,
    uint64_t *pts, uint32_t *hz);

#endif
