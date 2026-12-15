/* KallistiOS: optional asset encoder. Copyright (C) 2026 Joseph Black */
#include "vq.h"
#include "vq_metric.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MAX_DIM 64
#define MAX_POINTS 16777216u

typedef struct { size_t lo, hi; unsigned first, slots; } region;

/* Estimate the axis of greatest variance without storing a covariance
   matrix. Start on the coordinate with greatest measured variance. */
static size_t split(const uint8_t *p, unsigned d, uint32_t *order, region r,
                    uint8_t *book) {
    double mean[MAX_DIM]={0}, variance[MAX_DIM]={0}, axis[MAX_DIM]={0};
    size_t n = r.hi - r.lo;
    for(size_t i=r.lo; i<r.hi; ++i) {
        const uint8_t *v = p + order[i]*(size_t)d;
        for(unsigned j=0; j<d; ++j) {
            mean[j] += v[j];
            variance[j] += (unsigned)v[j]*v[j];
        }
    }
    unsigned pivot = 0;
    for(unsigned j=0; j<d; ++j) {
        mean[j] /= n;
        variance[j] -= mean[j]*mean[j]*n;
        if(variance[j] > variance[pivot]) pivot=j;
    }
    if(r.slots == 1 || variance[pivot] <= 0) {
        for(unsigned i=0; i<r.slots; ++i)
            for(unsigned j=0; j<d; ++j)
                book[(r.first+i)*d+j] = (uint8_t)(mean[j]+0.5);
        return r.lo;
    }
    axis[pivot]=1;
    for(unsigned pass=0; pass<6; ++pass) {
        double next[MAX_DIM]={0}, norm=0;
        for(size_t i=r.lo; i<r.hi; ++i) {
            const uint8_t *v=p+order[i]*(size_t)d;
            double dot=0;
            for(unsigned j=0; j<d; ++j) dot+=(v[j]-mean[j])*axis[j];
            for(unsigned j=0; j<d; ++j) next[j]+=(v[j]-mean[j])*dot;
        }
        for(unsigned j=0; j<d; ++j)
            if(fabs(next[j])>norm) norm=fabs(next[j]);
        if(!norm) break;
        for(unsigned j=0; j<d; ++j) axis[j]=next[j]/norm;
    }
    size_t mid=r.lo;
    for(size_t i=r.lo; i<r.hi; ++i) {
        const uint8_t *v=p+order[i]*(size_t)d;
        double dot=0;
        for(unsigned j=0; j<d; ++j) dot+=(v[j]-mean[j])*axis[j];
        if(dot<0) {
            uint32_t tmp=order[mid]; order[mid++]=order[i]; order[i]=tmp;
        }
    }
    return (mid==r.lo || mid==r.hi) ? r.lo+n/2 : mid;
}

/* A balanced split can strand unused slots on one side of a cluster.
   Preserve every vector when the complete dictionary fits. Stop as soon
   as a (k + 1)th distinct vector requires lossy training. */
static int exact_book(const uint8_t *p, size_t n, unsigned d, unsigned k,
                      uint8_t *book, uint8_t *indices) {
    uint16_t slots[512] = {0};
    unsigned used = 0;

    for(size_t i = 0; i < n; ++i) {
        const uint8_t *v = p + i*d;
        uint32_t hash = 2166136261u;
        for(unsigned j = 0; j < d; ++j)
            hash = (hash ^ v[j]) * 16777619u;

        unsigned slot = hash & 511u;
        while(slots[slot] && memcmp(book + (slots[slot]-1)*d, v, d))
            slot = (slot + 1) & 511u;
        if(!slots[slot]) {
            if(used == k)
                return 0;
            memcpy(book + used*d, v, d);
            slots[slot] = ++used;
        }
        indices[i] = (uint8_t)(slots[slot]-1);
    }
    for(unsigned c = used; c < k; ++c)
        memcpy(book + c*d, book, d);
    return 1;
}

