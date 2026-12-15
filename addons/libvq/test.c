#include "vq.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint8_t p[128*64], book[256*64], idx[128];
    for(unsigned i=0;i<128;++i)
        for(unsigned j=0;j<64;++j)
            p[i*64+j]=(uint8_t)(((i%4)*61+j*7)%256);
    assert(!vq_train_u8(p,128,64,4,book,idx));
    for(unsigned i=0;i<128;++i)
        assert(!memcmp(book+idx[i]*64,p+i*64,64));
    /* Three close vectors and an outlier used to consume only three
       slots. Exercise both paletted VQ vector widths and repeated input. */
    for(unsigned d=32; d<=64; d*=2) {
        memset(p,0,sizeof p);
        for(unsigned i=0;i<128;++i)
            p[i*d+d-1]=(uint8_t[]){0,1,2,255}[i%4];
        assert(!vq_train_u8(p,128,d,4,book,idx));
        for(unsigned i=0;i<128;++i)
            assert(idx[i]<4 && !memcmp(p+i*d,book+idx[i]*d,d));
    }
    for(unsigned i=0;i<256;++i) p[i]=(uint8_t)i;
    uint8_t labels[256];
    assert(!vq_train_u8(p,256,1,256,book,labels));
    for(unsigned i=0;i<256;++i) assert(book[labels[i]]==i);
    memset(p,255,sizeof p);
    assert(!vq_train_u8(p,1,64,256,book,idx));
    for(unsigned j=0;j<sizeof book;++j) assert(book[j]==255);
    assert(vq_train_u8(p,128,65,4,book,idx)==-1);
    uint16_t counts[256]={0};
    const uint8_t groups[]={8,8,8,8,2,2,2,2};
    /* Same RGB: the two codes exist solely due to group-aware training. */
    assert(!vq_train_grouped_rgb(p,groups,2,2,254,1,book,idx,counts));
    assert(counts[2]==1 && counts[8]==1 && idx[0]==255 && idx[1]==254);
    for(unsigned j=0;j<24;++j) assert(book[j]==255);
    const uint8_t ties[]={8,2,8,2,2,8,2,8};
    assert(!vq_train_grouped_rgb(p,ties,2,1,255,0,book,idx,counts));
    assert(counts[2]==1 && idx[0]==255 && idx[1]==255);
    assert(!vq_train_grouped_rgb(p,ties,2,1,255,1,book,idx,counts));
    assert(counts[255]==1 && idx[0]==255 && idx[1]==255);
    uint8_t records[]={11,22}, ids[]={254,255}, g[]={8,2,8,2,1,1,1,1};
    assert(!vq_partition(records,1,2,254,ids,2,g,4,0,counts));
    assert(counts[1]==1 && counts[2]==1 && ids[0]==255 && ids[1]==254);
    assert(records[ids[0]-254]==11 && records[ids[1]-254]==22);
    assert(!vq_partition(records,1,2,254,ids,2,g,4,1,counts));
    assert(counts[255]==1 && counts[1]==1);
    ids[0]=253;
    assert(vq_partition(records,1,2,254,ids,2,g,4,1,counts)==-1);
    assert(ids[0]==253 && counts[255]==1 && records[0]==22);
    /* Empty slots sort after all live slots, even live mixed/group-255
       entries. Both live and empty ties retain their original order. */
    uint8_t order[]={11,22,33,44,55}, used[]={252,255,253};
    const uint8_t tags[]={255,255,1};
    assert(!vq_partition(order,1,5,251,used,3,tags,1,1,counts));
    assert(!memcmp(order,(uint8_t[]){33,22,55,11,44},5));
    assert(!memcmp(used,(uint8_t[]){252,253,251},3));
    assert(counts[1]==1 && counts[255]==4);
    /* 256 entries in one range must not wrap a byte-sized count. */
    uint8_t all[256]={0}, last=255;
    all[255]=42;
    assert(!vq_partition(all,1,256,0,&last,1,tags,1,0,counts));
    assert(last==0 && all[0]==42 && counts[255]==256);
    /* End-to-end grouped RGB, including live group 255, duplicate input
       and spare slots. Verify reconstruction, not just the histogram. */
    uint8_t rgb[48], per_texel[]={8,8,8,8,1,8,1,8,1,1,1,1,8,8,8,8};
    for(unsigned i=0;i<48;++i)
        rgb[i]=(uint8_t)((i/12%3)*64+i%12);
    assert(!vq_train_grouped_rgb(rgb,per_texel,4,5,251,1,book,idx,counts));
    assert(counts[1]==1 && counts[8]==1 && counts[255]==3);
    assert(!memcmp(idx,(uint8_t[]){252,253,251,252},4));
    for(unsigned i=0;i<4;++i)
        assert(!memcmp(book+12*(idx[i]-251),rgb+12*i,12));
    puts("libVQ host tests passed");
}
