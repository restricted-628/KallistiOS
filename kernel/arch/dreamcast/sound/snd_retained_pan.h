#ifndef KOS_AUDIO_RETAINED_PAN_INTERFACE_H
#define KOS_AUDIO_RETAINED_PAN_INTERFACE_H

#include "snd_retained_pcm.h"

#ifdef __cplusplus
extern "C" {
#endif

enum snd_retained_pan_state {
    SND_RETAINED_PAN_PENDING,
    SND_RETAINED_PAN_APPLIED,
    SND_RETAINED_PAN_FAILED
};

#define SND_RETAINED_PAN_LEFT  1u
#define SND_RETAINED_PAN_RIGHT 2u

typedef struct snd_retained_pan_status {
    uint64_t epoch, request;
    uint32_t session;
    enum snd_retained_pan_state state;
    unsigned admitted, applied, rejected, unknown;
    unsigned acknowledged;
    uint8_t requested_pan[2], acknowledged_pan[2];
    int error;
} snd_retained_pan_status_t;

/* Stage exact DIPAN register values (0..31) before the first START.
   Validate both values. Mono uses left_pan. No device access. The existing
   start and start_with_tl entry points use the staged values for delayed
   key-on. A failed stage leaves an unstarted lease closable. */
int snd_retained_pcm_stage_pan(snd_retained_pcm_t *pcm, unsigned left_pan,
    unsigned right_pan);

/* Admit a live change for a running fixed-rate mono or stereo lease.
   Values are exact DIPAN register encodings (0..31). Mono uses left_pan.
   Serialized owner only, with at most one pending PAN or TL request.
   Admission posts no writes. EAGAIN means service the existing stream
   before retry, with request and prior status unchanged. On success poll
   through snd_retained_pcm_poll(). Clock queries during rotation expose
   the last qualified prefix as invalid. Stereo completion requires both
   observed per-slot updates and a continuous qualified cursor. The slot
   writes can take effect at different samples. Terminal errors require
   ordinary checked stop, which can be retried without losing ownership. */
int snd_retained_pcm_pan_begin(snd_retained_pcm_t *pcm, unsigned left_pan,
    unsigned right_pan, uint64_t *request);

/* Inspect the latest admitted request without I/O. Zero is EINVAL, a
   different request ENOENT. Masks classify per-slot outcomes. Values are
   historical if the slot outcome is unknown. Mono right fields are zero.
   Negative results leave *out unchanged. */
int snd_retained_pcm_pan_status(const snd_retained_pcm_t *pcm, uint64_t request,
    snd_retained_pan_status_t *out);

#ifdef __cplusplus
}
#endif
#endif