int vq_train_u8(const uint8_t *p, size_t n, unsigned d, unsigned k,
                uint8_t *book, uint8_t *indices) {
    if(!p || !book || !indices || !n || n>MAX_POINTS ||
       !d || d>MAX_DIM || !k || k>256) return -1;
    if(exact_book(p,n,d,k,book,indices)) return 0;
    uint32_t *order=malloc(n*sizeof(*order));
    uint32_t *sums=calloc((size_t)k*d,sizeof(*sums));
    if(!order || !sums) { free(order); free(sums); return -1; }
    for(size_t i=0; i<n; ++i) order[i]=(uint32_t)i;
    region todo[10]={{0,n,0,k}}; /* balanced split of <=256 slot budgets */
    unsigned pending=1;
    while(pending) {
        region r=todo[--pending];
        size_t mid=split(p,d,order,r,book);
        if(mid==r.lo) continue;
        unsigned left=r.slots/2;
        todo[pending++]=(region){mid,r.hi,r.first+left,r.slots-left};
        todo[pending++]=(region){r.lo,mid,r.first,left};
    }
    free(order);
    /* Assign against rounded, representable centers. Each replacement
       minimizes squared error on its current cluster; keep empty centers. */
    for(unsigned pass=0; pass<5; ++pass) {
        uint32_t hits[256]={0};
        memset(sums,0,(size_t)k*d*sizeof(*sums));
        for(size_t i=0; i<n; ++i) {
            const uint8_t *v=p+i*d;
            unsigned winner=0, best=~0u;
            for(unsigned c=0; c<k; ++c) {
                unsigned error=0;
                for(unsigned j=0; j<d; ++j) {
                    int diff=(int)v[j]-book[c*d+j];
                    error+=(unsigned)(diff*diff);
                }
                if(error<best) { best=error; winner=c; }
                if(!best) break;
            }
            indices[i]=(uint8_t)winner; ++hits[winner];
            for(unsigned j=0; j<d; ++j) sums[winner*d+j]+=v[j];
        }
        if(pass==4) break;
        int changed=0;
        for(unsigned c=0; c<k; ++c) if(hits[c])
            for(unsigned j=0; j<d; ++j) {
                unsigned ix=c*d+j;
                uint8_t v=(uint8_t)((sums[ix]+hits[c]/2)/hits[c]);
                changed |= book[ix]!=v; book[ix]=v;
            }
        if(!changed) break;
    }
    free(sums);
    return 0;
}

static int partition_votes(uint8_t *book,unsigned bytes,unsigned k,unsigned base,
                           uint8_t *indices,size_t n,uint32_t (*votes)[256],
                           int mixed,uint16_t counts[256]) {
    uint8_t *sorted=malloc(k*bytes);
    if(!sorted) return -1;
    /* Bin 256 is internal: these slots follow live group 255, but are
       counted as part of its public range. Preserve order within each bin. */
    uint16_t bucket[256], next[257]={0};
    uint8_t remap[256];
    for(unsigned c=0;c<k;++c) {
        unsigned used=0, best=0;
        for(unsigned g=0;g<256;++g) if(votes[c][g]) {
            ++used;
            if(votes[c][g]>votes[c][best]) best=g;
        }
        bucket[c]=!used ? 256 : (mixed && used>1 ? 255 : best);
        ++next[bucket[c]];
    }
    memcpy(counts,next,256*sizeof(*counts));
    counts[255]+=next[256];
    unsigned end=0;
    for(unsigned g=0;g<=256;++g) {
        unsigned size=next[g];
        next[g]=end;
        end+=size;
    }
    for(unsigned c=0;c<k;++c) {
        unsigned dest=next[bucket[c]]++;
        memcpy(sorted+dest*bytes,book+c*bytes,bytes);
        remap[c]=(uint8_t)(base+dest);
    }
    for(size_t i=0;i<n;++i) indices[i]=remap[indices[i]-base];
    memcpy(book,sorted,k*bytes);
    free(sorted);
    return 0;
}

int vq_partition(uint8_t *book,unsigned bytes,unsigned k,unsigned base,
                 uint8_t *indices,size_t n,const uint8_t *groups,
                 unsigned texels,int mixed,uint16_t counts[256]) {
    if(!book || !indices || !groups || !counts || !k || k>256 ||
       base>256-k || !bytes || bytes>64 || !texels || texels>16 ||
       !n || n>MAX_POINTS || (mixed!=0 && mixed!=1)) return -1;
    for(size_t i=0; i<n; ++i)
        if((unsigned)indices[i]<base || (unsigned)indices[i]>=base+k) return -1;
    uint32_t (*votes)[256]=calloc(k,sizeof(*votes));
    if(!votes) return -1;
    for(size_t i=0; i<n; ++i)
        for(unsigned t=0;t<texels;++t)
            ++votes[indices[i]-base][groups[i*texels+t]];
    int result=partition_votes(book,bytes,k,base,indices,n,votes,mixed,counts);
    free(votes);
    return result;
}

