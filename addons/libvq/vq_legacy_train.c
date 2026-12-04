/* Experimental direct-color trainer: covariance splits and one Lloyd pass. */
#include "vq_encode.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t id; float key; } projection_t;
typedef struct { size_t start, n; double error; } partition_t;

static void sort_projection(projection_t *p, size_t n) {
    /* Observed legacy ordering: negative keys precede positive keys but
     * run toward larger magnitudes. Negative insertion also leaves the
     * origin anchored. Both affect where the cut is evaluated. */
    size_t gap=1;
    while (gap<=n/9) gap=gap*3+1;
    for (;gap;gap/=3) {
        for (size_t i=gap;i<n;++i) {
            projection_t v=p[i];
            size_t j=i;
            while (j>=gap) {
                float prev=p[j-gap].key;
                bool move=signbit(v.key) ?
                    j!=gap && (!signbit(prev) || prev<v.key) : prev>v.key;
                if (!move)
                    break;
                p[j]=p[j-gap];
                j-=gap;
            }
            p[j]=v;
        }
    }
}

/* Symmetric cyclic Jacobi diagonalization of a small covariance matrix. */
static void principal_axis(double a[16][16], unsigned dim, double axis[16]) {
    double v[16][16] = {{0}};
    for (unsigned i=0; i<dim; ++i)
        v[i][i]=1.;
    for (unsigned pass=0; pass<16; ++pass) {
        bool changed=false;
        for (unsigned i=0;i<dim;++i) for (unsigned j=i+1;j<dim;++j) {
            double cross=a[i][j];
            if (fabs(cross)<=1.e-12*(fabs(a[i][i])+fabs(a[j][j])+1.))
                continue;
            double slope=(a[j][j]-a[i][i])/(2.*cross);
            double t=copysign(1./(fabs(slope)+hypot(slope,1.)),slope);
            double c=1./hypot(t,1.),s=t*c;
            a[i][i]-=t*cross; a[j][j]+=t*cross;
            a[i][j]=a[j][i]=0.;
            for (unsigned m=0;m<dim;++m) {
                if (m!=i && m!=j) {
                    double u=a[m][i],w=a[m][j];
                    a[m][i]=a[i][m]=c*u-s*w;
                    a[m][j]=a[j][m]=s*u+c*w;
                }
                double u=v[m][i],w=v[m][j];
                v[m][i]=c*u-s*w; v[m][j]=s*u+c*w;
            }
            changed=true;
        }
        if (!changed)
            break;
    }
    unsigned best=0;
    for (unsigned i=1;i<dim;++i)
        if (a[i][i]>a[best][best]) best=i;
    for (unsigned i=0;i<dim;++i)
        axis[i]=v[i][best];
}

static size_t split(const float *features, const uint16_t *weights,
                    projection_t *p, size_t n, unsigned dim, double errors[2]) {
    double all[16]={0}, cov[16][16]={{0}}, axis[16], ss=0.;
    unsigned population=0;
    for (size_t i=0;i<n;++i) {
        const float *v=features+16*p[i].id;
        unsigned weight=weights[p[i].id];
        population+=weight;
        for (unsigned c=0;c<dim;++c) {
            all[c]+=(double)v[c]*weight;
            ss+=(double)v[c]*v[c]*weight;
            for (unsigned j=c;j<dim;++j)
                cov[c][j]+=(double)v[c]*v[j]*weight;
        }
    }
    for (unsigned c=0;c<dim;++c)
        for (unsigned j=c;j<dim;++j)
            cov[j][c]=cov[c][j]=cov[c][j]-all[c]*all[j]/population;
    principal_axis(cov,dim,axis);
    for (size_t i=0;i<n;++i) {
        const float *v=features+16*p[i].id;
        double dot=0.;
        for (unsigned j=0;j<dim;++j) dot+=(double)v[j]*(float)axis[j];
        p[i].key=(float)dot;
    }
    sort_projection(p,n);
    size_t best=1;
    unsigned left_pop=0;
    double left[16]={0}, left_ss=0., best_error=HUGE_VAL;
    for (size_t cut=1;cut<n;++cut) {
        const float *v=features+16*p[cut-1].id;
        unsigned weight=weights[p[cut-1].id];
        left_pop+=weight;
        double l2=0.,r2=0.;
        for (unsigned j=0;j<dim;++j) {
            left[j]+=(double)v[j]*weight; left_ss+=(double)v[j]*v[j]*weight;
            l2+=left[j]*left[j];
            double r=all[j]-left[j];
            r2+=r*r;
        }
        double l=fmax(0.,left_ss-l2/left_pop);
        double r=fmax(0.,ss-left_ss-r2/(population-left_pop));
        if (l+r<best_error) {
            best=cut; best_error=l+r;
            errors[0]=l; errors[1]=r;
        }
    }
    return best;
}

