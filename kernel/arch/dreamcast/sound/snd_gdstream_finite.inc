/* Included by snd_gdstream.c. Keep all live bank writes inside fill(). */
snd_gdstream_t *snd_gdstream_open_finite(file_t source,
        const snd_gdstream_config_t *cfg, const snd_gdstream_plan_t *plan) {
    if(source == FILEHND_INVALID || !cfg || !plan || !plan->offsets || plan->count < 2 ||
       !plan->frames || !cfg->channels || cfg->channels > 2 ||
       !cfg->sectors_per_channel || cfg->sectors_per_channel > 31)
        goto invalid;
    uint32_t width = cfg->sectors_per_channel * cfg->channels;
    uint32_t frames = cfg->sectors_per_channel * SECTOR;
    switch(cfg->format) {
        case SND_STREAM_FORMAT_ADPCM: frames *= 2; break;
        case SND_STREAM_FORMAT_PCM8: break;
        case SND_STREAM_FORMAT_PCM16: frames /= 2; break;
        default: goto invalid;
    }
    if((plan->frames - 1) / frames != plan->count - 2)
        goto invalid;
    uint32_t end = 0;
    if(plan->count > INT_MAX / SECTOR / width)
        goto invalid;
    for(uint32_t i = 0; i < plan->count; ++i) {
        uint32_t sector = plan->offsets[i];
        if(sector < end || sector > INT_MAX / SECTOR - width)
            goto invalid;
        end = sector + width;
    }
    snd_gdstream_t *p = create_source(NULL, source, end - width, width,
                                      GDROM_DIRECT_SECTOR_MODE1, cfg);
    if(!p)
        return NULL;
    p->first = 0;
    p->plan = *plan;
    return p;
invalid:
    errno = EINVAL;
    return NULL;
}

static int finite_finish(snd_gdstream_t *p, int error) {
    if(snd_stream_stop_ex(p->handle, SETUP_MS) < 0 && !error)
        error = errno ? errno : EIO;
    p->live = p->status.playing = false;
    p->status.error = error;
    p->terminal = error ? -1 : 1;
    if(error)
        errno = error;
    return p->terminal;
}

int snd_gdstream_poll_finite(snd_gdstream_t *p, uint32_t available,
                             snd_gdstream_clock_t *clock) {
    if(!p || !clock || !p->plan.count || irq_inside_int()) {
        errno = EINVAL;
        return -1;
    }
    *clock = (snd_gdstream_clock_t){p->cursor, p->status.banks};
    if(p->terminal) {
        if(p->terminal < 0)
            errno = p->status.error;
        return p->terminal;
    }
    if(available < 2 || available > p->plan.count || available < p->status.banks)
        return finite_finish(p, EINVAL);
    if(!p->live) {
        if(snd_stream_start_ex(p->handle, &p->config) < 0)
            return finite_finish(p, errno ? errno : EIO);
        p->live = p->status.playing = true;
        p->observed_ms = p->last_motion = p->last_fill = timer_ms_gettime64();
        clock->banks = p->status.banks;
        return 0;
    }
    uint64_t now = timer_ms_gettime64();
    /* Never unwrap a modulo cursor after a missed service window. Once
       the guard is committed, only observe: never fetch another bank. */
    bool filling = p->status.banks < p->plan.count;
    if(now - p->observed_ms >= p->half_ms ||
       (filling && now - p->last_fill > p->half_ms * 3 / 2))
        return finite_finish(p, EPIPE);
    if(p->seen && p->status.banks < available && snd_stream_poll_ex(p->handle) < 0)
        return finite_finish(p, errno ? errno : EIO);
    snd_stream_status_t st;
    if(snd_stream_get_status(p->handle, &st) < 0)
        return finite_finish(p, errno ? errno : EIO);
    now = timer_ms_gettime64();
    if(now - p->observed_ms >= p->half_ms || st.underruns ||
       st.state != SND_STREAM_STATE_PLAYING)
        return finite_finish(p, EPIPE);
    if(!st.channel_playing[0] ||
       (p->config.channels == 2 && !st.channel_playing[1])) {
        if(p->seen || now - p->last_motion >= p->half_ms)
            return finite_finish(p, EPIPE);
        return 0;
    }
    uint32_t ring = 2 * p->half_frames;
    uint32_t delta = (st.play_position + ring - p->status.position) % ring;
    if(st.play_position >= ring || delta > p->half_frames ||
       (!delta && now - p->last_motion >= p->half_ms))
        return finite_finish(p, EPIPE);
    p->seen = true;
    p->observed_ms = now;
    if(delta)
        p->last_motion = now;
    p->status.position = st.play_position;
    p->cursor += delta;
    if(p->cursor >= (uint64_t)p->status.banks * p->half_frames)
        return finite_finish(p, EPIPE);
    if(p->cursor > p->plan.frames)
        p->cursor = p->plan.frames;
    clock->frames = p->cursor;
    clock->banks = p->status.banks;
    if(p->cursor == p->plan.frames)
        return finite_finish(p, 0);
    return 0;
}