static uint8_t block_group(const uint8_t g[4], int mixed) {
    if(mixed) return (g[0]==g[1] && g[0]==g[2] && g[0]==g[3]) ? g[0] : 255;
    unsigned best=0, top=255;
    for(unsigned i=0;i<4;++i) {
        unsigned freq=0;
        for(unsigned j=0;j<4;++j) freq+=g[i]==g[j];
        if(freq>best || (freq==best && g[i]<top)) { best=freq; top=g[i]; }
    }
    return (uint8_t)top;
}

static unsigned grouped_error(const uint8_t *v, unsigned g,
                              const uint8_t *center, unsigned mode,
                              vq_metric_t metric) {
    unsigned bound = metric & VQ_METRIC_WEIGHTED ? 44u : 12u;
    return vq_metric_error(v,center,3,3,metric) +
        (g!=mode ? bound*255u*255u+1 : 0);
}

int vq_train_grouped_metric(const uint8_t *rgb,const uint8_t *groups,size_t n,
                         unsigned k,unsigned base,int mixed,vq_metric_t metric,
                         uint8_t *book,uint8_t *indices,uint16_t counts[256]) {
    if(!rgb || !groups || !book || !indices || !counts || !n || n>MAX_POINTS ||
       !k || k>256 || base>256-k || (mixed!=0 && mixed!=1) ||
       (unsigned)metric>VQ_METRIC_WEIGHTED_FREQUENCY) return -1;
    uint32_t *best=malloc(n*sizeof(*best));
    uint8_t *label=malloc(n), *center=malloc(k*12), *mode=malloc(k), *tag=malloc(n);
    uint32_t (*votes)[256]=calloc(k,sizeof(*votes));
    uint32_t (*sum)[12]=calloc(k,sizeof(*sum));
    int result=-1;
    if(!best || !label || !center || !mode || !votes || !sum || !tag) goto done;
    for(size_t i=0;i<n;++i) tag[i]=block_group(groups+i*4,mixed);
    memset(best,0xff,n*sizeof(*best));
    size_t seed=0;
    for(unsigned c=0;c<k;++c) {
        memcpy(center+c*12,rgb+seed*12,12);
        mode[c]=tag[seed];
        unsigned largest=0;
        for(size_t i=0;i<n;++i) {
            unsigned e=grouped_error(rgb+i*12,tag[i],center+c*12,mode[c],metric);
            if(e<best[i]) best[i]=e;
            if(best[i]>largest) { largest=best[i]; seed=i; }
        }
    }
    for(unsigned pass=0;pass<5;++pass) {
        uint32_t hits[256]={0};
        memset(votes,0,k*sizeof(*votes)); memset(sum,0,k*sizeof(*sum));
        for(size_t i=0;i<n;++i) {
            unsigned win=0, dist=~0u;
            for(unsigned c=0;c<k;++c) {
                unsigned e=grouped_error(rgb+i*12,tag[i],center+c*12,mode[c],metric);
                if(e<dist) { dist=e; win=c; }
                if(!e) break;
            }
            label[i]=(uint8_t)(win+base); ++hits[win];
            for(unsigned j=0;j<12;++j) sum[win][j]+=rgb[i*12+j];
            ++votes[win][tag[i]];
        }
        if(pass==4) break;
        int changed=0;
        for(unsigned c=0;c<k;++c) if(hits[c]) {
            for(unsigned j=0;j<12;++j) {
                uint8_t v=(uint8_t)((sum[c][j]+hits[c]/2)/hits[c]);
                changed|=v!=center[c*12+j]; center[c*12+j]=v;
            }
            unsigned top=0;
            for(unsigned g=1;g<256;++g)
                if(votes[c][g]>votes[c][top]) top=g;
            changed|=top!=mode[c]; mode[c]=(uint8_t)top;
        }
        if(!changed) break;
    }
    /* The last assignment pass already counted these exact labels. */
    result=partition_votes(center,12,k,base,label,n,votes,mixed,counts);
    if(!result) { memcpy(book,center,k*12); memcpy(indices,label,n); }
done:
    free(best); free(label); free(center); free(mode); free(votes); free(sum); free(tag);
    return result;
}

int vq_train_grouped_rgb(const uint8_t *rgb,const uint8_t *groups,size_t n,
                         unsigned k,unsigned base,int mixed,
                         uint8_t *book,uint8_t *indices,uint16_t counts[256]) {
    return vq_train_grouped_metric(rgb,groups,n,k,base,mixed,VQ_METRIC_DEFAULT,
                                   book,indices,counts);
}
