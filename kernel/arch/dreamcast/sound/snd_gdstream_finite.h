/* Private opt-in finite direct audio. Compile snd_gdstream.c with
   KOS_GDSTREAM_FINITE. No public ABI or firmware change. */
#ifndef KOS_GDSTREAM_FINITE_H
#define KOS_GDSTREAM_FINITE_H
#include <dc/sound/gdstream.h>
#include <kos/fs.h>

/* One ordinary thread owns all operations. Each offset is an absolute
   2048-byte sector within the shared file. Supply ceil(frames / half_frames) data
   banks and one additional guard bank, all disjoint and increasing.
   Pad the final tail AND guard for the codec, carrying the ADPCM predictors.
   Keep offsets immutable until successful snd_gdstream_close(). */
typedef struct {
    const uint32_t *offsets;
    uint32_t count;
    uint64_t frames;
} snd_gdstream_plan_t;

typedef struct {
    uint64_t frames; /* monotonic estimated source frames, excludes padding */
    uint32_t banks;  /* committed bank reads, including guard */
} snd_gdstream_clock_t;

/* No worker. First poll primes both halves and starts sound. Service
   frequently; poll may block during a guarded read. 0 running, 1 stopped
   at logical EOF, -1 terminal error. Close on every outcome, including
   cancellation. The duplicated descriptor shares its file position with
   video. 'available' counts banks whose preceding video has fully retired
   (at least two on the first poll); no read beyond this fence.
   Retry failed close before recycling source or sound. */
snd_gdstream_t *snd_gdstream_open_finite(file_t source,
    const snd_gdstream_config_t *config, const snd_gdstream_plan_t *plan);
int snd_gdstream_poll_finite(snd_gdstream_t *p, uint32_t available,
                             snd_gdstream_clock_t *clock);
#endif
