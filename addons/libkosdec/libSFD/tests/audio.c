/* Synthetic C0 record and compressed-ring backpressure regression. */
#include <kosdec/sfd_audio.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HEADER = 288, FRAMES = 65, FOOTER = 18, SUFFIX = 71 };

static size_t make_record(uint8_t *p, unsigned channels) {
    const uint8_t fields[] = {
        0x80, 0, 1, 28, 3, 18, 4, channels, 0, 0, 0xac, 0x44,
        0, 0, 0, FRAMES, 1, 0xf4, 5, 0
    };
    memcpy(p, fields, sizeof(fields));
    memcpy(p + HEADER - 6, "(c)CRI", 6);
    for(unsigned block = 0; block < 3 * channels; ++block) {
        uint8_t *b = p + HEADER + block * 18;
        b[1] = (uint8_t)(block + 1);
        for(unsigned i = 2; i < 18; ++i)
            b[i] = (uint8_t)(i * 7 + block * 19);
    }
    size_t footer = HEADER + 3 * channels * 18;
    p[footer] = 0x80;
    p[footer + 1] = 1;
    p[footer + 3] = FOOTER - 4;
    memset(p + footer + FOOTER, 0xff, SUFFIX);
    return footer + FOOTER;
}

struct sink_probe {
    struct kosdec_sfd_audio_output last;
    unsigned calls;
    int error;
};

static int apply_output(void *context, const struct kosdec_sfd_audio_output *settings) {
    struct sink_probe *probe = context;
    ++probe->calls;
    probe->last = *settings;
    return probe->error;
}

static void exercise_output(struct kosdec_sfd_audio *audio, unsigned channels,
    struct sink_probe *probe) {
    int value = 123;
    assert(kosdec_sfd_audio_get_volume(audio, &value) && value == -90);
    assert(kosdec_sfd_audio_get_pan(audio, 0, &value) && value == (channels == 1 ? 0 : -15));
    assert(kosdec_sfd_audio_get_pan(audio, 1, &value) == (channels == 2));
    if(channels == 2)
        assert(value == 15);
    struct kosdec_sfd_audio_output request;
    assert(kosdec_sfd_audio_get_requested_output(audio, &request));
    assert(request.channels == channels && request.tenths_db == -90 &&
           request.pan[0] == (channels == 1 ? 0 : -15) &&
           request.pan[1] == (channels == 1 ? 0 : 15));
    assert(!kosdec_sfd_audio_set_pan(audio, channels, 11));
    assert(kosdec_sfd_audio_service_output(audio, apply_output, probe) == 0);
    struct kosdec_sfd_audio_output applied;
    assert(kosdec_sfd_audio_get_applied_output(audio, &applied));
    assert(applied.channels == channels && applied.tenths_db == -90 &&
           applied.pan[0] == (channels == 1 ? 0 : -15) &&
           applied.pan[1] == (channels == 1 ? 0 : 15));
    assert(kosdec_sfd_audio_service_output(audio, apply_output, probe) == 0 && probe->calls == 1);
    struct sink_probe other = {0};
    assert(kosdec_sfd_audio_service_output(audio, apply_output, &other) == EBUSY && !other.calls);

    assert(kosdec_sfd_audio_set_volume(audio, -5000));
    assert(kosdec_sfd_audio_get_volume(audio, &value) && value == -999);
    assert(kosdec_sfd_audio_set_pan(audio, 0, 18));
    assert(kosdec_sfd_audio_get_pan(audio, 0, &value) && value == 15);
    if(channels == 2) {
        assert(kosdec_sfd_audio_set_pan(audio, 1, -128));
        assert(kosdec_sfd_audio_get_pan(audio, 1, &value) && value == -15);
    }
    probe->error = EAGAIN;
    assert(kosdec_sfd_audio_service_output(audio, apply_output, probe) == EAGAIN);
    assert(probe->calls == 2 && probe->last.tenths_db == -999 && probe->last.pan[0] == 15);
    assert(kosdec_sfd_audio_get_applied_output(audio, &applied) && applied.tenths_db == -90);
    assert(kosdec_sfd_audio_get_requested_output(audio, &request) &&
           request.tenths_db == -999 && request.pan[0] == 15);
    probe->error = 0;
    assert(kosdec_sfd_audio_service_output(audio, apply_output, probe) == 0);
    assert(probe->calls == 3 && kosdec_sfd_audio_get_applied_output(audio, &applied));
    assert(applied.tenths_db == -999 && applied.pan[0] == 15 &&
           applied.pan[1] == (channels == 1 ? 0 : -15));
}