static int order_book(uint8_t *book, uint8_t *indices, unsigned w,
                      unsigned h, unsigned levels, size_t n, unsigned k) {
    if (k<2) return 0;
    uint32_t (*edge)[256]=calloc(k,sizeof(*edge));
    if (!edge) return -ENOMEM;
    for (size_t at=0;levels;--levels) {
        const uint8_t *map=indices+at;
        for (unsigned y=1;y+1<h;++y) for (unsigned x=1;x+1<w;++x) {
            size_t i=(size_t)y*w+x;
            unsigned a=map[i];
            const unsigned next[]={map[i-1],map[i+1],map[i-w],map[i+w]};
            for(unsigned j=0;j<4;++j) if (next[j]!=a) {
                ++edge[a][next[j]];
                ++edge[next[j]][a];
            }
        }
        at+=(size_t)w*h;
        w=w>1?w/2:1; h=h>1?h/2:1;
    }
    unsigned a=0,b=1;
    for (unsigned i=0;i<k;++i) for(unsigned j=i+1;j<k;++j)
        if (edge[i][j]>edge[a][b]) {a=i;b=j;}
    uint8_t copy[256*16], remap[256];
    bool used[256]={0};
    used[a]=used[b]=true;
    remap[a]=0; remap[b]=1;
    memcpy(copy,book+16*a,16);
    memcpy(copy+16,book+16*b,16);
    for (unsigned i=2;i<k;++i) {
        unsigned winner=k, best=0;
        for (unsigned c=0;c<k;++c) if (!used[c]) {
            unsigned total=0;
            for (unsigned j=0;j<k;++j) if (used[j]) total+=edge[c][j];
            if (winner==k || total>best) { winner=c;best=total; }
        }
        used[winner]=true; remap[winner]=i;
        memcpy(copy+16*i,book+16*winner,16);
    }
    memcpy(book,copy,16*k);
    for (size_t i=0;i<n;++i) indices[i]=remap[indices[i]];
    free(edge);
    return 0;
}

typedef struct { int left[4], right[4]; } row_error_t;

static int clip(int v, int lo, int hi) {
    return v<lo?lo:v>hi?hi:v;
}

/* Convert a raster color vector into two independent YUV422 pairs.
 * Component 0 carries per-pixel luminance, component 1 shared
 * chroma (U on the left, V on the right). */
static void legacy_yuv422(uint8_t v[16]) {
    const double inv=1.f/187.f;
    for (unsigned at=0;at<16;at+=8) {
        uint8_t *left=v+at, *right=left+4;
        int r[2]={left[0],right[0]}, g[2]={left[1],right[1]}, b[2]={left[2],right[2]};
        float u[2], cr[2];
        for (unsigned i=0;i<2;++i) {
            u[i]=(float)(32*(3*b[i]-r[i]-2*g[i])*inv);
            cr[i]=(float)(16*(6*r[i]-5*g[i]-b[i])*inv);
        }
        left[1]=clip((int)(128.+.5*((double)u[0]+u[1])),0,255);
        right[1]=clip((int)(128.+.5*((double)cr[0]+cr[1])),0,255);
        for (unsigned i=0;i<2;++i) {
            v[at+4*i]=(uint8_t)((55*r[i]+110*g[i]+22*b[i])*inv+.5);
            v[at+4*i+2]=0;
            v[at+4*i+3]=255;
        }
    }
}

static void quantize(const uint32_t sums[16], unsigned n, vq_format_t format,
                     uint8_t out[16]) {
    if (format != VQ_YUV422) {
        vq_quantize_legacy_vector(sums,n,format,out);
        return;
    }
    const float inv=1.f/n;
    for (unsigned i=0;i<16;++i)
        out[i]=(uint8_t)((double)sums[i]*inv+.5);
}

