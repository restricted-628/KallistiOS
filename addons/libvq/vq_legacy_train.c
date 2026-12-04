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

/* Thresholded symmetric Jacobi rotations. The matrix and eigenvector
 * state use binary32, with widened intermediates across each rotation. */
static void rotate_pair(float *a, float *b, double s, double tau) {
    double x=*a,y=*b;
    *a=(float)(x-s*(y+x*tau));
    *b=(float)(y+s*(x-y*tau));
}

static void principal_axis(double a[16][16], unsigned dim, double axis[16]) {
    float m[16][16], v[16][16]={{0}}, base[16], eigen[16], delta[16]={0};
    for (unsigned i=0;i<dim;++i) {
        for (unsigned j=0;j<dim;++j) m[i][j]=(float)a[i][j];
        v[i][i]=1.f;
        base[i]=eigen[i]=m[i][i];
    }
    for (unsigned sweep=1;sweep<=50;++sweep) {
        double off=0.;
        for (unsigned i=0;i<dim;++i)
            for (unsigned j=i+1;j<dim;++j) off+=fabsf(m[i][j]);
        if ((float)off==0.f) break;
        float threshold=sweep<=3?(float)((float)off*.2f/(dim*dim)):0.f;
        for (unsigned i=0;i<dim;++i) for (unsigned j=i+1;j<dim;++j) {
            float cross=m[i][j];
            double amount=(float)(100.*fabsf(cross));
            double ei=fabsf(eigen[i]),ej=fabsf(eigen[j]);
            if (sweep>4 && ei+amount==ei && ej+amount==ej) {
                m[i][j]=0.f;
                continue;
            }
            if (fabsf(cross)<=threshold) continue;
            double gap=(double)eigen[j]-eigen[i];
            float tangent;
            if (fabs(gap)+amount==fabs(gap))
                tangent=(float)(cross/(double)(float)gap);
            else {
                double slope=.5*(float)gap/cross;
                tangent=(float)copysign(1./(fabs(slope)+sqrt(1.+slope*slope)),slope);
            }
            double cosine=1./sqrt(1.+(double)tangent*tangent);
            float sine=(float)(tangent*cosine);
            float tau=(float)(sine/(1.+cosine));
            double shift=(double)tangent*cross;
            delta[i]=(float)(delta[i]-shift); delta[j]=(float)(delta[j]+shift);
            eigen[i]=(float)(eigen[i]-shift); eigen[j]=(float)(eigen[j]+shift);
            m[i][j]=0.f;
            for (unsigned k=0;k<i;++k) rotate_pair(&m[k][i],&m[k][j],sine,tau);
            for (unsigned k=i+1;k<j;++k) rotate_pair(&m[i][k],&m[k][j],sine,tau);
            for (unsigned k=j+1;k<dim;++k) rotate_pair(&m[i][k],&m[j][k],sine,tau);
            for (unsigned k=0;k<dim;++k) rotate_pair(&v[k][i],&v[k][j],sine,tau);
        }
        for (unsigned i=0;i<dim;++i) {
            base[i]+=delta[i];
            eigen[i]=base[i];
            delta[i]=0.f;
        }
    }
    unsigned best=0;
    for (unsigned i=1;i<dim;++i)
        if (eigen[i]>eigen[best]) best=i;
    for (unsigned i=0;i<dim;++i) axis[i]=v[i][best];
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
            cov[j][c]=cov[c][j]=(float)(cov[c][j]-all[c]*all[j]/population);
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
        double l2=0.,r2=0., point_ss=0.;
        for (unsigned j=0;j<dim;++j) {
            left[j]+=(double)v[j]*weight;
            point_ss+=(double)v[j]*v[j];
            l2+=left[j]*left[j];
            double r=all[j]-left[j];
            r2+=r*r;
        }
        /* The partition fit stores each vector's squared norm at
         * binary32 precision before moving it between the regions. */
        left_ss+=(double)(float)point_ss*weight;
        double l=fmax(0.,left_ss-l2/left_pop);
        double r=fmax(0.,ss-left_ss-r2/(population-left_pop));
        if (l+r<best_error) {
            best=cut; best_error=l+r;
            errors[0]=(float)l; errors[1]=(float)r;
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

static uint8_t block_group(const uint8_t v[16], vq_groups_t groups) {
    unsigned most=0;
    uint8_t winner=255;
    for (unsigned i=0;i<4;++i) {
        uint8_t id=v[4*i+3];
        unsigned hits=0;
        for (unsigned j=0;j<4;++j)
            hits+=v[4*j+3]==id;
        if (hits==4) return id;
        if (groups==VQ_GROUP_MIXED) return 255;
        if (hits>most || (hits==most && id<winner)) { most=hits; winner=id; }
    }
    return winner;
}

static void order_groups(uint8_t *book, uint8_t *indices, size_t n, unsigned k,
                         const uint8_t group[256], uint16_t counts[256]) {
    unsigned next[256]={0};
    uint8_t copy[256*16], remap[256];
    memset(counts,0,256*sizeof(*counts));
    for (unsigned i=0;i<k;++i) ++counts[group[i]];
    for (unsigned i=1;i<256;++i) next[i]=next[i-1]+counts[i-1];
    for (unsigned i=0;i<k;++i) {
        unsigned dst=next[group[i]]++;
        remap[i]=(uint8_t)dst;
        memcpy(copy+16*dst,book+16*i,16);
    }
    memcpy(book,copy,16*k);
    for (size_t i=0;i<n;++i) indices[i]=remap[indices[i]];
}

typedef struct {
    int child[2], plane[16], cutoff;
    unsigned code;
} search_node_t;
typedef struct { unsigned code, distance; } neighbor_t;

static void prepare_search(search_node_t *nodes, int id,
                            const uint8_t *book, uint8_t center[16]) {
    search_node_t *node=nodes+id;
    if (node->child[0]<0) {
        memcpy(center,book+16*node->code,16);
        return;
    }
    uint8_t l[16],r[16];
    prepare_search(nodes,node->child[0],book,l);
    prepare_search(nodes,node->child[1],book,r);
    int sum=0;
    bool different=false;
    for (unsigned i=0;i<16;++i) {
        node->plane[i]=(int)l[i]-r[i];
        sum+=node->plane[i]*(l[i]+r[i]);
        different|=l[i]!=r[i];
        center[i]=(l[i]+r[i]+1)/2;
    }
    node->cutoff=sum/2;
    if (different) {
        int old=node->child[0]; node->child[0]=node->child[1]; node->child[1]=old;
    }
}

static unsigned vector_sse(const uint8_t *a, const uint8_t *b, unsigned n) {
    unsigned sum=0;
    for (unsigned i=0;i<n;++i) {
        int d=(int)a[i]-b[i]; sum+=d*d;
    }
    return sum;
}

static int compare_neighbors(const void *a, const void *b) {
    const neighbor_t *l=a,*r=b;
    if (l->distance!=r->distance)
        return l->distance<r->distance?-1:1;
    return (int)l->code-(int)r->code;
}

static unsigned search_book(const search_node_t *node, const uint8_t *sample,
                            const uint8_t *book, const neighbor_t *links,
                            unsigned count, unsigned *distance) {
    const search_node_t *tree=node;
    while (node->child[0]>=0) {
        int dot=0;
        for (unsigned i=0;i<16;++i) dot+=node->plane[i]*sample[i];
        node=tree+node->child[dot>node->cutoff];
    }
    unsigned winner=node->code;
    unsigned best=vector_sse(sample,book+16*winner,16);
    bool seen[256]={0};
    seen[winner]=true;
    unsigned j=0;
    while (j+1<count) {
        const neighbor_t edge=links[winner*(count-1)+j];
        /* The legacy search starts in the partition tree, then uses
         * the squared triangle bound with the group surcharge in the
         * neighbor ordering only. The sample error is unsurcharged. */
        if (4*best<=edge.distance)
            break;
        if (seen[edge.code]) { ++j; continue; }
        seen[edge.code]=true;
        unsigned score=vector_sse(sample,book+16*edge.code,16);
        if (score<best) {
            winner=edge.code; best=score; j=0;
        } else {
            ++j;
        }
    }
    *distance=best;
    return winner;
}

static int train_chain(const uint8_t *points, unsigned w, unsigned h,
                          unsigned levels, unsigned entries, vq_format_t format,
                          vq_metric_t metric, unsigned dither, uint8_t *book, uint8_t *indices,
                          vq_legacy_stats_t *stats, vq_groups_t groups, uint16_t *group_counts) {
    if (!points || !book || !indices || !w || !h || w>1024 || h>1024 || !entries ||
        entries>256 || (unsigned)format>VQ_YUV422 ||
        (unsigned)metric>VQ_METRIC_WEIGHTED_FREQUENCY || dither>2 ||
        (unsigned)groups>VQ_GROUP_MIXED || (groups && !group_counts) || !levels || levels>11 ||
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
    const unsigned colors=yuv?8:format==VQ_RGB565?12:16;
    const unsigned dim=groups?(yuv?12:16):colors;
    float *features=malloc(n*16*sizeof(*features));
    projection_t *order=malloc(n*sizeof(*order));
    uint16_t *weights=malloc(n*sizeof(*weights));
    uint32_t (*sums)[16]=calloc(entries,sizeof(*sums));
    row_error_t *rows=dither?calloc(2*(w+1),sizeof(*rows)):NULL;
    bool transform=yuv || groups || format==VQ_RGB565;
    uint8_t *converted=transform?malloc(nfit*16):NULL;
    if (!features || !order || !sums || !weights || (dither && !rows) ||
        (transform && !converted)) {
        free(features); free(order); free(sums); free(weights); free(rows); free(converted);
        return -ENOMEM;
    }
    /* The first two levels have unit weight; the smaller maps double
     * successively for partition statistics only. */
    for (size_t at=0,l=0;l<levels;++l)
        for (size_t j=0;j<counts[l];++j) weights[at++]=l?1u<<(l-1):1u;
    const uint8_t *fit_points=transform?converted:points;
    for (size_t i=0;i<nfit;++i) {
        order[i]=(projection_t){.id=i};
        const uint8_t *p=points+16*i;
        if (transform) {
            uint8_t *v=converted+16*i;
            memcpy(v,p,16);
            uint8_t g=groups?block_group(p,groups):255;
            for (unsigned t=0;t<4;++t) v[4*t+3]=g;
            if (yuv) {
                legacy_yuv422(v);
                vq_legacy_metric_coordinates(v,metric & VQ_METRIC_FREQUENCY,features+16*i);
                for (unsigned t=0;t<4;++t)
                    features[16*i+4+t]=v[4*t+1]*(metric & VQ_METRIC_WEIGHTED?.75f:1.f);
            } else {
                vq_legacy_metric_coordinates(v,metric,features+16*i);
            }
            if (groups)
                for (unsigned t=0;t<4;++t) features[16*i+dim-4+t]=256.f*g;
        } else
            vq_legacy_metric_coordinates(p,metric,features+16*i);
    }
    partition_t region[256]={{0,nfit,1.}};
    search_node_t tree[511]={{.child={-1,-1}}};
    unsigned pnode[256]={0};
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
        unsigned left=2*active-1, right=2*active;
        search_node_t *node=tree+pnode[r];
        node->child[0]=right; node->child[1]=left;
        tree[left]=(search_node_t){.child={-1,-1},.code=r};
        tree[right]=(search_node_t){.child={-1,-1},.code=active};
        pnode[r]=left; pnode[active]=right;
    }
    memset(book,0,16*entries);
    uint8_t group_id[256]={0};
    for (unsigned c=0;c<active;++c) {
        partition_t r=region[c];
        uint32_t sum[16]={0};
        for (size_t i=r.start;i<r.start+r.n;++i)
            for (unsigned j=0;j<16;++j) sum[j]+=fit_points[16*order[i].id+j];
        quantize(sum,r.n,format,book+16*c);
        if (groups) {
            uint8_t g=fit_points[16*order[r.start].id+3];
            group_id[c]=g;
            for (unsigned t=0;t<4;++t) book[16*c+4*t+3]=g;
        }
    }
    /* One assignment against packed representatives, then update them.
     * Labels still name the clusters whose samples supplied the update. */
    unsigned hits[256]={0};
    unsigned channels=groups?4:colors/4;
    neighbor_t *neighbors=malloc(active*active*sizeof(*neighbors));
    if (!neighbors) {
        free(sums); free(order); free(features); free(weights); free(rows); free(converted);
        return -ENOMEM;
    }
    uint8_t center[16];
    prepare_search(tree,0,book,center);
    for (unsigned i=0;i<active;++i) {
        neighbor_t *row=neighbors+i*(active-1);
        unsigned at=0;
        for (unsigned j=0;j<active;++j)
            if (j!=i) {
                unsigned sse=vector_sse(book+16*i,book+16*j,16);
                row[at++]=(neighbor_t){j,sse+(group_id[i]!=group_id[j]?0x40000u:0u)};
            }
        qsort(row,active-1,sizeof(*row),compare_neighbors);
    }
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
                    for (unsigned c=0;c<(yuv?1u:groups?3u:channels);++c) {
                        sample[c]=clip(sample[c]+from_left[0][c]+above[x].left[c],0,255);
                        sample[4+c]=clip(sample[4+c]+above[x].right[c],0,255);
                        sample[8+c]=clip(sample[8+c]+from_left[1][c],0,255);
                    }
                unsigned best=~0u, winner=0, fit_error=0;
                if (!tail)
                    winner=search_book(tree,sample,book,neighbors,active,&fit_error);
                else {
                    for (unsigned c=0;c<active;++c) {
                        unsigned error=0;
                        for (unsigned t=0;t<(tail?1u:4u);++t)
                            for (unsigned k=0;k<(tail?4u:channels);++k) {
                                unsigned j=t*4+k;
                                int d=(int)sample[j]-book[c*16+j];
                                error+=d*d;
                            }
                        unsigned score=error+(groups && sample[3]!=group_id[c]?0x40000u:0u);
                        if (score<best) {
                            best=score; winner=c; fit_error=error;
                        }
                    }
                }
                indices[i]=winner; ++hits[winner];
                if (!tail) assignment_error+=(float)fit_error;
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
    free(neighbors);
    int rc=0;
    if (groups)
        order_groups(book,indices,nfit,active,group_id,group_counts);
    else
        rc=order_book(book,indices,w,h,levels-reserved,nfit,active);
    if (!rc && stats)
        *stats=(vq_legacy_stats_t){.used_entries=active+reserved,
            .fit_rms=sqrt((double)assignment_error/(4*(yuv || groups?3u:channels)*nfit))};
    return rc;
}

int vq_train_legacy_chain(const uint8_t *points, unsigned w, unsigned h,
                          unsigned levels, unsigned entries, vq_format_t format,
                          vq_metric_t metric, unsigned dither, uint8_t *book,
                          uint8_t *indices, vq_legacy_stats_t *stats) {
    return train_chain(points,w,h,levels,entries,format,metric,dither,book,indices,
                       stats,VQ_GROUP_NONE,NULL);
}

int vq_train_legacy_grouped_chain(const uint8_t *points, unsigned w, unsigned h,
                                  unsigned levels, unsigned entries, vq_format_t format,
                                  vq_metric_t metric, unsigned dither, uint8_t *book,
                                  uint8_t *indices, vq_legacy_stats_t *stats,
                                  vq_groups_t groups, uint16_t counts[256]) {
    return train_chain(points,w,h,levels,entries,format,metric,dither,book,indices,
                       stats,groups,counts);
}

int vq_train_legacy_rgba(const uint8_t *points, unsigned w, unsigned h, unsigned entries,
                         vq_format_t format, vq_metric_t metric,
                         uint8_t *book, uint8_t *indices, vq_legacy_stats_t *stats) {
    return vq_train_legacy_chain(points,w,h,1,entries,format,metric,0,book,indices,stats);
}
