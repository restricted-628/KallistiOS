/* KallistiOS ##version##
   Direct READ2 playback. Only snd_stream's serialized direct callback can
   lend a ring interval to G1, and it waits for every child to retire.
*/
#include <dc/sound/gdstream.h>
#include <dc/fs_iso9660.h>
#include <dc/spu.h>
#include <dc/memory.h>
#include <stdio.h>
#include <arch/arch.h>
#include <kos/fs.h>
#include <kos/irq.h>
#include <kos/thread.h>
#include <kos/timer.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#include "../hardware/gdrom_direct_internal.h"

#ifdef KOS_GDSTREAM_FINITE
#include "snd_gdstream_finite.h"
#endif

#define SECTOR GDROM_DIRECT_SECTOR_SIZE
#define SETUP_MS 2000
#define BURST_SECTORS 2

struct snd_gdstream {
    snd_gdstream_status_t status;
    kthread_t *worker;
    bool stopping;
    bool live;
    snd_stream_config_t config;
    snd_stream_hnd_t handle;
    int channel[2];
    file_t fd;
    gdrom_direct_sector_type_t type;
    uint32_t first, sectors, next;
    uint32_t half_bytes, half_frames, half_ms;
    uintptr_t base[2];
    uint64_t last_fill;
    cdrom_stream_session_t *session;
#ifdef KOS_GDSTREAM_FINITE
    snd_gdstream_plan_t plan;
    uint64_t cursor, observed_ms, last_motion;
    bool seen;
    int terminal;
#endif
};

static bool stopping(snd_gdstream_t *p) {
    irq_mask_t irq = irq_disable();
    bool stop = p->stopping;
    irq_restore(irq);
    return stop;
}

static int finish_session(snd_gdstream_t *p, bool cancel) {
    cdrom_stream_session_status_t status;
    if(!p->session)
        return 0;
    if(cancel)
        cdrom_stream_session_cancel(p->session);
    if(cdrom_stream_session_wait(p->session, 0, &status) < 0 ||
       cdrom_stream_session_destroy(p->session) < 0)
        return -1;
    p->session = NULL;
    if(!cancel && status.state != CDROM_STREAM_SESSION_COMPLETE) {
        errno = status.error ? status.error : EIO;
        return -1;
    }
    return 0;
}

/* Two new even snapshots exclude an ARM position read already in progress
   at entry. Check both channels independently. Keep pitch fixed and budget
   4% extra motion plus 5 ms for timing granularity and boundary clearance. */
static int playback_window(snd_gdstream_t *p, unsigned half, uint64_t *until) {
    uint64_t begin = timer_ms_gettime64();
    uint32_t frames = p->half_frames;
    snd_channel_status_ex_t snapshot[2];
    uint32_t seq[2];
    for(unsigned i = 0; i < p->config.channels; ++i) {
        if(snd_channel_get_status_ex(p->channel[i], &snapshot[i]) < 0)
            return -1;
        seq[i] = snapshot[i].sequence;
    }
    /* Both channels advance on the same ARM service passes. Sample them
       together so a stereo stream pays for just one observation window. */
    for(;;) {
        bool fresh = true;
        if(timer_ms_gettime64() >= begin + 60) {
            errno = ETIMEDOUT;
            return -1;
        }
        thd_sleep(1);
        for(unsigned i = 0; i < p->config.channels; ++i) {
            if(snd_channel_get_status_ex(p->channel[i], &snapshot[i]) < 0)
                return -1;
            if((uint32_t)(snapshot[i].sequence - seq[i]) < 4)
                fresh = false;
        }
        if(fresh)
            break;
    }
    for(unsigned i = 0; i < p->config.channels; ++i) {
        const snd_channel_status_ex_t s = snapshot[i];
        if(!s.playing || !s.configured || !s.config.loop_enabled ||
           s.config.sample_address != p->base[i] - SPU_RAM_UNCACHED_BASE ||
           s.config.sample_rate != p->config.sample_rate ||
           s.config.loop_start || s.config.loop_end != p->half_frames * 2 ||
           s.position >= p->half_frames * 2 ||
           s.position / p->half_frames == half) {
            errno = EPIPE;
            return -1;
        }
        uint32_t remaining = p->half_frames - s.position % p->half_frames;
        if(remaining < frames)
            frames = remaining;
    }
    uint32_t ms = frames * 960u / p->config.sample_rate;
    if(ms <= 5) {
        errno = ETIMEDOUT;
        return -1;
    }
    *until = begin + ms - 5;
    return 0;
}

