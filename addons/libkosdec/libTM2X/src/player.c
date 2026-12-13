/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x_player.h>
#include "audio.h"
#include "picture.h"
#include <kos.h>
#include <errno.h>
#include <malloc.h>
#include <stdalign.h>
#include <string.h>

enum { RING = 32768, PREFILL = 2 * RING };

struct kosdec_tm2x_player {
    kosdec_tm2x_t codec;
    kosdec_tm2x_avi_t movie;
    tm_audio_t audio;
    uint8_t *packet, *audio_packet, *planes, *pcm;
    size_t limit, bytes, head, queued;
    uint32_t video_offset, video_size;
    size_t video_have;
    uint64_t start, due, remainder, audio_bytes;
    uint64_t played, serviced_at, service_interval, prefetched_at;
    const uint8_t *image;
    snd_stream_hnd_t stream;
    pvr_txr_surface_t texture;
    pvr_txr_request_t *upload;
    pvr_render_ticket_t ticket;
    alignas(32) pvr_poly_hdr_t header;
    alignas(32) pvr_vertex_t vertices[4];
    int started, audio_end, video_end, ready, uploaded, pending, uncertain, result;
};

typedef kosdec_tm2x_player_t player_t;

static unsigned extent(unsigned n) {
    unsigned p = 8;
    while(p < n)
        p *= 2;
    return p;
}

static void geometry(player_t *p, const kosdec_tm2x_view_t *v,
                     unsigned w, unsigned h) {
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_txr(&ctx, PVR_LIST_OP_POLY,
                     PVR_TXRFMT_YUV422 | PVR_TXRFMT_NONTWIDDLED,
                     w, h, p->texture.vram, PVR_FILTER_BILINEAR);
    ctx.gen.culling = PVR_CULLING_NONE;
    ctx.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&p->header, &ctx);
    for(unsigned i = 0; i < 4; ++i) {
        p->vertices[i] = (pvr_vertex_t){
            .flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
            .x = v->x + ((i & 1) ? v->width : 0),
            .y = v->y + ((i & 2) ? v->height : 0),
            .u = ((i & 1) ? p->movie.width - 0.5f : 0.5f) / w,
            .v = ((i & 2) ? p->movie.height - 0.5f : 0.5f) / h,
            .z = 1.0f, .argb = 0xffffffff
        };
    }
}

/* Only called synchronously by start/poll. The stream driver deinterleaves
   or copies into its own DMA storage before returning to the caller. */
static void *supply(snd_stream_hnd_t stream, int request, int *got) {
    player_t *p = snd_stream_get_userdata(stream);
    *got = 0;
    if(!p || request <= 0 || (size_t)request > p->queued)
        return NULL;
    void *data = p->pcm + p->head;
    p->head += request;
    p->queued -= request;
    *got = request;
    return data;
}

static int refill(player_t *p) {
    if(p->queued >= PREFILL)
        return 0;
    if(p->head >= PREFILL) {
        memmove(p->pcm, p->pcm + p->head, p->queued);
        p->head = 0;
    }
    const size_t frames = tm_frames(&p->movie);
    while(p->queued < PREFILL) {
        uint8_t *dst = p->pcm + p->head + p->queued;
        if(!p->audio_end) {
            size_t written;
            int rc = tm_block(&p->audio, p->audio_packet, (int16_t *)dst, frames, &written);
            if(rc == 2)
                return 1;
            if(rc < 0)
                return -1;
            if(rc) {
                size_t n = written * 2 * p->movie.channels;
                p->queued += n;
                p->audio_bytes += n;
                continue;
            }
            p->audio_end = 1;
        }
        /* Continue the sound clock for any video tail, not for a short read. */
        memset(dst, 0, PREFILL - p->queued);
        p->queued = PREFILL;
    }
    return 0;
}

int kosdec_tm2x_service_audio(player_t *p) {
    if(!p || p->result < 0)
        return -1;
    if(!p->started || !p->movie.audio || p->result)
        return 0;
    snd_stream_status_t status;
    p->serviced_at = timer_us_gettime64();
    if(refill(p) < 0 || snd_stream_poll_ex(p->stream) ||
       snd_stream_get_status(p->stream, &status) || status.played_bytes < p->played) {
        p->result = -1;
        return -1;
    }
    p->played = status.played_bytes;
    return 0;
}

static int audio_due(void *context) {
    player_t *p = context;
    if(timer_us_gettime64() - p->serviced_at < p->service_interval)
        return 0;
    return kosdec_tm2x_service_audio(p);
}

static int prefetch(player_t *p) {
    const kosdec_tm2x_avi_t *m = &p->movie;
    if(m->prefetch) {
        p->prefetched_at = timer_us_gettime64();
        uint32_t keep = p->video_size ? p->video_offset + p->video_have : m->cursor;
        if(m->audio && !p->audio_end) {
            uint32_t audio = p->audio.left ? p->audio.offset : p->audio.avi.cursor;
            if(audio < keep)
                keep = audio;
        }
        if(m->prefetch(m->user, keep))
            return -1;
    }
    return 0;
}

