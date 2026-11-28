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
    bool fill_before_error, wrong_identity, stop_timeout, start_error, clock_unqualified;
    bool hold_playback;
    unsigned opens, seals;
    unsigned gain_begins, gain_delay, gain_closes;
    unsigned start_tl, live_tl;
    bool gain_unsupported, gain_defer, gain_stale, gain_close_retry;
};

extern struct sfd_stream_mock mock;
#endif
