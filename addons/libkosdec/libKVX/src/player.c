/* Single-owner KOS Video player. Banked audio polls may block. */
#include <kos.h>
#include <kosdec/kvx.h>
#include <malloc.h>
#include <errno.h>
#include <stdlib.h>
#include "disc.h"
#ifndef KVX_BANKED
#include "audio.h"
#endif
#include "reader.h"
#include "decode.h"
#include "screen.h"

#ifdef KVX_BANKED
#include "bank.h"
#include "snd_gdstream_finite.h"
#endif

struct kvx_player {
    kvx_reader input;
#ifdef KVX_BANKED
    snd_gdstream_t *audio;
    snd_gdstream_clock_t clock;
    uint32_t *offsets, *lengths;
    uint32_t groups, fetching, fetching_end, decoding, limit, skipped;
#else
    kvx_sound sound;
    snd_stream_hnd_t stream;
#endif
    kvx_disc *disc;
    kvx_screen screen;
    pvr_txr_surface_t texture;
    pvr_txr_request_t *dma;
    pvr_render_ticket_t ticket;
    uint64_t played, polled, prefetched;
    int started, ready, uploaded, pending, uncertain, result;
    kvx_texture image;
    uint8_t scratch[BASE_BYTES];
};

#ifdef KVX_BANKED
#include "banked.h"
#else
static void *supply(snd_stream_hnd_t h, int bytes, int *got) {
    kvx_player *p = snd_stream_get_userdata(h);
    void *data = consume(&p->sound,bytes);
    *got = data ? bytes : -1;
    return data;
}

/* Keep the disc moving even while waiting on a presentation fence. */
static int service(void *user) {
    kvx_player *p = user;
    uint64_t now = timer_us_gettime64();
    if(now - p->prefetched >= 4000) {
        p->prefetched = now;
        if(kvx_prefetch(p->disc,p->input.position))
            return -1;
    }
    if(p->started && now - p->polled >= 8000) {
        p->polled = now;
        snd_stream_status_t st;
        if(snd_stream_poll_ex(p->stream) || snd_stream_get_status(p->stream,&st) ||
           p->sound.fault || st.underruns || st.played_bytes < p->played)
            return -1;
        /* One byte per stereo pair, not four as in PCM16. */
        p->played = st.played_bytes;
    }
    return 0;
}

static int start(kvx_player *p) {
    snd_stream_config_t cfg;
    if(snd_stream_config_init(&cfg))
        return -1;
    cfg.channels = 2;
    cfg.sample_rate = AUDIO_RATE;
    cfg.format = SND_STREAM_FORMAT_ADPCM;
    if(snd_stream_start_ex(p->stream,&cfg))
        return -1;
    p->started = 1;
    return 0;
}

#endif

static int upload(kvx_player *p) {
    if(p->input.op.kind == HOLD) return 1;
    const size_t bytes = sizeof(p->image);
    if(!p->dma) {
        if(pvr_txr_surface_upload_part_async(&p->texture,0,&p->image,bytes,&p->dma))
            return errno == EBUSY ? 0 : -1;
        return 0;
    }
    pvr_txr_request_status_t st;
    if(pvr_txr_request_get_status(p->dma,&st)) return -1;
    if(st.state == PVR_TXR_REQUEST_DMA) return 0;
    if(st.state != PVR_TXR_REQUEST_COMPLETE || st.completed_bytes != bytes ||
       pvr_txr_request_destroy(p->dma))
        return -1;
    p->dma = NULL;
    return 1;
}