/* The compressed picture is entirely local here. Keep the asynchronous
   reader moving during expensive reconstruction, without evicting either
   cursor or waiting for I/O in the decoder. */
static int service_picture(void *context) {
    player_t *p = context;
    if(p->movie.prefetch && timer_us_gettime64() - p->prefetched_at >= 4000) {
        if(prefetch(p))
            return -1;
        if(p->started && p->movie.audio && p->queued < PREFILL && refill(p) < 0)
            return -1;
    }
    return p->started && p->movie.audio ? audio_due(p) : 0;
}

static int picture(player_t *p) {
    kosdec_tm2x_avi_t *m = &p->movie;
    int type = KOSDEC_TM2X_VIDEO;
    if(!p->video_size) {
        uint32_t offset, size;
        do {
            type = kosdec_tm2x_next(m, &offset, &size);
        } while(type == KOSDEC_TM2X_AUDIO);
        if(type == KOSDEC_TM2X_WAIT)
            return 1;
        if(type == KOSDEC_TM2X_VIDEO) {
            if(size > p->limit)
                return -1;
            p->video_offset = offset;
            p->video_size = size;
        }
    }
    if(type == KOSDEC_TM2X_END) {
        p->video_end = 1;
        return p->image ? 0 : -1;
    }
    if(type == KOSDEC_TM2X_VIDEO) {
        int (*service)(void *) = m->prefetch ? service_picture :
            (p->started && m->audio ? audio_due : NULL);
        int rc = tm_fill(m, p->video_offset, p->packet, p->video_size, &p->video_have);
        if(rc)
            return rc;
        if((service && service(p)) ||
           tm2x_decode_serviced(&p->codec, p->packet, p->video_size, &p->image, service, p))
            return -1;
        p->video_size = 0;
        p->video_have = 0;
    }
    else if(type != KOSDEC_TM2X_REPEAT || !p->image)
        return -1;
    p->ready = type;
    return 0;
}

static int upload(player_t *p) {
    if(!p->upload) {
        if(pvr_txr_surface_upload_part_async(&p->texture, 0, p->image,
                                             p->bytes, &p->upload))
            return errno == EBUSY ? 0 : -1;
        return 0;
    }
    pvr_txr_request_status_t status;
    if(pvr_txr_request_get_status(p->upload, &status))
        return -1;
    if(status.state == PVR_TXR_REQUEST_DMA)
        return 0;
    if(status.state != PVR_TXR_REQUEST_COMPLETE || status.result ||
       status.completed_bytes != p->bytes)
        return -1;
    if(pvr_txr_request_destroy(p->upload))
        return -1;
    p->upload = NULL;
    p->uploaded = 1;
    return 1;
}

static int present(player_t *p, uint64_t now) {
    if(!p->uploaded) {
        int rc = upload(p);
        if(rc <= 0)
            return rc;
    }
    if(now < p->due || pvr_check_ready())
        return 0;
    if(pvr_wait_ready())
        return -1;
    p->uncertain = 1;
    pvr_scene_begin();
    if(pvr_list_begin(PVR_LIST_OP_POLY) ||
       pvr_prim(&p->header, sizeof(p->header)) ||
       pvr_prim(p->vertices, sizeof(p->vertices)) ||
       pvr_list_finish() || pvr_scene_finish_tracked(&p->ticket))
        return -1;
    p->uncertain = 0;
    p->uploaded = 0;
    p->pending = 1;
    return 1;
}

static int step(player_t *p) {
    const kosdec_tm2x_avi_t *m = &p->movie;
    if(prefetch(p))
        return -1;
    if(!p->started) {
        if(!p->ready) {
            int rc = picture(p);
            if(rc)
                return rc < 0 ? -1 : 0;
        }
        if(m->audio) {
            snd_stream_config_t cfg;
            int rc = refill(p);
            if(rc)
                return rc < 0 ? -1 : 0;
            if(snd_stream_config_init(&cfg))
                return -1;
            cfg.channels = m->channels;
            cfg.sample_rate = m->sample_rate;
            cfg.format = SND_STREAM_FORMAT_PCM16;
            if(snd_stream_start_ex(p->stream, &cfg))
                return -1;
        }
        p->start = timer_us_gettime64();
        p->started = 1;
    }
    if(kosdec_tm2x_service_audio(p))
        return -1;
    if(!p->ready && !p->video_end) {
        int rc = picture(p);
        if(rc)
            return rc < 0 ? -1 : 0;
    }
    if(m->audio && audio_due(p))
        return -1;
    if(p->pending) {
        pvr_render_stage_t stage;
        if(pvr_render_ticket_get_stage(&p->ticket, &stage))
            return -1;
        if(stage < PVR_RENDER_STAGE_DISPLAYED)
            return 0;
        p->pending = 0;
    }
    /* The previous sample is retired. Start DMA ahead of the presentation
       deadline, but only submit a due picture. Count actual output, not
       decoded bytes, and wait for both tails on the final turn. */
    uint64_t now = m->audio ?
        p->played * 1000000 / (2 * m->channels * m->sample_rate) :
        timer_us_gettime64() - p->start;
    if(p->ready == KOSDEC_TM2X_VIDEO) {
        int rc = present(p, now);
        if(rc <= 0)
            return rc;
    }
    else if(now < p->due)
        return 0;
    else if(p->video_end)
        return !m->audio || (p->audio_end && p->played >= p->audio_bytes);
    p->ready = 0;
    p->remainder += (uint64_t)m->scale * 1000000;
    p->due += p->remainder / m->rate;
    p->remainder %= m->rate;
    return 0;
}

