/* Validate and optionally reconstruct a YUV420p stream. Resolve the PVR
   indices independently of the decoder's tile addressing. */
#include "../src/reader.h"
#include "../src/decode.h"
#include <stdio.h>

static ptrdiff_t fragment(void *f, uint32_t at, void *dst, size_t n) {
    if(ftell(f) != at) return -1;
    if(n > 4093) n = 4093;
    return fread(dst,1,n,f) == n ? (ptrdiff_t)n : -1;
}

static unsigned spread(unsigned v) {
    unsigned result=0;
    for(unsigned i=0;i<8;i++) result |= ((v>>i)&1) << (2*i);
    return result;
}

static int unpack(const kvx_texture *tex, FILE *out) {
    static uint8_t image[YUV];
    const uint8_t *indices=(const uint8_t *)tex->cells;
    for(unsigned y=0;y<HEIGHT/2;y++)
        for(unsigned x=0;x<WIDTH/2;x++) {
            unsigned slot=(x/256)*65536 + 2*spread(x) + spread(y);
            if(slot >= sizeof(tex->cells)) return -1;
            const uint8_t *e=tex->book+8*indices[slot];
            uint8_t *p=image+2*y*WIDTH+2*x;
            p[0]=e[1]; p[1]=e[5]; p[WIDTH]=e[3]; p[WIDTH+1]=e[7];
            if(e[0]!=e[2] || e[4]!=e[6]) return -1;
            image[PIXELS+y*WIDTH/2+x]=e[0];
            image[PIXELS+PIXELS/4+y*WIDTH/2+x]=e[4];
        }
    return out && fwrite(image,1,YUV,out)!=YUV ? -1 : 0;
}

int main(int argc,char **argv) {
    if(argc!=2 && argc!=3) return 2;
    FILE *f=fopen(argv[1],"rb");
    if(!f || fseek(f,0,SEEK_END)) return 1;
    long len=ftell(f);
    if(len<=0 || len>UINT32_MAX || fseek(f,0,SEEK_SET)) return 1;
    static kvx_texture tex;
    static uint8_t scratch[BASE_BYTES];
    kvx_reader r={.bytes=len,.pull=fragment,.context=f};
    int rc;
    while(!(rc=read_lead(&r))) {}
    if(rc<0) return 1;
    FILE *out=argc==3 ? fopen(argv[2],"wbx") : NULL;
    if(argc==3 && !out) return 1;
    unsigned sound=r.sound_bytes, held=0;
    while(r.index<r.frames) {
        while(!(rc=read_tick(&r))) {}
        if(rc<0 || reconstruct(&tex,scratch,&r.op,r.picture) || unpack(&tex,out)) {
            rc=-1;
            break;
        }
        sound+=r.sound_bytes;
        held+=r.op.kind==HOLD;
    }
    fclose(f);
    if((out && fclose(out)) || rc<0 || sound!=r.frames*TICK || r.index!=r.frames)
        return 1;
    printf("%u frames, %u held, %u stereo frames\n",r.frames,held,sound);
    return 0;
}
