#ifndef KOS_LIBVQ_MIP_FILTER_H
#define KOS_LIBVQ_MIP_FILTER_H
#include "pvr_texture_encoder.h"

/* src is a square 2n x 2n image, dst an n x n image, n >= 1. */
int vq_mip_reduce(pteMipGen method, stbir_edge edge, const pxlABGR8888 *src,
                  unsigned n, pxlABGR8888 *dst);
#endif
