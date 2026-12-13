/* Copyright (C) 2026 Joseph Black */
/* Independent short-read staging and PCM cursor; no device ownership. */
#include "adx_stream_internal.h"
#include "adx_decoder_internal.h"
#include "adx_math.h"
#include "adx_filter.h"
#include <string.h>
#define STREAM_MAGIC UINT32_C(0x41445853)
static bool valid(const struct kosdec_adx_stream *s) {
    return s && s->magic == STREAM_MAGIC;
}
void kosdec_adx_stream_init(struct kosdec_adx_stream *s, kosdec_adx_read_at read_at,
                          void *context, uint32_t bytes, bool repeat) {
    if(!s) return;
    memset(s, 0, sizeof(*s));
    s->magic = STREAM_MAGIC;
    kosdec_adx_init(&s->decoder);
    s->read_at = read_at; s->context = context;
    s->input_bytes = bytes; s->repeat = repeat;
    if(!read_at) s->terminal = KOSDEC_ADX_BAD_ARGUMENT;
}
void kosdec_adx_stream_pause(struct kosdec_adx_stream *s, bool paused) {
    if(valid(s) && !s->terminal) s->paused = paused;
}
void kosdec_adx_stream_release_loop(struct kosdec_adx_stream *s) {
    if(valid(s) && !s->terminal) s->repeat = false;
}
void kosdec_adx_stream_cancel(struct kosdec_adx_stream *s) {
    if(valid(s) && !s->terminal) s->terminal = KOSDEC_ADX_CANCELLED;
}
enum kosdec_adx_status kosdec_adx_stream_set_linked(struct kosdec_adx_stream *s,bool enabled) {
    if(!valid(s) || s->terminal || s->byte_position || s->input_count || s->seeking)
        return KOSDEC_ADX_BAD_ARGUMENT;
    if(enabled && s->repeat) return KOSDEC_ADX_UNSUPPORTED;
    s->linked=s->follow_links=enabled;
    s->link_released=false;
    return KOSDEC_ADX_DONE;
}
enum kosdec_adx_status kosdec_adx_stream_set_link_follow(
    struct kosdec_adx_stream *s, bool enabled) {
    if(!valid(s)) return KOSDEC_ADX_BAD_ARGUMENT;
    if(!s->linked) return KOSDEC_ADX_UNSUPPORTED;
    if(s->terminal) return s->terminal;
    if(enabled && s->link_released) return KOSDEC_ADX_BAD_ARGUMENT;
    s->follow_links=enabled;
    return KOSDEC_ADX_MORE;
}
enum kosdec_adx_status kosdec_adx_stream_release_link(struct kosdec_adx_stream *s) {
    enum kosdec_adx_status status=kosdec_adx_stream_set_link_follow(s,false);
    if(status==KOSDEC_ADX_MORE) s->link_released=true;
    return status;
}
static void consume(struct kosdec_adx_stream *s, size_t bytes) {
    s->input_used += (unsigned)bytes;
    s->byte_position += (uint32_t)bytes;
}
static bool pending_rewind(const struct kosdec_adx_stream *s) {
    return s->prepared && s->repeat && s->source_frame == s->decoder.loop.end_frame;
}

static bool cached_pcm(const struct kosdec_adx_stream *s) {
    return s->prepared && s->source_frame < s->decoder.total_frames &&
           s->cache_position < s->cache_frames;
}

/* Append a bounded chunk at the end of the contiguous, unconsumed window. */
static enum kosdec_adx_status stage_bytes(struct kosdec_adx_stream *s, size_t room) {
    uint32_t offset = s->byte_position + (s->input_count - s->input_used);
    size_t request = s->input_bytes - offset;
    if(request > MEDIA_ADX_READ_CHUNK) request = MEDIA_ADX_READ_CHUNK;
    if(request > room) request = room;
    if(!request) return KOSDEC_ADX_NEED_OUTPUT;
    struct kosdec_adx_input_result in = s->read_at(s->context,offset,s->input+s->input_count,request);
    if(in.status == KOSDEC_ADX_INPUT_DATA && in.bytes && in.bytes <= request) {
        s->input_count += (unsigned)in.bytes;
        return KOSDEC_ADX_MORE;
    }
    if(in.status == KOSDEC_ADX_INPUT_WAIT && !in.bytes)
        return KOSDEC_ADX_NEED_INPUT;
    return in.status == KOSDEC_ADX_INPUT_END && !in.bytes ?
        KOSDEC_ADX_TRUNCATED : KOSDEC_ADX_IO_ERROR;
}

