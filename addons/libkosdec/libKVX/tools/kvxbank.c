/* Repack interleaved KVX without requantizing any picture or source audio sample. */
#include <stdio.h>
#include "../src/reader.h"
#include "../src/decode.h"
#include "../src/bank.h"

static ptrdiff_t pull(void *f, uint32_t pos, void *dst, size_t n) {
    if(ftell(f) != (long)pos) return -1;
    return fread(dst,1,n,f)==n ? (ptrdiff_t)n : -1;
}

typedef struct { int last, scale; } predictor;

/* Follow the encoder predictor to author a quiet end, not PCM zero bytes. */
static unsigned sample(predictor *s, int code) {
    static const int scale[]={230,230,230,230,307,409,512,614};
    if(code<0) {
        int n=(s->last<0 ? -s->last : s->last)*4/s->scale;
        code=(n>7 ? 7 : n) | (s->last>0 ? 8 : 0);
    }
    int m=code&7, d=((2*m+1)*s->scale)>>3;
    if(d>32767) d=32767;
    s->last+=code&8 ? -d : d;
    if(s->last>32767) s->last=32767;
    if(s->last< -32768) s->last=-32768;
    s->scale=s->scale*scale[m]>>8;
    if(s->scale<127) s->scale=127;
    if(s->scale>24576) s->scale=24576;
    return (unsigned)code;
}

static int convert(FILE *src,FILE *audio,FILE *out) {
    static uint8_t meta[HEADER+MAX_GROUPS*8+4], scratch[BASE_BYTES];
    static kvx_texture tex;
    static uint32_t offsets[MAX_GROUPS+1];
    if(fseek(src,0,SEEK_END)) return -1;
    long size=ftell(src);
    if(size<=0 || size>INT32_MAX || fseek(src,0,SEEK_SET)) return -1;
    kvx_reader r={.bytes=(uint32_t)size,.pull=pull,.context=src};
    if(read_lead(&r)!=1 || r.frames>MAX_GROUPS*BANK/TICK) return -1;
    memcpy(meta,r.data,HEADER);
    memcpy(meta,"KVX3",4);
    if(fwrite(r.audio,1,r.sound_bytes,audio)!=r.sound_bytes) return -1;
    unsigned groups=(r.frames*TICK+BANK-1)/BANK;
    unsigned at=directory_sectors(groups)*SECTOR_BYTES;
    for(unsigned g=0;g<groups;g++) {
        if(fseek(out,at,SEEK_SET)) return -1;
        unsigned bytes=0;
        while(r.index<r.frames && r.index<first_picture(g+1)) {
            if(read_tick(&r)!=1 || reconstruct(&tex,scratch,&r.op,r.picture) ||
               fwrite(r.audio,1,r.sound_bytes,audio)!=r.sound_bytes) return -1;
            put32(r.data+8,~update(update(~0u,r.data,8),r.picture,r.op.size));
            if(fwrite(r.data,1,RECORD,out)!=RECORD ||
               fwrite(r.picture,1,r.op.size,out)!=r.op.size) return -1;
            bytes+=RECORD+r.op.size;
        }
        put32(meta+HEADER+4*g,bytes);
        at+=sectors_for(bytes)*SECTOR_BYTES;
        if(!g) {
            offsets[0]=at;
            at+=BANK;
        }
        offsets[g+1]=at;
        at+=BANK;
    }
    if(r.index!=r.frames || ftell(audio)!=(long)r.frames*TICK ||
       fseek(audio,0,SEEK_SET)) return -1;
    predictor pred[2]={{0,127},{0,127}};
    unsigned left=r.frames*TICK;
    for(unsigned b=0;b<=groups;b++) {
        uint8_t bank[BANK]={0};
        for(unsigned i=0;i<BANK;i++) {
            int pair=left ? fgetc(audio) : -1;
            if(left && pair<0) return -1;
            for(unsigned ch=0;ch<2;ch++) {
                int code=left ? (pair>>(ch ? 0 : 4))&15 : -1;
                bank[ch*HALF+i/2]|=sample(pred+ch,code)<<(4*(i&1));
            }
            if(left) left--;
        }
        put32(meta+HEADER+4*(groups+b),~update(~0u,bank,BANK));
        if(fseek(out,offsets[b],SEEK_SET) || fwrite(bank,1,BANK,out)!=BANK) return -1;
    }
    put32(meta+20,at);
    put32(meta+28,directory_crc(meta,groups));
    size_t length=HEADER+8*groups+4;
    if(left || fseek(out,0,SEEK_SET) || fwrite(meta,1,length,out)!=length) return -1;
    printf("%u pictures, %u logical samples/channel, %u banks incl. guard, %u bytes\n",
           r.frames,r.frames*TICK,groups+1,at);
    return 0;
}

int main(int argc,char **argv) {
    if(argc!=3) {
        fprintf(stderr,"usage: kvxbank source.kvx banked.kvx\n");
        return 2;
    }
    FILE *in=fopen(argv[1],"rb"),*audio=tmpfile();
    if(!in || !audio) { perror("input"); return 1; }
    FILE *out=fopen(argv[2],"wbx");
    if(!out) { perror("output"); return 1; }
    int rc=convert(in,audio,out);
    fclose(in);
    fclose(audio);
    if(fclose(out) || rc) {
        remove(argv[2]);
        fprintf(stderr,"invalid input or I/O error\n");
        return 1;
    }
    return 0;
}
