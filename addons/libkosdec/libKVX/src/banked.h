/* Banked KVX. File order: directory V0 A0 A1 V1 A2 ... Vn Aguard.
   The video ring uses virtual positions including sector padding but no
   audio. Reader positions exclude both; never lend a partial sector. */
#include <stdio.h>

static ptrdiff_t pull_banked(void *user, uint32_t pos, void *dst, size_t n) {
    kvx_player *p = user;
    kvx_disc *d = p->disc;
    if(pos > p->limit || n > p->limit - pos)
        return -1;
    pos += p->skipped;
    if(pos > d->end || d->end - pos > d->capacity)
        return -1;
    size_t at = pos % d->capacity;
    if(n > d->end - pos) n = d->end - pos;
    if(n > d->capacity - at) n = d->capacity - at;
    memcpy(dst, d->cache + at, n);
    return n;
}

static int finish_record(kvx_player *p) {
    kvx_reader *r = &p->input;
    if(r->index != r->frames && r->index != first_picture(p->decoding + 1))
        return r->position == p->limit ? -1 : 0;
    if(r->position != p->limit || p->decoding >= p->groups)
        return -1;
    uint32_t n = p->lengths[p->decoding++];
    p->skipped += sectors_for(n) * SECTOR_BYTES - n;
    if(p->decoding < p->groups)
        p->limit += p->lengths[p->decoding];
    return 0;
}

static int bank_open(kvx_player *p) {
    kvx_disc *d = p->disc;
    uint8_t *h = d->cache;
    if(d->bytes % SECTOR_BYTES || fs_seek(d->fd, 0, SEEK_SET) != 0 ||
       fs_read(d->fd, h, SECTOR_BYTES) != SECTOR_BYTES ||
       memcmp(h, "KVX3", 4) || get32(h+4) != (WIDTH | HEIGHT<<16) ||
       get32(h+8) != FPS || get32(h+12) != AUDIO_RATE ||
       get32(h+20) != d->bytes || memcmp(h+24, "YA4S", 4))
        return -1;
    unsigned ticks = get32(h+16);
    if(!ticks || ticks > MAX_GROUPS * BANK / TICK)
        return -1;
    unsigned count = (ticks * TICK + BANK - 1) / BANK;
    unsigned sector = directory_sectors(count);
    unsigned more = (sector - 1) * SECTOR_BYTES;
    if(more + SECTOR_BYTES > d->capacity ||
       (more && fs_read(d->fd, h + SECTOR_BYTES, more) != (ssize_t)more) ||
       directory_crc(h, count) != get32(h+28))
        return -1;

    p->offsets = malloc((2 * count + 1) * sizeof(uint32_t));
    if(!p->offsets) return -1;
    p->lengths = p->offsets + count + 1;
    uint32_t total = 0;
    for(unsigned g = 0; g < count; ++g) {
        unsigned stop = first_picture(g + 1);
        unsigned pictures = (stop < ticks ? stop : ticks) - first_picture(g);
        unsigned n = get32(h + HEADER + 4*g);
        /* A last bank can contain only the tail of a straddling picture. */
        if(n < pictures * RECORD || n > pictures * (RECORD + LIMIT) ||
           sectors_for(n) * SECTOR_BYTES > d->capacity)
            return -1;
        p->lengths[g] = n;
        total += n;
        sector += sectors_for(n);
        if(!g) {
            p->offsets[0] = sector;
            sector += BANK_SECTORS;
        }
        p->offsets[g+1] = sector;
        sector += BANK_SECTORS;
    }
    if(sector != d->bytes / SECTOR_BYTES) return -1;
    p->input = (kvx_reader){ .pull = pull_banked, .context = p,
                              .frames = ticks, .bytes = total };
    p->groups = count;
    p->limit = p->lengths[0];
    p->fetching_end = sectors_for(p->limit) * SECTOR_BYTES;
    snd_gdstream_config_t cfg = {
        .format = SND_STREAM_FORMAT_ADPCM, .channels = 2,
        .sample_rate = AUDIO_RATE, .sectors_per_channel = HALF / SECTOR_BYTES
    };
    snd_gdstream_plan_t plan = {
        .offsets = p->offsets, .count = count + 1, .frames = ticks * TICK
    };
    p->audio = snd_gdstream_open_finite(d->fd, &cfg, &plan);
    return p->audio ? 0 : -1;
}

static int start(kvx_player *p) {
    if(snd_gdstream_poll_finite(p->audio, 2, &p->clock) || p->clock.banks != 2)
        return -1;
    p->started = 1;
    p->polled = timer_us_gettime64();
    return 0;
}

static int service(void *user) {
    kvx_player *p = user;
    kvx_disc *d = p->disc;
    if(d->request && kvx_disc_retire(d) < 0) return -1;
    if(p->fetching < p->groups && d->end == p->fetching_end) {
        if(++p->fetching < p->groups)
            p->fetching_end += sectors_for(p->lengths[p->fetching]) * SECTOR_BYTES;
    }
    uint64_t now = timer_us_gettime64();
    if(p->started && now - p->polled >= 4000) {
        p->polled = now;
        int rc = snd_gdstream_poll_finite(p->audio, p->fetching + 1, &p->clock);
        if(rc < 0 || (rc && (p->input.index != p->input.frames || p->ready)))
            return -1;
        p->played = p->clock.frames;
    }

    /* The preceding audio must retire first. The two readers share one
       ISO position. No session, seek or request can overtake another. */
    if(d->request || p->fetching == p->groups ||
       (p->fetching && p->clock.banks <= p->fetching))
        return 0;
    uint32_t pos = p->input.position + p->skipped;
    if(d->end < pos || d->end - pos > d->capacity || d->end > p->fetching_end)
        return -1;
    size_t at = d->end % d->capacity;
    size_t n = d->capacity - (d->end - pos);
    if(n > 32768) n = 32768;
    if(n > d->capacity - at) n = d->capacity - at;
    if(n > p->fetching_end - d->end) n = p->fetching_end - d->end;
    n -= n % SECTOR_BYTES;
    if(!n) return 0;
    d->request = fs_iso9660_read_direct_async(d->fd, d->cache + at,
                                              n / SECTOR_BYTES, 4000, NULL, NULL);
    if(!d->request)
        return errno == EAGAIN || errno == EBUSY ? 0 : -1;
    d->pending = n;
    return 0;
}