enum kosdec_adx_status media_adx_stream_step_file(struct kosdec_adx_stream *s) {
    if(s->terminal) return s->terminal;
    if(s->paused || pending_rewind(s) ||
       (s->linked && s->linked_entries && !s->follow_links && !s->prepared))
        return KOSDEC_ADX_NEED_OUTPUT;
    if(s->staged_error) return KOSDEC_ADX_NEED_OUTPUT;
    if(s->input_used) {
        s->input_count -= s->input_used;
        memmove(s->input,s->input+s->input_used,s->input_count);
        s->input_used = 0;
    }
    enum kosdec_adx_status status = KOSDEC_ADX_NEED_OUTPUT;
    for(unsigned i=0; i<sizeof(s->input)/MEDIA_ADX_READ_CHUNK; ++i) {
        status = stage_bytes(s,sizeof(s->input)-s->input_count);
        if(status != KOSDEC_ADX_MORE)
            break;
    }
    if(status >= KOSDEC_ADX_DONE) {
        if(!s->input_count && !cached_pcm(s))
            return s->terminal = status;
        /* Earlier bytes remain valid. Observe the fault at decoder demand. */
        s->staged_error = status;
        return KOSDEC_ADX_MORE;
    }
    return status;
}

static struct kosdec_adx_stream_result read_step(
    struct kosdec_adx_stream *s, int16_t *output, size_t capacity, bool separate_transport,
    bool classify_channel_limit) {
    struct kosdec_adx_stream_result result = {KOSDEC_ADX_BAD_ARGUMENT, 0};
    if(!valid(s) || (!output && capacity) ||
       (output && (uintptr_t)output % _Alignof(int16_t))) return result;
    if(s->terminal) { result.status = s->terminal; return result; }
    result.status = KOSDEC_ADX_MORE;
    if(s->paused) return result;
    if(!capacity) { result.status = KOSDEC_ADX_NEED_OUTPUT; return result; }
    if(s->linked && s->linked_entries && !s->follow_links && !s->prepared) {
        result.status=KOSDEC_ADX_DONE;goto terminal;
    }
    struct kosdec_adx_decoder *d = &s->decoder;
    if(pending_rewind(s)) {
        s->byte_position = d->loop.start_byte;
        s->source_frame = d->loop.start_frame;
        s->input_used = s->input_count = 0;
        s->staged_error = KOSDEC_ADX_MORE;
        s->cache_position = s->cache_frames = 0;
        ++s->wraps;
    }
    bool direct = false;
    if(cached_pcm(s)) goto emit;
    if(s->input_used == s->input_count && s->byte_position < s->input_bytes) {
        if(s->staged_error) {
            result.status = s->staged_error;
            goto terminal;
        }
        if(separate_transport) {
            result.status = KOSDEC_ADX_NEED_INPUT;
            return result;
        }
        s->input_count = s->input_used = 0;
        result.status = stage_bytes(s,MEDIA_ADX_READ_CHUNK);
        if(result.status >= KOSDEC_ADX_DONE) goto terminal;
        if(result.status != KOSDEC_ADX_MORE) return result;
    }
    size_t available = s->input_count - s->input_used;
    const uint8_t *input = s->input + s->input_used;
    bool final = available == s->input_bytes - s->byte_position;
    if(!s->prepared || s->source_frame == d->total_frames) {
        if(s->prepared) d->frames_done = d->total_frames;
        size_t take=available;
        if(s->linked) {
            size_t remaining=s->prepared?d->footer_bytes-d->footer_used:d->header_bytes-d->header_used;
            if(take>remaining) take=remaining;
        }
        bool final_header_input = final && take == available;
        struct kosdec_adx_result parsed = classify_channel_limit && !s->prepared && !s->linked ?
            media_adx_decode_header(d,input,take,final_header_input,MEDIA_ADX_HEADER_PHASED_DIRECT) :
            kosdec_adx_decode(d,input,take,NULL,0,final_header_input);
        consume(s, parsed.consumed);
        result.status = parsed.status;
        if(s->linked && s->prepared &&
           (result.status==KOSDEC_ADX_NEED_END || result.status==KOSDEC_ADX_DONE)) {
            ++s->linked_entries;
            if(!s->follow_links || s->byte_position==s->input_bytes) {
                result.status=KOSDEC_ADX_DONE;goto terminal;
            }
            kosdec_adx_pcm_filter filter=d->filter;
            void *filter_context=d->filter_context;
            kosdec_adx_init(d);
            (void)kosdec_adx_set_filter(d,filter,filter_context);
            s->segment_start=s->byte_position;
            s->source_frame=0;
            s->prepared=false;
            s->cache_position=s->cache_frames=0;
            result.status=KOSDEC_ADX_MORE;
            return result;
        }
        if(result.status >= KOSDEC_ADX_DONE) goto terminal;
        if(!s->prepared && d->header_ready) {
            uint64_t body_end = d->header_bytes +
                ((uint64_t)d->total_frames + 31u) / 32u * 18u * d->channels;
            if(body_end + s->segment_start + 18u > s->input_bytes) {
                result.status = KOSDEC_ADX_TRUNCATED; goto terminal;
            }
            if(s->repeat && !d->loop.present) {
                result.status = KOSDEC_ADX_UNSUPPORTED; goto terminal;
            }
            if(s->linked) {
                if(d->loop.present || (s->linked_entries &&
                   (s->linked_rate!=d->sample_rate || s->linked_channels!=d->channels))) {
                    result.status=KOSDEC_ADX_UNSUPPORTED;goto terminal;
                }
                s->linked_rate=d->sample_rate;s->linked_channels=d->channels;
            }
            s->prepared = true;
        }
        /* A bounded linked prefix step may leave locally staged bytes. Do not
           report external starvation to the producer scheduler in that case. */
        if(s->linked && result.status==KOSDEC_ADX_NEED_INPUT && s->input_used<s->input_count)
            result.status=KOSDEC_ADX_MORE;
        return result;
    }
    const size_t group_bytes = 18u * d->channels;
    const uint8_t *group = input;
    if(!d->block_used && available >= group_bytes) {
        /* consume() advances offsets only. No refill happens during decode. */
        consume(s, group_bytes);
    } else {
        size_t bytes = group_bytes - d->block_used;
        if(bytes > available) bytes = available;
        memcpy(d->block + d->block_used, input, bytes);
        d->block_used += (uint8_t)bytes;
        consume(s, bytes);
        if(d->block_used != group_bytes) return result;
        group = d->block;
    }
    for(unsigned ch = 0; ch < d->channels; ++ch)
        if(group[ch * 18] & 0x80) {
            result.status = KOSDEC_ADX_INVALID; goto terminal;
        }
    /* A split group or one crossing a loop end needs its unfiltered tail
       even if the caller releases the loop before the next read. */
    direct = capacity >= 32 && !s->seeking &&
        (s->repeat ? d->loop.end_frame : d->total_frames) - s->source_frame >= 32;
    int16_t *decoded = direct ? output : s->pcm;
    for(unsigned ch = 0; ch < d->channels; ++ch) {
        int clips = media_adx_channel_group(group + ch * 18, 32,
            d->coefficient, d->history[ch], decoded + ch, d->channels);
        if(clips < 0) { result.status = KOSDEC_ADX_INVALID; goto terminal; }
        d->clips += (uint32_t)clips;
    }
    d->block_used = 0;
    s->cache_position = 0; s->cache_frames = 32;
emit:;
    uint32_t endpoint = s->repeat ? d->loop.end_frame : d->total_frames;
    size_t frames = s->cache_frames - s->cache_position;
    if(frames > endpoint - s->source_frame) frames = endpoint - s->source_frame;
    if(frames > capacity) frames = capacity;
    if(!direct)
        memcpy(output, s->pcm + s->cache_position * d->channels,
               frames * d->channels * sizeof(*output));
    s->cache_position += (unsigned)frames;
    s->source_frame += (uint32_t)frames; s->returned_frames += frames;
    result.frames = frames;
    if(!s->seeking)
        media_adx_filter_pcm(d->filter, d->filter_context, d->channels, output, frames);
    return result;
terminal:
    s->terminal = result.status;
    return result;
}
struct kosdec_adx_stream_result media_adx_stream_read(
    struct kosdec_adx_stream *s, int16_t *output, size_t capacity, bool separate_transport,
    bool classify_channel_limit) {
    if(valid(s) && s->seeking)
        return (struct kosdec_adx_stream_result){KOSDEC_ADX_BAD_ARGUMENT,0};
    return read_step(s,output,capacity,separate_transport,classify_channel_limit);
}