static void diffuse(const uint8_t sample[16], const uint8_t center[16],
                    unsigned strength, int from_left[2][4],
                    row_error_t *down, row_error_t *diagonal) {
    for (unsigned c=0;c<4;++c) {
        int tr=clip(sample[4+c]-center[4+c],-16,16);
        int bl=clip(sample[8+c]-center[8+c],-16,16);
        int br=clip(sample[12+c]-center[12+c],-16,16);
        if (strength==1) { tr/=2; bl/=2; br/=2; }
        int across=3*tr/4, vertical=3*bl/4, corner=3*br/8;
        from_left[0][c]=across;
        from_left[1][c]=tr-across+corner;
        down->left[c]+=vertical;
        down->right[c]=bl-vertical+corner;
        diagonal->left[c]=br-2*corner;
    }
}

int vq_train_legacy_chain(const uint8_t *points, unsigned w, unsigned h,
                          unsigned levels, unsigned entries, vq_format_t format,
                          vq_metric_t metric, unsigned dither, uint8_t *book, uint8_t *indices,
                          vq_legacy_stats_t *stats) {
    if (!points || !book || !indices || !w || !h || w>1024 || h>1024 || !entries ||
        entries>256 || (unsigned)format>VQ_YUV422 ||
        (unsigned)metric>VQ_METRIC_WEIGHTED_FREQUENCY || dither>2 || !levels || levels>11 ||
        (levels>1 && (w!=h || w!=(1u<<(levels-2)))))
        return -EINVAL;
    size_t n=0, counts[11];
    for (unsigned l=0, bw=w, bh=h;l<levels;++l) {
        counts[l]=(size_t)bw*bh;
        n+=counts[l];
        bw=bw>1?bw/2:1; bh=bh>1?bh/2:1;
    }
    const bool yuv=format==VQ_YUV422, reserved=yuv && levels>1;
    if (reserved && entries<2)
        return -EINVAL;
    if (reserved)
        --entries;
    const size_t nfit=n-reserved;
    const unsigned dim=yuv?8:format==VQ_RGB565?12:16;
    float *features=malloc(n*16*sizeof(*features));
    projection_t *order=malloc(n*sizeof(*order));
    uint16_t *weights=malloc(n*sizeof(*weights));
    uint32_t (*sums)[16]=calloc(entries,sizeof(*sums));
    row_error_t *rows=dither?calloc(2*(w+1),sizeof(*rows)):NULL;
    uint8_t *converted=yuv?malloc(nfit*16):NULL;
    if (!features || !order || !sums || !weights || (dither && !rows) ||
        (yuv && !converted)) {
        free(features); free(order); free(sums); free(weights); free(rows); free(converted);
        return -ENOMEM;
    }
    /* The first two levels have unit weight; the smaller maps double
     * successively for partition statistics only. */
    for (size_t at=0,l=0;l<levels;++l)
        for (size_t j=0;j<counts[l];++j) weights[at++]=l?1u<<(l-1):1u;
    const uint8_t *fit_points=yuv?converted:points;
    for (size_t i=0;i<nfit;++i) {
        order[i]=(projection_t){.id=i};
        const uint8_t *p=points+16*i;
        if (yuv) {
            uint8_t *v=converted+16*i;
            memcpy(v,p,16);
            legacy_yuv422(v);
            vq_legacy_metric_coordinates(v,metric & VQ_METRIC_FREQUENCY,features+16*i);
            for (unsigned t=0;t<4;++t)
                features[16*i+4+t]=v[4*t+1]*(metric & VQ_METRIC_WEIGHTED?.75f:1.f);
        } else if (dim==12) {
            uint8_t opaque[16];
            memcpy(opaque,p,16);
            for (unsigned j=3;j<16;j+=4) opaque[j]=255;
            vq_legacy_metric_coordinates(opaque,metric,features+16*i);
        } else
            vq_legacy_metric_coordinates(p,metric,features+16*i);
    }
    partition_t region[256]={{0,nfit,1.}};
    unsigned active=1;
    for (;active<entries;++active) {
        unsigned r=0;
        while (r<active && region[r].n<2) ++r;
        if (r==active) break;
        for (unsigned i=r+1;i<active;++i)
            if (region[i].n>=2 && region[i].error>region[r].error) r=i;
        if (region[r].error==0.) break;
        double error[2];
        size_t cut=split(features,weights,order+region[r].start,region[r].n,dim,error);
        region[active]=(partition_t){region[r].start+cut,region[r].n-cut,error[1]};
        region[r].n=cut; region[r].error=error[0];
    }
    memset(book,0,16*entries);
    for (unsigned c=0;c<active;++c) {
        partition_t r=region[c];
        uint32_t sum[16]={0};
        for (size_t i=r.start;i<r.start+r.n;++i)
            for (unsigned j=0;j<16;++j) sum[j]+=fit_points[16*order[i].id+j];
        quantize(sum,r.n,format,book+16*c);
    }
    /* One assignment against packed representatives, then update them.
     * Labels still name the clusters whose samples supplied the update. */
    unsigned hits[256]={0};
    unsigned channels=dim/4;
    float assignment_error=0.f;
    size_t i=0;
    for (unsigned l=0,bw=w,bh=h;l<levels-reserved;++l) {
        /* This is the final one-block map of the fit. YUV has reserved
         * the RGB565 1x1, so the last map participating is its 2x2. */
        bool tail=levels>1 && l+1==levels-reserved;
        row_error_t *above=rows, *below=dither?rows+(w+1):NULL;
        if (dither) memset(above,0,(bw+1)*sizeof(*above));
        for (unsigned y=0;y<bh;++y) {
            int from_left[2][4]={{0}};
            if (dither) memset(below,0,(bw+1)*sizeof(*below));
            for (unsigned x=0;x<bw;++x,++i) {
                uint8_t sample[16];
                memcpy(sample,fit_points+16*i,sizeof(sample));
                if (dither && !tail)
                    for (unsigned c=0;c<(yuv?1u:channels);++c) {
                        sample[c]=clip(sample[c]+from_left[0][c]+above[x].left[c],0,255);
                        sample[4+c]=clip(sample[4+c]+above[x].right[c],0,255);
                        sample[8+c]=clip(sample[8+c]+from_left[1][c],0,255);
                    }
                unsigned best=~0u, winner=0;
                for (unsigned c=0;c<active;++c) {
                    unsigned error=0;
                    for (unsigned t=0;t<(tail?1u:4u);++t)
                        for (unsigned k=0;k<(tail?4u:channels);++k) {
                            unsigned j=t*4+k;
                            int d=(int)sample[j]-book[c*16+j];
                            error+=d*d;
                        }
                    if (error<best) { best=error; winner=c; }
                }
                indices[i]=winner; ++hits[winner];
                if (!tail) assignment_error+=(float)best;
                for (unsigned j=0;j<16;++j) sums[winner][j]+=sample[j];
                if (dither && !tail)
                    diffuse(sample,book+16*winner,dither,from_left,&below[x],&below[x+1]);
            }
            row_error_t *tmp=above; above=below; below=tmp;
        }
        bw=bw>1?bw/2:1; bh=bh>1?bh/2:1;
    }
    for (unsigned c=0;c<active;++c)
        if (hits[c])
            quantize(sums[c],hits[c],format,book+16*c);
    if (reserved) {
        uint32_t color[16];
        for (unsigned j=0;j<16;++j) color[j]=points[16*nfit+j];
        quantize(color,1,VQ_RGB565,book+16*entries);
        indices[nfit]=entries;
    }
    free(sums); free(order); free(features); free(weights); free(rows); free(converted);
    int rc=order_book(book,indices,w,h,levels-reserved,nfit,active);
    if (!rc && stats)
        *stats=(vq_legacy_stats_t){.used_entries=active+reserved,
            .fit_rms=sqrt((double)assignment_error/(4*(yuv?3u:channels)*nfit))};
    return rc;
}

int vq_train_legacy_rgba(const uint8_t *points, unsigned w, unsigned h, unsigned entries,
                         vq_format_t format, vq_metric_t metric,
                         uint8_t *book, uint8_t *indices, vq_legacy_stats_t *stats) {
    return vq_train_legacy_chain(points,w,h,1,entries,format,metric,0,book,indices,stats);
}