static int read_bank(snd_gdstream_t *p, uintptr_t addresses[2], uint64_t until) {
    size_t count = p->half_bytes / SECTOR * p->config.channels;
    cdrom_stream_session_status_t state;
#ifdef KOS_GDSTREAM_FINITE
    if(p->plan.count) {
        if(p->status.banks >= p->plan.count) {
            errno = EPIPE;
            return -1;
        }
        p->next = p->plan.offsets[p->status.banks];
    }
#endif
    if(p->fd != FILEHND_INVALID) {
        off_t offset = (off_t)((p->first + p->next) * SECTOR);
        if(fs_seek(p->fd, offset, SEEK_SET) != offset)
            return -1;
        p->session = fs_iso9660_stream_start(p->fd, count, SETUP_MS, SETUP_MS);
    }
    else {
        p->session = gdrom_direct_stream_session_start(
            p->first + p->next, count, p->type, SETUP_MS, SETUP_MS);
    }
    if(!p->session)
        return -1;
    uint64_t now = timer_ms_gettime64();
    if(now >= until) {
        errno = ETIMEDOUT;
        return -1;
    }
    uint32_t wait_ms = until - now < SETUP_MS ? (uint32_t)(until - now) : SETUP_MS;
    if(cdrom_stream_session_wait_ready(p->session, wait_ms, &state) < 0)
        return -1;
    if(state.state != CDROM_STREAM_SESSION_READY ||
       state.backend != CDROM_REQUEST_BACKEND_DIRECT ||
       state.data_bytes != count * SECTOR) {
        errno = state.error ? state.error : EIO;
        return -1;
    }

    for(unsigned i = 0; i < p->config.channels; ++i) {
        for(size_t offset = 0; offset < p->half_bytes;) {
            size_t bytes = p->half_bytes - offset;
            if(bytes > BURST_SECTORS * SECTOR)
                bytes = BURST_SECTORS * SECTOR;
            if(stopping(p)) {
                errno = ECANCELED;
                return -1;
            }
            cdrom_request_t *child = cdrom_stream_session_transfer_aica_internal(
                p->session, (void *)(addresses[i] + offset), bytes,
                p->live ? 25 : 500, until, NULL, NULL, NULL, NULL);
            if(!child)
                return -1;
            cdrom_request_status_t result;
            /* A wake error is not proof of retirement. Keep the callback's
               exclusive interval pinned until the child actually drains. */
            while(cdrom_request_wait(child, 0, &result) < 0)
                cdrom_request_cancel(child);
            if(cdrom_request_destroy(child) < 0)
                return -1;
            if(result.state != CDROM_REQUEST_COMPLETE ||
               result.io_completed_bytes != bytes) {
                errno = result.error ? result.error : EIO;
                return -1;
            }
            offset += bytes;
        }
    }
    if(finish_session(p, false) < 0)
        return -1;

    p->next += count;
    irq_mask_t irq = irq_disable();
    ++p->status.banks;
#ifdef KOS_GDSTREAM_FINITE
    bool cyclic = !p->plan.count;
#else
    bool cyclic = true;
#endif
    if(cyclic && p->next == p->sectors) {
        p->next = 0;
        ++p->status.wraps;
    }
    irq_restore(irq);
    return 0;
}

static size_t fill(snd_stream_hnd_t handle, uintptr_t left, uintptr_t right,
                   size_t requested) {
    snd_gdstream_t *p = snd_stream_get_userdata(handle);
    uintptr_t addresses[] = {left, right};
    unsigned half = left == p->base[0] ? 0 : 1;
    /* During priming no channels are running. UINT64_MAX still selects
       guarded wave DMA and its normal timeout, never the RAM stream path. */
    uint64_t until = UINT64_MAX;
    if(!p->base[0]) {
        p->base[0] = left;
        p->base[1] = right;
        half = 0;
    }
    if(requested != p->half_bytes * p->config.channels ||
       left != p->base[0] + half * p->half_bytes ||
       (p->config.channels == 2 && right != p->base[1] + half * p->half_bytes)) {
        errno = EPROTO;
        return SIZE_MAX;
    }
    if(p->live && playback_window(p, half, &until) < 0)
        return SIZE_MAX;
    p->last_fill = timer_ms_gettime64();
    if(read_bank(p, addresses, until) < 0)
        return SIZE_MAX;
    return requested;
}