bool media_adx_stream_exceeds_channel_limit(const struct kosdec_adx_stream *s) {
    if(!s || s->prepared || s->staged_error || s->terminal != KOSDEC_ADX_UNSUPPORTED ||
       s->decoder.channels <= 2)
        return false;
    const struct kosdec_adx_decoder *d = &s->decoder;
    uint64_t blocks = ((uint64_t)d->total_frames + 31u) / 32u;
    return d->header_bytes + blocks * (18u * d->channels) + 18u <= s->input_bytes;
}

struct kosdec_adx_stream_result kosdec_adx_stream_read(
    struct kosdec_adx_stream *s, int16_t *output, size_t capacity) {
    return media_adx_stream_read(s,output,capacity,false,false);
}
enum kosdec_adx_status kosdec_adx_stream_seek_begin(struct kosdec_adx_stream *s, uint32_t frame) {
    if(!valid(s) || !s->read_at || frame > KOSDEC_ADX_MAX_FRAMES ||
       (s->prepared && frame > s->decoder.total_frames)) return KOSDEC_ADX_BAD_ARGUMENT;
    if(s->repeat || s->linked) return KOSDEC_ADX_UNSUPPORTED;
    kosdec_adx_pcm_filter filter = s->decoder.filter;
    void *context = s->decoder.filter_context;
    kosdec_adx_stream_init(s,s->read_at,s->context,s->input_bytes,false);
    kosdec_adx_set_filter(&s->decoder,filter,context);
    s->seek_frame = frame; s->seeking = true;
    return KOSDEC_ADX_MORE;
}
enum kosdec_adx_status media_adx_stream_seek_step(struct kosdec_adx_stream *s,
                                                bool separate_transport) {
    if(!valid(s)) return KOSDEC_ADX_BAD_ARGUMENT;
    if(s->terminal) return s->terminal;
    if(!s->seeking) return KOSDEC_ADX_BAD_ARGUMENT;
    if(s->paused) return KOSDEC_ADX_MORE;
    int16_t discarded[64];
    size_t frames = s->prepared ? s->seek_frame - s->source_frame : 32;
    if(frames > 32) frames = 32;
    struct kosdec_adx_stream_result r = read_step(s,discarded,frames,separate_transport,false);
    s->returned_frames = 0;
    if(r.status >= KOSDEC_ADX_DONE) return r.status;
    if(s->prepared) {
        if(s->seek_frame > s->decoder.total_frames) {
            s->terminal = KOSDEC_ADX_BAD_ARGUMENT;
            return s->terminal;
        }
        if(s->source_frame == s->seek_frame) {
            s->seeking = false;
            return KOSDEC_ADX_DONE;
        }
    }
    return r.status == KOSDEC_ADX_NEED_OUTPUT ? KOSDEC_ADX_MORE : r.status;
}

enum kosdec_adx_status kosdec_adx_stream_seek_step(struct kosdec_adx_stream *s) {
    return media_adx_stream_seek_step(s,false);
}
