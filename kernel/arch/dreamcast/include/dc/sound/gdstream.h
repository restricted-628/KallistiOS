/* KallistiOS ##version##
   Direct GD-ROM to AICA looping streams for retail Dreamcast.
*/
#ifndef __DC_SOUND_GDSTREAM_H
#define __DC_SOUND_GDSTREAM_H

#include <kos/cdefs.h>
#include <dc/sound/stream.h>
#include <dc/gdrom_direct.h>

__BEGIN_DECLS

typedef struct snd_gdstream snd_gdstream_t;

/** Raw, bank-planar audio. One bank contains sectors_per_channel whole
    2048-byte sectors for the left (or mono) channel, then as many for the
    right channel. Use PCM16 LE, signed PCM8 or AICA long-stream ADPCM.
    Prepare the seam in the source, including ADPCM predictor continuity. */
typedef struct snd_gdstream_config {
    snd_stream_sample_format_t format;
    uint32_t sample_rate;         /**< 8000..48000 Hz. */
    unsigned channels;            /**< 1 or 2. */
    unsigned sectors_per_channel; /**< Half ring, at least 200 ms of audio. */
} snd_gdstream_config_t;

typedef struct snd_gdstream_status {
    bool playing;             /**< Both halves primed and start submitted. */
    int error;                /**< Terminal worker error, zero otherwise. */
    unsigned recoveries;      /**< Re-primes after missed deadlines or stalls. */
    uint32_t banks;           /**< Fully transferred banks, including priming. */
    uint32_t wraps;           /**< Completed source passes, ahead of playback. */
    uint32_t position;        /**< Last observed channel-zero frame in the ring. */
} snd_gdstream_status_t;

/** Start a joinable playback worker. Initialize snd_stream first, with room
    for two banks per channel. A useful 44100 Hz geometry is 16 sectors per
    PCM16 channel, 8 for PCM8 or 4 for ADPCM. Use an exact, sector-aligned
    ISO9660 file range, including the offset and byte length of an AFS member.
    The range must consist of whole banks. It loops until close.

    Returns NULL on admission failure. Check status for asynchronous errors.
    Playback is experimental. The existing GD-to-AICA IRQ exclusion applies
    to each burst. A missed window can cause a gap and restart from the
    beginning. Keep media stable. Never reset sound, stop all streams or
    shut down the drive before closing. All calls require thread context. */
snd_gdstream_t *snd_gdstream_open(const char *path, size_t offset, size_t bytes,
                                  const snd_gdstream_config_t *config);

/** As above, for an absolute FAD and a cooked Mode 1 or Mode 2 Form 1 track. */
snd_gdstream_t *snd_gdstream_open_fad(uint32_t fad, size_t sectors,
                                      gdrom_direct_sector_type_t type,
                                      const snd_gdstream_config_t *config);

/** Copy a snapshot. Serialize application calls with close. */
int snd_gdstream_get_status(const snd_gdstream_t *player,
                            snd_gdstream_status_t *status);

/** Request stop, join the worker and retire channels and storage. May block
    through drive recovery. On failure retain the handle and retry close. */
int snd_gdstream_close(snd_gdstream_t *player);

__END_DECLS
#endif
