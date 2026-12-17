/* Native two-level VQ. Host only; SH-4 never searches a codebook. */
#include <vq.h>
#include "../src/decode.h"
#include <lz4hc.h>

enum { TRAIN = 2048, DIM = 6 };
typedef struct {
    unsigned gain, at;
    uint8_t indices[4];
} correction;

static int by_gain(const void *a,const void *b) {
    const correction *x=a,*y=b;
    if(x->gain != y->gain) return x->gain < y->gain ? 1 : -1;
    return (int)x->at-(int)y->at;
}
static int by_position(const void *a,const void *b) {
    return (int)((const correction *)a)->at-(int)((const correction *)b)->at;
}

static unsigned unspread(unsigned a) {
    return (a&1) | ((a&4)>>1) | ((a&16)>>2) | ((a&64)>>3);
}

static void gather(const uint8_t *src, uint8_t samples[CELLS][24]) {
    for(unsigned i=0;i<CELLS;i++) {
        unsigned x=64*(i/TILE%10)+4*unspread((i%TILE)>>1);
        unsigned y=64*(i/TILE/10)+4*unspread(i%TILE);
        for(unsigned q=0;q<4;q++) {
            unsigned a=x+(q&2), b=y+2*(q&1);
            unsigned c=PIXELS+b/2*(WIDTH/2)+a/2;
            uint8_t *p=samples[i]+DIM*q;
            const uint8_t *l=src+b*WIDTH+a;
            p[0]=l[0]; p[1]=l[WIDTH]; p[2]=l[1]; p[3]=l[WIDTH+1];
            p[4]=src[c]; p[5]=src[c+PIXELS/4];
        }
    }
}

/* Use fixed, spatially distributed samples for reproducible host costs. */
static int train(const uint8_t *src,unsigned count,unsigned dim,uint8_t *book) {
    uint8_t points[TRAIN*24],labels[TRAIN];
    for(unsigned i=0;i<TRAIN;i++) {
        unsigned at=(i*count + ((i*1301u)%count))/TRAIN;
        memcpy(points+i*dim,src+at*dim,dim);
    }
    return vq_train_u8(points,TRAIN,dim,256,book,labels);
}

/* Host-only choice. Score 4 Y samples and one U,V pair per vector. */
static unsigned chroma_weight = 1;

static inline unsigned dist(const uint8_t *a,const uint8_t *b,unsigned n) {
    unsigned sum=0;
    for(unsigned j=0;j<n;j+=DIM) {
        for(unsigned k=0;k<4;k++) {
            int d=a[j+k]-b[j+k];
            sum+=d*d;
        }
        int u=a[j+4]-b[j+4], v=a[j+5]-b[j+5];
        sum+=chroma_weight*(u*u+v*v);
    }
    return sum;
}

static unsigned best(const uint8_t *p,const uint8_t *book,unsigned dim,
                     uint8_t *label) {
    unsigned error=~0u;
    for(unsigned j=0;j<256;j++) {
        unsigned d=dist(p,book+j*dim,dim);
        if(d<error) {
            *label=j;
            error=d;
            if(!d) break;
        }
    }
    return error;
}

static int picture(const uint8_t *src, uint8_t *dst, kvx_op *op, unsigned budget) {
    static uint8_t sample[CELLS][24], base[BASE_BYTES];
    static correction patches[CELLS];
    uint8_t micro[256*DIM], macro[256*24];
    gather(src,sample);
    if(train(&sample[0][0],CELLS*4,DIM,micro) ||
       train(&sample[0][0],CELLS,24,macro)) return -1;
    for(unsigned j=0;j<256;j++) {
        const uint8_t *m=micro+j*DIM;
        uint8_t *entry=base+j*8;
        for(unsigned k=0;k<4;k++) {
            entry[2*k]=m[4+(k>>1)];
            entry[2*k+1]=m[k];
        }
    }
    /* Refit against the colors the hardware can actually reproduce. */
    for(unsigned i=0;i<PATTERNS;i++) {
        best(macro+i*DIM,micro,DIM,base+BOOK+i);
        memcpy(macro+i*DIM,micro+base[BOOK+i]*DIM,DIM);
    }
    static kvx_texture fine_texture;
    memcpy(fine_texture.book,base,BOOK);
    unsigned count=0;
    for(unsigned i=0;i<CELLS;i++) {
        uint8_t *label=base+BOOK+PATTERNS+i;
        unsigned cost=best(sample[i],macro,24,label);
        correction *p=patches+count;
        unsigned fine=0;
        for(unsigned j=0;j<4;j++)
            fine+=best(sample[i]+j*DIM,micro,DIM,p->indices+j);
        unsigned slot=tile_slot(i/TILE)*TILE+i%TILE;
        memcpy(fine_texture.cells+slot,p->indices,4);
        if(fine<cost) {
            p->gain=cost-fine;
            p->at=i;
            ++count;
        }
    }
    /* Flat frames can use the full hardware map more cheaply than a
       second dictionary. Decode straight into the upload allocation. */
    int direct=LZ4_compress_HC((const char *)&fine_texture,(char *)dst,
                               DMA_BYTES,budget,LZ4HC_CLEVEL_DEFAULT);
    if(direct) {
        *op=(kvx_op){.kind=DIRECT,.base=direct,.size=direct};
        return 0;
    }
    int packed=LZ4_compress_HC((const char *)base,(char *)dst,BASE_BYTES,
                               BASE_BYTES-1,LZ4HC_CLEVEL_DEFAULT);
    op->kind=packed ? PACKED : VQ;
    op->base=packed ? (unsigned)packed : BASE_BYTES;
    if(!packed) memcpy(dst,base,BASE_BYTES);
    unsigned capacity=budget > op->base ? (budget-op->base)/6 : 0;
    if(count>capacity) {
        qsort(patches,count,sizeof(*patches),by_gain);
        count=capacity;
        qsort(patches,count,sizeof(*patches),by_position);
    }
    op->patches=count;
    op->size=op->base+count*6;
    for(unsigned i=0;i<count;i++) {
        uint8_t *p=dst+op->base+i*6;
        p[0]=(uint8_t)patches[i].at;
        p[1]=(uint8_t)(patches[i].at>>8);
        memcpy(p+2,patches[i].indices,4);
    }
    return 0;
}
