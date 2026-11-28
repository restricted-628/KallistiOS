#ifndef SFD_DISC_MOCK_H
#define SFD_DISC_MOCK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct sfd_disc_mock {
    const uint8_t *source, *source_b;
    const char *path, *path_b;
    size_t length, length_b;
    size_t start, span, start_b, span_b;
    unsigned opens, closes, submits, cancels, destroys, busy_destroys, polls, byte_reads;
    bool bios, wrong_backend;
    int read_error, read_error_b;
};

extern struct sfd_disc_mock disc_mock;
#endif
