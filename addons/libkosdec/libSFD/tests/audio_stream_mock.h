#ifndef SFD_AUDIO_STREAM_TEST_MOCK_H
#define SFD_AUDIO_STREAM_TEST_MOCK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct sfd_stream_mock {
    const int16_t *expected;
    size_t samples;
    unsigned channels, expected_ring;
    unsigned polls, fills, starvation, terminal, stops;
    int next_poll_error;
    bool defer_fill, fill_pending;
    bool fill_before_error, wrong_identity, stop_timeout, start_error, clock_unqualified;
    bool hold_playback;
    unsigned opens, seals;
    unsigned gain_begins, gain_delay, gain_closes;
    unsigned start_tl, live_tl;
    bool gain_unsupported, gain_defer, gain_stale, gain_close_retry;
    bool gain_left_only, gain_wrong_right_tl;
    unsigned pan_begins, pan_delay, start_pan[2], live_pan[2];
    bool pan_defer, pan_wrong_right, pan_partial, pan_stage_unsupported;
};

extern struct sfd_stream_mock mock;
#endif
