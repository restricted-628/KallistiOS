/* KOS Video: planar YUV420p and original stereo PCM16LE. */
#include "../src/wire.h"
#include <stdio.h>
#include <stdlib.h>
#include "encode.h"

typedef struct { int sample, step; } predictor;

static unsigned encode(predictor *s, const uint8_t *pcm) {
    static const int factor[] = {230,230,230,230,307,409,512,614};
    int error = (int16_t)(pcm[0] | pcm[1]<<8) - s->sample;
    int m = 4 * abs(error) / s->step;
    if(m > 7) m = 7;
    int delta = ((2*m+1) * s->step) >> 3;
    if(delta > 32767) delta = 32767;
    s->sample += error < 0 ? -delta : delta;
    if(s->sample > 32767) s->sample = 32767;
    if(s->sample < -32768) s->sample = -32768;
    s->step = s->step * factor[m] >> 8;
    if(s->step < 127) s->step = 127;
    if(s->step > 24576) s->step = 24576;
    return m | (error < 0 ? 8 : 0);
}

static int sound(FILE *pcm, predictor s[2], uint8_t *dst, size_t n) {
    uint8_t in[4*TICK];
    while(n) {
        if(fread(in,1,sizeof(in),pcm) != sizeof(in))
            return -1;
        for(int i = 0; i < 4*TICK; i += 4)
            *dst++ = encode(s,in+i)<<4 | encode(s+1,in+i+2);
        n -= TICK;
    }
    return 0;
}

static int pack(FILE *video, FILE *pcm, FILE *out, unsigned budget) {
    static uint8_t frames[2][YUV], head[HEADER+LEAD*TICK], buf[RECORD+TICK+LIMIT];
    predictor state[2] = {{0,127},{0,127}};
    if(fseek(video,0,SEEK_END) || fseek(pcm,0,SEEK_END)) return -1;
    long size=ftell(video), length=ftell(pcm);
    if(size<=0 || size%YUV || size/YUV>UINT32_MAX/(LIMIT+TICK+RECORD) ||
       length<=0 || length/(4*TICK)!=size/YUV || length%(4*TICK) ||
       fseek(video,0,SEEK_SET) || fseek(pcm,0,SEEK_SET)) return -1;
    unsigned ticks=size/YUV, pre=HEADER+ahead(ticks);
    if(sound(pcm,state,head+HEADER,ahead(ticks)) || fwrite(head,1,pre,out)!=pre)
        return -1;
    unsigned direct=0, packed=0, held=0, detail=0, base=0;
    for(unsigned i=0;i<ticks;i++) {
        unsigned audio=ticks-i>LEAD ? TICK : 0;
        uint8_t *body=buf+RECORD,*frame=frames[i&1];
        if(sound(pcm,state,body,audio) || fread(frame,1,YUV,video)!=YUV)
            return -1;
        kvx_op op={.kind=HOLD};
        if(i && !memcmp(frame,frames[!(i&1)],YUV))
            ++held;
        else if(picture(frame,body+audio,&op,budget))
            return -1;
        direct+=op.kind==DIRECT;
        packed+=op.kind==PACKED;
        detail+=op.patches;
        base+=op.base;
        put32(buf,op.size | (op.kind<<24));
        put32(buf+4,op.base | (op.patches<<16));
        put32(buf+8,~update(update(~0u,buf,8),body,audio+op.size));
        size_t n=RECORD+audio+op.size;
        if(fwrite(buf,1,n,out)!=n) return -1;
    }
    long total=ftell(out);
    if(total<=0 || total>UINT32_MAX) return -1;
    header(head,ticks,total);
    if(fseek(out,0,SEEK_SET) || fwrite(head,1,HEADER,out)!=HEADER) return -1;
    printf("ticks=%u direct=%u LZ4=%u hold=%u base=%u patches=%u bytes=%ld\n",
           ticks,direct,packed,held,base,detail,total);
    return 0;
}

int main(int argc,char **argv) {
    if(argc>4 && !strcmp(argv[argc-1],"--color")) {
        chroma_weight=2;
        --argc;
    }
    if(argc!=4 && argc!=5) {
        fprintf(stderr,"usage: kvxenc frames.yuv stereo.s16le output.kvx [target 4096..24000] [--color]\n");
        return 2;
    }
    char *end=NULL;
    unsigned long budget=argc==5 ? strtoul(argv[4],&end,10) : BASE_BYTES;
    if((end && *end) || budget<4096 || budget>LIMIT) return 2;
    FILE *v=fopen(argv[1],"rb"), *p=fopen(argv[2],"rb");
    if(!v || !p) { perror("input"); return 1; }
    FILE *o=fopen(argv[3],"wbx");
    if(!o) { perror(argv[3]); return 1; }
    int error=pack(v,p,o,budget);
    fclose(v);
    fclose(p);
    if(fclose(o) || error) {
        fprintf(stderr,"KVX encoding failed; check lengths and profile\n");
        remove(argv[3]);
        return 1;
    }
    return 0;
}