static void exercise(void *workspace, size_t workspace_bytes, unsigned channels,
                     bool truncated, bool has_pts, uint8_t stream_id) {
    uint8_t record[HEADER + 3 * 2 * 18 + FOOTER + SUFFIX] = {0};
    size_t record_bytes = make_record(record, channels);
    size_t wire_bytes = truncated ? record_bytes - 1 : record_bytes + SUFFIX;
    uint8_t ring[47];
    struct kosdec_sfd_audio *audio = kosdec_sfd_audio_init(workspace, workspace_bytes, ring, sizeof(ring));
    assert(audio);
    struct kosdec_sfd_audio_info info;
    assert(kosdec_sfd_audio_get_info(audio, &info) == KOSDEC_ADX_NEED_INPUT);
    struct sink_probe probe = {0};
    int setting = 123;
    assert(kosdec_sfd_audio_get_volume(audio, &setting) && setting == 0);
    assert(!kosdec_sfd_audio_get_pan(audio, 0, &setting) && setting == 0);
    assert(!kosdec_sfd_audio_set_pan(audio, 0, 9));
    assert(kosdec_sfd_audio_set_volume(audio, -90));
    struct kosdec_sfd_audio_output request;
    assert(kosdec_sfd_audio_get_requested_output(audio, &request) &&
           !request.channels && request.tenths_db == -90 &&
           !request.pan[0] && !request.pan[1]);
    assert(kosdec_sfd_audio_service_output(audio, apply_output, &probe) == EAGAIN && !probe.calls);

    const uint64_t pts = (UINT64_C(1) << 33) - 11;
    struct kosdec_sfd_packet empty = { .stream_id = 0xe0, .has_pts = true, .pts = 123 };
    size_t n = 0;
    assert(kosdec_sfd_audio_write(audio, &empty, &n) == KOSDEC_ADX_JOINT_BAD_ARGUMENT);
    empty.stream_id = 0xc0;
    assert(kosdec_sfd_audio_write(audio, &empty, &n) == KOSDEC_ADX_JOINT_OK && !n);

    struct kosdec_sfd_packet p = {
        .data = record, .bytes = wire_bytes, .payload_bytes = (uint16_t)wire_bytes,
        .stream_id = stream_id, .has_pts = has_pts, .pts = pts
    };
    int16_t actual[FRAMES * 2];
    size_t decoded = 0;
    enum kosdec_adx_status status = KOSDEC_ADX_NEED_INPUT;
    bool filled = false, sealed = false;
    for(unsigned iteration = 0; iteration < 256 && status < KOSDEC_ADX_DONE; ++iteration) {
        while(p.bytes) {
            assert(kosdec_sfd_audio_write(audio, &p, &n) == KOSDEC_ADX_JOINT_OK);
            if(!n) {
                filled = true;
                break;
            }
            assert(n <= p.bytes);
            struct kosdec_sfd_packet other = p;
            other.stream_id = stream_id == 0xc0 ? 0xc1 : 0xc0;
            size_t rejected = 1;
            assert(kosdec_sfd_audio_write(audio, &other, &rejected) == KOSDEC_ADX_JOINT_BAD_ARGUMENT &&
                !rejected);
            p.data += n;
            p.bytes -= n;
            p.offset += (uint16_t)n;
        }
        /* Keep valid input unsealed through DONE to exercise mux suffix writes. */
        if(truncated && !p.bytes && !sealed) {
            assert(kosdec_sfd_audio_finish(audio) == KOSDEC_ADX_JOINT_OK);
            sealed = true;
        }
        int16_t pcm[64];
        struct kosdec_adx_joint_read_result r = kosdec_sfd_audio_read(audio, pcm, 32);
        assert(r.joint_status == KOSDEC_ADX_JOINT_OK && decoded + r.frames <= FRAMES);
        if(!decoded && r.frames && !truncated)
            exercise_output(audio, channels, &probe);
        memcpy(actual + decoded * channels, pcm, r.frames * channels * sizeof(*pcm));
        decoded += r.frames;
        status = r.status;
    }
    assert(filled && decoded == FRAMES);
    assert(status == (truncated ? KOSDEC_ADX_TRUNCATED : KOSDEC_ADX_DONE));
    if(!truncated) {
        assert(kosdec_sfd_audio_write(audio, &p, &n) == KOSDEC_ADX_JOINT_OK && n == p.bytes);
        struct kosdec_sfd_packet suffix = {
            .stream_id = stream_id, .data = record + record_bytes, .bytes = SUFFIX, .payload_bytes = SUFFIX
        };
        assert(kosdec_sfd_audio_write(audio, &suffix, &n) == KOSDEC_ADX_JOINT_OK && n == SUFFIX);
        assert(kosdec_sfd_audio_finish(audio) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_audio_write(audio, &suffix, &n) == KOSDEC_ADX_JOINT_SEALED && !n);
        assert(kosdec_sfd_audio_get_info(audio, &info) == KOSDEC_ADX_DONE);
        assert(info.adx.channels == channels && info.adx.sample_rate == 44100);
        assert(info.record_bytes == record_bytes && info.frames_decoded == FRAMES);
        assert(info.has_first_pts == has_pts && info.first_pts == (has_pts ? pts : 0));
    }

    struct kosdec_adx_decoder codec;
    kosdec_adx_init(&codec);
    int16_t expected[FRAMES * 2];
    size_t in = 0, out = 0;
    for(unsigned iteration = 0; iteration < 32; ++iteration) {
        struct kosdec_adx_result r = kosdec_adx_decode(&codec, record + in, record_bytes - in,
            expected + channels * out, FRAMES - out, true);
        out += r.frames;
        in += r.consumed;
        if(r.status == KOSDEC_ADX_DONE)
            break;
        assert(r.status < KOSDEC_ADX_DONE);
    }
    assert(in == record_bytes && out == FRAMES);
    assert(!memcmp(expected, actual, FRAMES * channels * sizeof(int16_t)));
    if(!truncated) {
        assert(probe.calls == 3 && kosdec_sfd_audio_set_volume(audio, 10));
        assert(kosdec_sfd_audio_get_volume(audio, &setting) && setting == 0);
        probe.error = EIO;
        assert(kosdec_sfd_audio_service_output(audio, apply_output, &probe) == EIO);
        struct kosdec_sfd_audio_output previous = {.channels = 77};
        assert(!kosdec_sfd_audio_get_applied_output(audio, &previous) && previous.channels == 77);
        assert(kosdec_sfd_audio_set_volume(audio, -17));
        assert(kosdec_sfd_audio_get_volume(audio, &setting) && setting == -17);
        assert(kosdec_sfd_audio_get_requested_output(audio, &request) &&
               request.tenths_db == -17 && request.channels == channels);
        assert(kosdec_sfd_audio_service_output(audio, apply_output, &probe) == EIO && probe.calls == 4);
    }
    assert(kosdec_sfd_audio_close(audio) == KOSDEC_ADX_JOINT_OK);
    request.channels = 91;
    assert(!kosdec_sfd_audio_get_requested_output(audio, &request) && request.channels == 91);
    assert(kosdec_sfd_audio_close(audio) == KOSDEC_ADX_JOINT_OK);
}

int main(void) {
    struct kosdec_sfd_audio_output silent = {.channels = 77, .tenths_db = -333, .pan = {-15, 15}};
    assert(kosdec_sfd_audio_get_requested_output(NULL, &silent) &&
           !silent.channels && !silent.tenths_db && !silent.pan[0] && !silent.pan[1]);
    assert(!kosdec_sfd_audio_get_requested_output(NULL, NULL));
    size_t bytes = kosdec_sfd_audio_workspace_size();
    void *workspace = malloc(bytes);
    assert(workspace && (uintptr_t)workspace % kosdec_sfd_audio_workspace_alignment() == 0);
    exercise(workspace, bytes, 1, false, false, 0xc0);
    exercise(workspace, bytes, 2, false, true, 0xc1);
    exercise(workspace, bytes, 2, true, true, 0xc0);
    free(workspace);
    puts("SFD C0 PCM PASS");
    puts("SFD AUDIO CONTROL PASS mono, stereo, clamping, retry and terminal sink");
    return 0;
}