int kosdec_tm2x_poll(player_t *p) {
    if(!p)
        return -1;
    if(!p->result)
        p->result = step(p);
    return p->result;
}

int kosdec_tm2x_close(player_t **slot) {
    if(!slot || !*slot)
        return 0;
    player_t *p = *slot;
    p->result = -1;
    if(p->stream != SND_STREAM_INVALID) {
        if(snd_stream_destroy_ex(p->stream, SND_STREAM_TRANSFER_TIMEOUT_DEFAULT))
            return -1;
        p->stream = SND_STREAM_INVALID;
    }
    if(p->uncertain || (p->pending &&
       pvr_render_ticket_wait(&p->ticket, PVR_RENDER_STAGE_COMPLETE, 2000)))
        return -1;
    if(p->upload) {
        /* Timeout is not cancellation. Destroy only accepts a retired DMA,
           including a terminal failure. Keep the owner on EBUSY. */
        pvr_txr_request_status_t status;
        pvr_txr_request_wait(p->upload, 2000, &status);
        if(pvr_txr_request_destroy(p->upload))
            return -1;
        p->upload = NULL;
    }
    if(p->texture.vram)
        pvr_txr_surface_release(&p->texture);
    free(p->pcm);
    free(p->packet);
    free(p->planes);
    free(p);
    *slot = NULL;
    return 0;
}

player_t *kosdec_tm2x_create(const kosdec_tm2x_avi_t *m,
                              const kosdec_tm2x_view_t *v) {
    if(!m || !v || !m->video || !m->read || !m->rate || !m->scale ||
       !kosdec_tm2x_bytes(m->width, m->height) || m->width > 1024 ||
       m->height > 1024 || !v->width || !v->height || !v->max_packet ||
       v->x > UINT32_MAX - v->width || v->y > UINT32_MAX - v->height ||
       (m->audio && (!tm_supported(m) || m->sample_rate > 48000)))
        return NULL;
    player_t *p = memalign(32, sizeof(*p));
    if(!p)
        return NULL;
    memset(p, 0, sizeof(*p));
    p->stream = SND_STREAM_INVALID;
    p->movie = *m;
    unsigned w = extent(m->width), h = extent(m->height);
    p->bytes = w * m->height * 2;
    p->limit = v->max_packet;
    p->planes = memalign(32, 2 * p->bytes);
    size_t batch = m->audio ? tm_batch(m) : 0;
    p->packet = malloc(p->limit);
    if(!p->planes || !p->packet ||
       pvr_txr_surface_alloc(&p->texture, w, h, PVR_TXR_SURFACE_YUV422,
                             PVR_TXR_SURFACE_LINEAR, false) ||
       kosdec_tm2x_init_pitched(&p->codec, m->width, m->height, w*2,
                                p->planes, p->planes + p->bytes, p->bytes))
        goto failed;
    memset(p->planes, 0, 2 * p->bytes);
    geometry(p, v, w, h);
    if(m->audio) {
        p->audio.avi = *m;
        /* Audio service can run while the decoder borrows the video
           packet. Keep its compressed batch outside the live PCM queue. */
        size_t pcm_bytes = 2 * PREFILL + 2 * tm_frames(m) * m->channels;
        p->pcm = memalign(32, pcm_bytes + batch);
        if(!p->pcm)
            goto failed;
        p->audio_packet = p->pcm + pcm_bytes;
        /* Quarter of the per-channel PCM16 hardware ring. */
        p->service_interval = (uint64_t)RING * 1000000 / (8 * m->sample_rate);
        p->stream = snd_stream_alloc(supply, RING);
        if(p->stream == SND_STREAM_INVALID)
            goto failed;
        snd_stream_set_userdata(p->stream, p);
    }
    return p;
failed:
    kosdec_tm2x_close(&p);
    return NULL;
}