static int play(snd_gdstream_t *p) {
    snd_stream_status_t status;
    p->next = 0;
    if(snd_stream_start_ex(p->handle, &p->config) < 0)
        return -1;
    p->live = true;
    p->last_fill = timer_ms_gettime64();
    irq_mask_t irq = irq_disable();
    p->status.playing = true;
    irq_restore(irq);

    while(!stopping(p)) {
        /* A modulo position after a missed bank is ambiguous. Stop and
           prime from the beginning rather than continuing stale ADPCM. */
        if(timer_ms_gettime64() - p->last_fill > p->half_ms * 3 / 2) {
            errno = EPIPE;
            return -1;
        }
        if(snd_stream_poll_ex(p->handle) < 0 ||
           snd_stream_get_status(p->handle, &status) < 0)
            return -1;
        irq = irq_disable();
        p->status.position = status.play_position;
        irq_restore(irq);
        thd_sleep(4);
    }
    return 0;
}

static void *playback_worker(void *data) {
    snd_gdstream_t *p = data;
    unsigned failures = 0;
    int error = 0;

    while(!stopping(p)) {
        uint32_t before = p->status.banks;
        error = play(p) < 0 ? errno : 0;
        irq_mask_t irq = irq_disable();
        p->status.playing = false;
        irq_restore(irq);
        p->live = false;
        int stop_error = snd_stream_stop_ex(p->handle, SETUP_MS) < 0 ? errno : 0;
        if(finish_session(p, true) < 0 || stop_error) {
            error = stop_error ? stop_error : errno;
            break;
        }
        if(stopping(p) || !error)
            break;
        if(error != ETIMEDOUT && error != EPIPE && error != EBUSY &&
           error != EAGAIN)
            break;
        if(p->status.banks - before > 2)
            failures = 0;
        if(++failures > 3)
            break;
        irq = irq_disable();
        ++p->status.recoveries;
        irq_restore(irq);
        thd_sleep(10);
    }
    irq_mask_t irq = irq_disable();
    p->status.error = error;
    irq_restore(irq);
    return NULL;
}

