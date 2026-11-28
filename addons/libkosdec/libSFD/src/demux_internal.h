#ifndef KOSDEC_SFD_DEMUX_INTERNAL_H
#define KOSDEC_SFD_DEMUX_INTERNAL_H

#include <kosdec/sfd.h>

/* DONE consumes the complete B9 padding, leaving the next pack unread. */
enum kosdec_sfd_demux_result sfd_demux_feed_segment(struct kosdec_sfd_demux *demux,
    const uint8_t *input, size_t bytes, bool final_input, size_t *consumed,
    struct kosdec_sfd_packet *packet);

#endif