static int step(kvx_player *p) {
    kvx_reader *r = &p->input;
    if(service(p)) return -1;
#ifdef KVX_BANKED
    if(!p->fetching) return 0;
#else
    if(!r->frames) {
        int rc = read_lead(r);
        if(rc != 1) return rc;
        p->sound.remaining = r->frames*TICK;
        if(enqueue(&p->sound,r->audio,r->sound_bytes)) return -1;
    }
#endif
    /* Decode ahead while the previous surface is still sampled. Only
       upload after DISPLAYED. Never overwrite a borrowed DMA source. */
    if(!p->ready && r->index < r->frames) {
        int rc = read_tick(r);
        if(rc != 1) return rc;
        if(
#ifdef KVX_BANKED
           finish_record(p) ||
#else
           enqueue(&p->sound,r->audio,r->sound_bytes) ||
#endif
           reconstruct(&p->image,p->scratch,&r->op,r->picture))
            return -1;
        p->ready = 1;
    }
    if(p->pending) {
        pvr_render_stage_t stage;
        if(pvr_render_ticket_get_stage(&p->ticket,&stage)) return -1;
        if(stage < PVR_RENDER_STAGE_DISPLAYED) return 0;
        p->pending = 0;
    }
    if(!p->ready)
        return p->played >= (uint64_t)r->frames*TICK;
    if(!p->uploaded) {
        int rc = upload(p);
        if(rc != 1) return rc;
        p->uploaded = 1;
    }
    if(p->played < (uint64_t)(r->index-1)*TICK)
        return 0;
#ifdef KVX_BANKED
    if(!p->started && start(p)) return -1;
#endif
    if(r->op.kind != HOLD) {
        if(pvr_check_ready()) return 0;
        if(pvr_wait_ready()) return -1;
        p->uncertain = 1;
        if(draw(&p->screen,&p->ticket)) return -1;
        p->uncertain = 0;
        p->pending = 1;
    }
#ifndef KVX_BANKED
    if(!p->started && start(p)) return -1;
#endif
    p->ready = p->uploaded = 0;
    return 0;
}

int kvx_poll(kvx_player *p) {
    if(!p) return -1;
    if(!p->result) p->result = step(p);
    return p->result;
}

int kvx_close(kvx_player **slot) {
    if(!slot || !*slot) return 0;
    kvx_player *p = *slot;
    p->result = -1;
#ifdef KVX_BANKED
    if(p->audio && snd_gdstream_close(p->audio)) return -1;
    p->audio = NULL;
#else
    if(p->stream != SND_STREAM_INVALID) {
        if(snd_stream_destroy_ex(p->stream,SND_STREAM_TRANSFER_TIMEOUT_DEFAULT))
            return -1;
        p->stream = SND_STREAM_INVALID;
    }
#endif
    if(p->uncertain || (p->pending &&
       pvr_render_ticket_wait(&p->ticket,PVR_RENDER_STAGE_COMPLETE,2000)))
        return -1;
    if(p->dma) {
        pvr_txr_request_status_t st;
        pvr_txr_request_wait(p->dma,2000,&st);
        if(pvr_txr_request_destroy(p->dma)) return -1;
        p->dma = NULL;
    }
    pvr_txr_surface_release(&p->texture);
#ifdef KVX_BANKED
    free(p->offsets);
#endif
    p->disc->bound = 0;
    free(p);
    *slot = NULL;
    return 0;
}

#ifdef KVX_BANKED
kvx_player *kvx_open_banked(kvx_disc *disc, unsigned flags) {
#else
kvx_player *kvx_open(kvx_disc *disc, unsigned flags) {
#endif
    if((flags & ~(KVX_SOFT|KVX_BACKGROUND)) || !disc || !disc->capacity ||
       disc->closing || disc->bound || disc->end || disc->request)
        return NULL;
    kvx_player *p = memalign(32,sizeof(*p));
    if(!p) return NULL;
    memset(p,0,sizeof(*p));
    if(pvr_txr_surface_alloc(&p->texture,1024,512,PVR_TXR_SURFACE_YUV422,
                             PVR_TXR_SURFACE_VQ,false)) {
        free(p);
        return NULL;
    }
    p->disc = disc;
    prepare(&p->screen,p->texture.vram,flags);
#ifdef KVX_BANKED
    if(bank_open(p)) {
        free(p->offsets);
        pvr_txr_surface_release(&p->texture);
        free(p);
        return NULL;
    }
#else
    p->input.pull = kvx_pull_bytes;
    p->input.context = disc;
    p->input.bytes = disc->bytes;
    p->stream = snd_stream_alloc(supply,RING);
    if(p->stream == SND_STREAM_INVALID) {
        pvr_txr_surface_release(&p->texture);
        free(p);
        return NULL;
    }
    snd_stream_set_userdata(p->stream,p);
#endif
    disc->bound = 1;
    return p;
}