static snd_gdstream_t *create_source(const char *path, file_t source, uint32_t first,
        uint32_t sectors, gdrom_direct_sector_type_t type,
        const snd_gdstream_config_t *config) {
    snd_stream_status_t status;
    if(!config || !sectors || config->channels < 1 || config->channels > 2 ||
       config->sample_rate < 8000 || config->sample_rate > 48000 ||
       !config->sectors_per_channel || config->sectors_per_channel > 31 ||
       sectors % (config->sectors_per_channel * config->channels)) {
        errno = EINVAL;
        return NULL;
    }
    uint32_t bytes = config->sectors_per_channel * SECTOR;
    uint32_t frames;
    switch(config->format) {
        case SND_STREAM_FORMAT_PCM16: frames = bytes / 2; break;
        case SND_STREAM_FORMAT_PCM8: frames = bytes; break;
        case SND_STREAM_FORMAT_ADPCM: frames = bytes * 2; break;
        default: errno = EINVAL; return NULL;
    }
    if(frames * 2 > UINT16_MAX || frames * 5 < config->sample_rate) {
        errno = EINVAL;
        return NULL;
    }
    if(irq_inside_int()) {
        errno = EPERM;
        return NULL;
    }
    if(hardware_sys_mode(NULL) != HW_TYPE_RETAIL) {
        errno = ENOTSUP;
        return NULL;
    }
    snd_gdstream_t *p = calloc(1, sizeof(*p));
    if(!p)
        return NULL;
    p->fd = FILEHND_INVALID;
    p->handle = SND_STREAM_INVALID;
    if(path || source != FILEHND_INVALID) {
        p->fd = path ? fs_open(path, O_RDONLY) : fs_dup(source);
        if(p->fd == FILEHND_INVALID)
            goto fail;
        if(fs_iso9660_get_backend() != FS_ISO9660_BACKEND_DIRECT) {
            errno = ENOTSUP;
            goto fail;
        }
        ssize_t length = fs_total(p->fd);
        if(length < 0)
            goto fail;
        if((first + sectors) * SECTOR > (size_t)length) {
            errno = EINVAL;
            goto fail;
        }
    }
    p->first = first;
    p->type = type;
    p->sectors = sectors;
    p->half_bytes = bytes;
    p->half_frames = frames;
    p->half_ms = frames * 1000 / config->sample_rate;
    snd_stream_config_init(&p->config);
    p->config.format = config->format;
    p->config.sample_rate = config->sample_rate;
    p->config.channels = config->channels;
    if(config->channels == 2) {
        p->config.channel[0].pan = 0;
        p->config.channel[1].pan = 255;
    }
    p->handle = snd_stream_alloc(NULL, bytes * 2);
    if(p->handle == SND_STREAM_INVALID)
        goto fail;
    if(snd_stream_get_status(p->handle, &status) < 0)
        goto fail;
    if(config->channels == 2 && status.channel[1] < 0) {
        errno = ENOSPC;
        goto fail;
    }
    p->channel[0] = status.channel[0];
    p->channel[1] = status.channel[1];
    snd_stream_set_userdata(p->handle, p);
    snd_stream_set_callback_direct(p->handle, fill);
#ifdef KOS_GDSTREAM_FINITE
    /* Only the finite API takes a shared descriptor and polls externally. */
    if(source != FILEHND_INVALID)
        return p;
#endif
    kthread_attr_t attr = { .label = "[GD audio]", .stack_size = 32768 };
    p->worker = thd_create_ex(&attr, playback_worker, p);
    if(p->worker)
        return p;

fail:
    {
        int error = errno;
        if(p->handle != SND_STREAM_INVALID)
            snd_stream_destroy(p->handle);
        if(p->fd != FILEHND_INVALID)
            fs_close(p->fd);
        free(p);
        errno = error;
        return NULL;
    }
}

#ifdef KOS_GDSTREAM_FINITE
#include "snd_gdstream_finite.inc"
#endif

snd_gdstream_t *snd_gdstream_open(const char *path, size_t offset, size_t bytes,
                                  const snd_gdstream_config_t *config) {
    if(!path || offset % SECTOR || bytes % SECTOR ||
       offset > INT_MAX || bytes > INT_MAX - offset) {
        errno = EINVAL;
        return NULL;
    }
    return create_source(path, FILEHND_INVALID, offset / SECTOR, bytes / SECTOR,
                       GDROM_DIRECT_SECTOR_MODE1, config);
}

snd_gdstream_t *snd_gdstream_open_fad(uint32_t fad, size_t sectors,
        gdrom_direct_sector_type_t type, const snd_gdstream_config_t *config) {
    if(fad < 150 || fad > 0xffffff || sectors > 0xffffff - fad ||
       (type != GDROM_DIRECT_SECTOR_MODE1 &&
        type != GDROM_DIRECT_SECTOR_MODE2_FORM1)) {
        errno = EINVAL;
        return NULL;
    }
    return create_source(NULL, FILEHND_INVALID, fad, sectors, type, config);
}

int snd_gdstream_get_status(const snd_gdstream_t *p,
                            snd_gdstream_status_t *status) {
    if(!p || !status) {
        errno = EINVAL;
        return -1;
    }
    irq_mask_t irq = irq_disable();
    *status = p->status;
    irq_restore(irq);
    return 0;
}

int snd_gdstream_close(snd_gdstream_t *p) {
    if(!p || irq_inside_int()) {
        errno = EINVAL;
        return -1;
    }
    if(p->worker) {
        irq_mask_t irq = irq_disable();
        p->stopping = true;
        irq_restore(irq);
        if(thd_join(p->worker, NULL) < 0)
            return -1;
        p->worker = NULL;
    }
    if(finish_session(p, true) < 0 ||
       snd_stream_destroy_ex(p->handle, SETUP_MS) < 0)
        return -1;
    if(p->fd != FILEHND_INVALID)
        fs_close(p->fd);
    free(p);
    return 0;
}
