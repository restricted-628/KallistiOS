#include <stdio.h>
#include <stddef.h>
#include <assert.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>

#include "vqcompress.h"
#include "pixel.h"
#include "stb_image_resize.h"
#include "pvr_texture.h"
#include "pvr_texture_encoder.h"
#include "mycommon.h"
#include "tddither.h"
#include "vq.h"
#include "vq_metric.h"
#include "mip_filter.h"

/* File input, previews, and process-level diagnostics are CLI concerns. */
static void log_encode(const PvrTexEncoder *pte, unsigned level,
                       const char *file, unsigned line, const char *format, ...) {
	if (pte->logger) {
		va_list args;
		va_start(args, format);
		pte->logger(level, file, line, format, args);
		va_end(args);
	}
}

#undef pteLog
#define pteLog(level, ...) log_encode(pte, level, __FILE__, __LINE__, __VA_ARGS__)

/*
	Returns the pixel format for a given mipmap level
	YUV can change depending on level and if the texture is twiddled, this function
	returns the correct format.

	Passing 1 for miplevel will can be used to get the format for any level that
	isn't the 1x1 level
*/
unsigned pteGetConvertFormat(PvrTexEncoder *pte, int miplevel) {
	assert(pte);

	unsigned format = pte->pixel_format;
	if (format == PT_YUV) {
		if (miplevel == 0 && pteHasMips(pte))
			return PT_RGB565;
		if (pte->raw_is_twiddled)
			return PT_YUV_TWID;
	}
	return format;
}

/* Compare packed hardware colors with the input to compression. Only
 * texel 3 of the first vector contributes to a mipmapped texture's error. */
int pteMeasureVqRms(PvrTexEncoder *pte, double *rms) {
	if (!pte || !rms || !pte->pvr_tex || !pte->pvr_tex32 || !pte->pvr_codebook ||
	    !pteIsCompressed(pte) || (unsigned)pte->hw_pixel_format > PT_YUV)
		return -EINVAL;
	bool mips = pteHasMips(pte);
	unsigned channels = pte->hw_pixel_format == PT_ARGB1555 ||
		pte->hw_pixel_format == PT_ARGB4444 ? 4u : 3u;
	size_t n = CalcTextureSize(pte->w, pte->h, pte->hw_pixel_format, mips, 1, 0);
	uint64_t sse = 0, samples = 0;
	for (size_t i = 0; i < n; ++i) {
		unsigned code = ((const uint8_t *)pte->pvr_tex)[i];
		const void *words = (const uint8_t *)pte->pvr_codebook + 8u * code;
		const uint8_t *src = (const uint8_t *)(pte->pvr_tex32 + 4 * i);
		pxlABGR8888 result[4];
		bool tail = mips && i == 0;
		ConvertFromFormatToBGRA8888(words, pteGetConvertFormat(pte, !tail),
		                            NULL, 2, 2, result);
		const uint8_t *dst = (const uint8_t *)result;
		for (unsigned t = tail ? 3u : 0u; t < 4; ++t)
			for (unsigned c = 0; c < channels; ++c) {
				int d = src[4 * t + c] - dst[4 * t + c];
				sse += d * d;
				++samples;
			}
	}
	*rms = sqrt((double)sse / samples);
	return 0;
}


void pteInit(PvrTexEncoder *pte) {
	assert(pte);

	memset(pte, 0, sizeof(*pte));
	pte->mip_cnt = 0;
	pte->rgb_gamma = 1.0;
	pte->alpha_gamma = 1.0;
	pte->codebook_size = 0;
	pte->resize = PTE_FIX_NONE;
	pte->mipresize = PTE_FIX_MIP_NONE;
	pte->pixel_format = PTE_AUTO;
	pte->auto_small_vq = false;
	pte->edge_method = 0;
	pte->mip_shift_correction = true;
}

void pteFree(PvrTexEncoder *pte) {
	assert(pte);
	SAFE_FREE(&pte->pvr_codebook);
	SAFE_FREE(&pte->palette);
	SAFE_FREE(&pte->final_preview);
	SAFE_FREE(&pte->pvr_tex);
	SAFE_FREE(&pte->pvr_tex32);
	for(int i = 0; i < PVR_MAX_MIPMAPS; i++) {
		SAFE_FREE(&pte->src_imgs[i].pixels);
		SAFE_FREE(&pte->raw_mips[i]);
		SAFE_FREE(&pte->pvr_mips[i]);
	}
}


void pteMakeSquare(PvrTexEncoder *pte) {
	assert(pte);

	unsigned smaller = MIN(pte->h, pte->w);
	unsigned larger = MAX(pte->h, pte->w);

	switch(pte->mipresize) {
	case PTE_FIX_MIP_NONE:
	case PTE_FIX_MIP_OPTIONAL:
		break;
	case PTE_FIX_MIP_MAX:
		pte->h = pte->w = MAX(pte->h, pte->w);
		break;
	case PTE_FIX_MIP_MIN:
		pte->h = pte->w = MIN(pte->h, pte->w);
		break;
	case PTE_FIX_MIP_NARROW_X2:
		pte->w = pte->h = MIN(smaller*2, larger);
		break;
	case PTE_FIX_MIP_NARROW_X4:
		pte->w = pte->h = MIN(smaller*4, larger);
		break;
	default:
		assert(0);
	}

	//Clamp width and height to PVR limits
	pte->w = CLAMP(8, pte->w, 1024);
	pte->h = CLAMP(8, pte->h, 1024);
}

int pteSetSize(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->w);
	assert(pte->h);

	switch(pte->resize) {
	case PTE_FIX_NONE:
		//Fail if width or height aren't valid
		if (pte->w > 1024 || pte->w < 8 || pte->h > 1024 || pte->h < 8)
			return -EINVAL;

		if (!pteIsStrided(pte)) {
			if (!IsPow2(pte->w) || !IsPow2(pte->h))
				return -EINVAL;
		} else {
			if (!IsValidStrideWidth(pte->w))
				return -EINVAL;
			//~ if (!pteIsPartial(pte))
				//~ assert(IsPow2(pte->h));
		}
		return 0;
		break;
	case PTE_FIX_UP:
		if (!pteIsStrided(pte)) {
			//Round width and height up to next higher power of two
			pte->w = RoundUpPow2(pte->w);
		} else {
			if (pte->w > 16)
				pte->w = (pte->w + 31) & ~0x1f;
			else if (pte->w > 8)
				pte->w = 16;
			else
				pte->w = 8;
		}
		pte->h = RoundUpPow2(pte->h);
		break;
	case PTE_FIX_DOWN:
		if (!pteIsStrided(pte)) {
			//Round width and height down to next higher power of two
			pte->w = RoundDownPow2(pte->w);
		} else {
			if (pte->w >= 32)
				pte->w = pte->w & ~0x1f;
			else if (pte->w >= 16)
				pte->w = 16;
			else
				pte->w = 8;
		}
		pte->h = RoundDownPow2(pte->h);
		break;
	case PTE_FIX_NEAREST: {
		if (!pteIsStrided(pte)) {
			//Round width to nearest power of two
			pte->w = SelectNearest(RoundDownPow2(pte->w), pte->w, RoundUpPow2(pte->w));

		} else {
			if (pte->w >= 24)
				pte->w = RoundNearest(pte->w, 32);
			else if (pte->w >= 12)
				pte->w = 16;
			else
				pte->w = 8;
		}
		//Round height to nearest power of two
		pte->h = SelectNearest(RoundDownPow2(pte->h), pte->h, RoundUpPow2(pte->h));
	} break;
	default:
		assert(0);
	}

	//Clamp width and height to PVR limits
	pte->w = CLAMP(8, pte->w, 1024);
	pte->h = CLAMP(8, pte->h, 1024);

	assert((pte->w % 4) == 0);

	pteLog(LOG_INFO, "Texture size: %ix%i\n", pte->w, pte->h);

	return 0;
}

void pteSetCompressed(PvrTexEncoder *pte, int codebook_size) {
	pte->codebook_size = codebook_size;
}

static int pteConvertRawToTwiddled(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->stride == false);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);
	assert(IsPow2(pte->w));
	assert(IsPow2(pte->h));


	FOR_EACH_MIP(pte, i) {
		assert(pte->raw_mips[i]);
		if (MakeTwiddled32(pte->raw_mips[i], mw, mh))
			return -ENOMEM;
	}

	pte->raw_is_twiddled = true;
	return 0;
}

static int pteCombineABGRData(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);

	SMART_ALLOC(&pte->pvr_tex32, CalcTextureSize(pte->w, pte->h, PT_RGB565, pteHasMips(pte), 0, 0) * 2);
	if (!pteIsCompressed(pte))
		SMART_ALLOC(&pte->pvr_tex, CalcTextureSize(pte->w, pte->h, PT_RGB565, pteHasMips(pte), 0, 0));
	if (!pte->pvr_tex32 || (!pteIsCompressed(pte) && !pte->pvr_tex))
		return -ENOMEM;

	if (pteHasMips(pte)) {
		assert(pte->w == pte->h);
		FOR_EACH_MIP(pte, i) {
			assert(pte->raw_mips[i] != NULL);

			if (i == 0) {
				//For 1x1 mip, fill padding with pixel
				memcpy(pte->pvr_tex32 + 0, pte->raw_mips[i], mw * mh * sizeof(pxlABGR8888));
				memcpy(pte->pvr_tex32 + 1, pte->raw_mips[i], mw * mh * sizeof(pxlABGR8888));
				memcpy(pte->pvr_tex32 + 2, pte->raw_mips[i], mw * mh * sizeof(pxlABGR8888));
				memcpy(pte->pvr_tex32 + 3, pte->raw_mips[i], mw * mh * sizeof(pxlABGR8888));
			} else {
				memcpy(pte->pvr_tex32 + MipMapOffset(PT_PIXEL_OFFSET, 0, i), pte->raw_mips[i], mw * mh * sizeof(pxlABGR8888));
			}
		}
	} else {
		assert(pte->raw_mips[0] != NULL);
		memcpy(pte->pvr_tex32, pte->raw_mips[0], pte->w * pte->h * sizeof(pxlABGR8888));
	}
	return 0;
}

void pteGenerateUncompressed(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);

	//Handle first 4 pixels seperately in case we have mipped YUV. pteGetConvertFormat will figure out the correct format from pte
	ptConvertToTargetFormat(pte->pvr_tex32, 2, 2, pte->palette, pte->palette_size, pte->pvr_tex, pteGetConvertFormat(pte, 0));
	//Convert the rest
	ptConvertToTargetFormat(pte->pvr_tex32+4,
		CalcTextureSize(pte->w, pte->h, PT_PIXEL_OFFSET, pteHasMips(pte), 0, 0) - 4,
		1,
		pte->palette,
		pte->palette_size,
		pte->pvr_tex+(int)(4*BytesPerPixel(pte->pixel_format)),
		pteGetConvertFormat(pte, 1));

}

static int pteDitherRaws(PvrTexEncoder *pte, float dither_amt) {
	assert(pte);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);
	assert(!pte->raw_is_twiddled);

	FOR_EACH_MIP(pte, i) {
		assert(pte->raw_mips[i] != NULL);

		if (pteDither((void*)pte->raw_mips[i],
			mw,
			mh,
			4,
			dither_amt,
			pteGetFindNearest(pte->pixel_format),
			pte->palette,
			pte->palette_size,
			pte->raw_mips[i],
			PTE_ABGR8888))
			return -ENOMEM;
	}
	return 0;
}


static int pteGeneratePalette(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);
	assert(pte->palette == NULL);
	assert(pte->palette_size > 0);
	assert(pte->palette_size <= PVR_8B_PALETTE_SIZE);

	VQCompressor vqc;
	vqcInit(&vqc, VQC_UINT8, 4, 1, pte->palette_size);
	vqcSetRGBAGamma(&vqc, pte->rgb_gamma, pte->alpha_gamma);

	//Add mipmaps to compressor input
	FOR_EACH_MIP(pte, i) {
		uint32_t pixelcnt = mw * mh;
		int error = vqcAddPoints(&vqc, pte->raw_mips[i], pixelcnt);
		if (error) {
			free(vqc.data);
			return error;
		}
	}

	//Do compression and save resulting palette
	vqcResults result = vqcCompress(&vqc, 8);
	if (!result.codebook)
		return -ENOMEM;
	pte->palette = result.codebook;
	free(result.indices);
	return 0;
}


typedef uint64_t CBVector;
typedef pxlABGR8888 PerfCodebook[PVR_FULL_CODEBOOK][16];
//If vec is in cb, returns idx, otherwise adds to cb and returns cb_used
static unsigned AddFindVector(PvrTexEncoder *pte, CBVector *cb, pxlABGR8888 *vec, unsigned vectorarea, unsigned cb_used, unsigned offset, unsigned format) {
	unsigned match = 0;

	CBVector vecconv = 0;
	assert(offset < vectorarea);

	ptConvertToTargetFormat(vec, vectorarea , 1, pte->palette, pte->palette_size, &vecconv, format);

	CBVector compare_mask = (CBVector)-1ll;
	unsigned bits_per_pixel = BytesPerPixel(format) * 8;
	compare_mask <<= offset * bits_per_pixel;
	CBVector compvec = vecconv;

	for(match = 0; match < cb_used; match++) {
		//Look for a matching entry in the perfect codebook
		if ((compvec & compare_mask) == (cb[match] & compare_mask))
			break;
	}
	if (match == cb_used && match < PVR_FULL_CODEBOOK) {
		cb[match] = vecconv;
	}
	return match;
}

static int pteCompressGrouped(PvrTexEncoder *pte) {
	const unsigned texels = CalcTextureSize(pte->w, pte->h, PT_PIXEL_OFFSET,
		pteHasMips(pte), 0, 0);
	const unsigned reserved = pteHasMips(pte) && pte->pixel_format == PT_YUV;
	unsigned first = 4u * reserved, k = pte->codebook_size - reserved;
	uint8_t *rgb = malloc((texels - first) * 3u);
	if (!rgb)
		return -ENOMEM;
	for (unsigned i = first; i < texels; ++i) {
		pxlABGR8888 p = pte->pvr_tex32[i];
		unsigned j = (i - first) * 3u;
		rgb[j] = p.r; rgb[j + 1] = p.g; rgb[j + 2] = p.b;
	}
	SMART_ALLOC(&pte->pvr_codebook, PVR_CODEBOOK_SIZE_BYTES);
	SMART_ALLOC(&pte->pvr_tex, texels / 4u);
	if (!pte->pvr_codebook || !pte->pvr_tex) {
		free(rgb);
		return -ENOMEM;
	}
	uint8_t centers[PVR_FULL_CODEBOOK * 12];
	uint8_t *indices = pte->pvr_tex;
	int status = vq_train_grouped_metric(rgb, pte->group_texels + first,
		(texels - first) / 4u, k, pte->pvr_idx_offset, pte->group_mixed,
		pte->metric, centers, indices + reserved, pte->group_counts);
	free(rgb);
	if (status)
		return -ENOMEM;
	pxlABGR8888 colors[PVR_FULL_CODEBOOK * 4];
	for (unsigned i = 0; i < k * 4u; ++i)
		colors[i] = (pxlABGR8888){.r = centers[i * 3u],
			.g = centers[i * 3u + 1], .b = centers[i * 3u + 2], .a = 255};
	uint8_t *book = (uint8_t *)pte->pvr_codebook + pte->pvr_idx_offset * 8u;
	ptConvertToTargetFormat(colors, k, 4, NULL, 0, book, pteGetConvertFormat(pte, 1));
	if (reserved) {
		indices[0] = pte->pvr_idx_offset + k;
		ptConvertToTargetFormat(pte->pvr_tex32, 2, 2, NULL, 0, book + k * 8u, PT_RGB565);
	}
	return 0;
}

static unsigned block_address(unsigned x, unsigned y, unsigned w, unsigned h);

static int pteCompressLegacy(PvrTexEncoder *pte) {
	unsigned w=pte->w/2, h=pte->h/2;
	unsigned levels=pteHasMips(pte)?pte->mip_cnt:1;
	size_t n=0;
	for (unsigned l=0,bw=w,bh=h;l<levels;++l) {
		n+=(size_t)bw*bh;
		bw=bw>1?bw/2:1; bh=bh>1?bh/2:1;
	}
	unsigned k=pte->codebook_size, base=pte->pvr_idx_offset;
	uint8_t *raster=malloc(n*16), *labels=malloc(n), book[256*16];
	SMART_ALLOC(&pte->pvr_codebook, PVR_CODEBOOK_SIZE_BYTES);
	SMART_ALLOC(&pte->pvr_tex, n);
	if (!raster || !labels || !pte->pvr_codebook || !pte->pvr_tex) {
		free(raster); free(labels);
		return -ENOMEM;
	}
	static const unsigned order[] = {0,2,1,3};
	size_t at=0;
	for (unsigned l=levels,bw=w,bh=h;l;--l) {
		size_t first=levels>1 && l>1?MipMapOffset(PT_PIXEL_OFFSET,0,l-1):0;
		for (unsigned y=0;y<bh;++y) for(unsigned x=0;x<bw;++x) {
			size_t block=first+4*block_address(x,y,bw,bh);
			const pxlABGR8888 *v=pte->pvr_tex32+block;
			for (unsigned t=0;t<4;++t) {
				memcpy(raster+16*at+t*4,v+order[t],4);
				if (pte->group_texels)
					raster[16*at+t*4+3]=pte->group_texels[block+order[t]];
			}
			++at;
		}
		bw=bw>1?bw/2:1; bh=bh>1?bh/2:1;
	}
	vq_groups_t groups=pte->group_texels?(pte->group_mixed?VQ_GROUP_MIXED:VQ_GROUP_MAJORITY):VQ_GROUP_NONE;
	int rc=vq_train_legacy_grouped_chain(raster,w,h,levels,k,(vq_format_t)pte->pixel_format,
		pte->metric,(unsigned)(2*pte->dither),book,labels,&pte->legacy_stats,groups,pte->group_counts);
	if (!rc) {
		pxlABGR8888 colors[256*4];
		for (unsigned c=0;c<k;++c)
			for (unsigned t=0;t<4;++t)
				memcpy(colors+c*4+order[t],book+16*c+4*t,4);
		uint8_t *packed=(uint8_t *)pte->pvr_codebook+8*base;
		if (pte->pixel_format==PT_YUV) {
			unsigned tail=levels>1;
			for (unsigned j=0;j<(k-tail)*4;++j) {
				packed[2*j]=colors[j].g;
				packed[2*j+1]=colors[j].r;
			}
			if (tail)
				ptConvertToTargetFormat(colors+(k-1)*4,1,4,NULL,0,
					packed+8*(k-1),PT_RGB565);
		} else {
			ptConvertToTargetFormat(colors,k,4,NULL,0,packed,pte->pixel_format);
		}
		at=0;
		for (unsigned l=levels,bw=w,bh=h;l;--l) {
			size_t first=levels>1?MipMapOffset(PT_RGB565,1,l-1):0;
			for (unsigned y=0;y<bh;++y) for(unsigned x=0;x<bw;++x)
				((uint8_t *)pte->pvr_tex)[first+block_address(x,y,bw,bh)]=base+labels[at++];
			bw=bw>1?bw/2:1; bh=bh>1?bh/2:1;
		}
	}
	free(labels); free(raster);
	return rc;
}

/* Raster input for the legacy reducer, Morton order for the PVR book. */
static void pteRoundLegacyCenter(const uint64_t *sums, unsigned hits,
                                 ptPixelFormat format, uint8_t out[16]) {
	static const unsigned order[] = {0,2,1,3};
	uint32_t raster[16];
	uint8_t rounded[16];
	for (unsigned t = 0; t < 4; ++t)
		for (unsigned c = 0; c < 4; ++c)
			raster[4*t+c] = sums[4*order[t]+c];
	int rc = vq_quantize_legacy_vector(raster, hits, (vq_format_t)format, rounded);
	assert(rc == 0);
	if (rc)
		return;
	for (unsigned t = 0; t < 4; ++t)
		memcpy(out + 4*order[t], rounded + 4*t, 4);
}

/* The default path does not run this step. For the opt-in metrics, seed
 * from the selected trainer, then assign against decoded hardware words,
 * not the higher precision centroids the hardware cannot sample. */
static void pteRefineMetric(PvrTexEncoder *pte, vqcResults *result,
                            unsigned count, const pxlABGR8888 *points,
                            unsigned n, unsigned double_prefix) {
	pxlABGR8888 decoded[PVR_FULL_CODEBOOK][4];
	uint16_t words[PVR_FULL_CODEBOOK][4];
	uint64_t sums[PVR_FULL_CODEBOOK][16];
	unsigned hits[PVR_FULL_CODEBOOK];
	unsigned format = pteGetConvertFormat(pte, 1);
	unsigned channels = format == PT_ARGB1555 || format == PT_ARGB4444 ? 4 : 3;
	uint8_t *centers = result->codebook;

	if (pte->legacy_vector_quantization)
		for (unsigned c = 0; c < count; ++c) {
			uint64_t seed[16];
			for (unsigned j = 0; j < 16; ++j)
				seed[j] = centers[c*16+j];
			pteRoundLegacyCenter(seed, 1, format, centers + c*16);
		}

	for (unsigned pass = 0; pass < 5; ++pass) {
		for (unsigned c = 0; c < count; ++c) {
			ptConvertToTargetFormat((pxlABGR8888 *)centers + c * 4, 2, 2,
				NULL, 0, words[c], format);
			ConvertFromFormatToBGRA8888(words[c], format, NULL, 2, 2, decoded[c]);
		}
		memset(sums, 0, sizeof(sums));
		memset(hits, 0, sizeof(hits));
		for (unsigned i = 0; i < n; ++i) {
			const uint8_t *v = (const uint8_t *)(points + i * 4);
			unsigned best = UINT_MAX, win = 0;
			for (unsigned c = 0; c < count; ++c) {
				unsigned e = vq_metric_error(v, (const uint8_t *)decoded[c],
					4, channels, pte->metric);
				if (e < best) { best = e; win = c; }
				if (!best) break;
			}
			result->indices[i] = win;
			unsigned weight = 1 + (i < double_prefix);
			hits[win] += weight;
			for (unsigned j = 0; j < 16; ++j)
				sums[win][j] += weight * v[j];
		}
		if (pass == 4)
			break;
		bool changed = false;
		for (unsigned c = 0; c < count; ++c) if (hits[c]) {
			if (pte->legacy_vector_quantization) {
				uint8_t v[16] = {0};
				pteRoundLegacyCenter(sums[c], hits[c], format, v);
				changed |= memcmp(v, centers + c*16, sizeof(v)) != 0;
				memcpy(centers + c*16, v, sizeof(v));
				continue;
			}
			for (unsigned j = 0; j < 16; ++j) {
				uint8_t v = (sums[c][j] + hits[c] / 2) / hits[c];
				changed |= centers[c * 16 + j] != v;
				centers[c * 16 + j] = v;
			}
		}
		if (!changed)
			break;
	}
}

static int pteCompress(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= PVR_MAX_MIPMAPS);
	assert(pte->codebook_size > 0);
	assert(pte->pvr_tex32 != NULL);
	if (pte->legacy_training)
		return pteCompressLegacy(pte);
	if (pte->group_texels)
		return pteCompressGrouped(pte);
	if (!pteIsStrided(pte)) {
		assert(IsPow2(pte->w));
		assert(IsPow2(pte->h));
		assert(pte->raw_is_twiddled);
	}

	unsigned cbsize = pte->codebook_size;
	const unsigned vectorarea = VectorArea(pte->pixel_format);

	pteLog(LOG_DEBUG, "Codebook size is %i\n", cbsize);

	//Calculate codebook size after taking out perfect mip codes
	unsigned gen_perfect_mip_vectors = 0;
	CBVector perfect_cb[PVR_FULL_CODEBOOK];
	assert(vectorarea <= 16);

	if (pteHasMips(pte)) {
		if ((pte->pixel_format == PT_PALETTE_4B || pte->pixel_format == PT_PALETTE_8B) && pte->perfect_mips < 2) {
			pteLog(LOG_DEBUG, "Need some perfect mips, so adding some\n");
			pte->perfect_mips = 2;
		} if (pte->pixel_format == PT_YUV && pte->perfect_mips < 1) {
			pteLog(LOG_DEBUG, "Need some perfect mips, so adding some\n");
			pte->perfect_mips = 1;
		}
	} else {
		if (pte->perfect_mips != 0) {
			pteLog(LOG_WARNING, "Got --perfect-mips option, but not using any mipmaps.");
			pte->perfect_mips = 0;
		}
	}

	//Number of pixels we generate perfect mips for
	const unsigned perf_mip_size_pix = TotalMipSize(PT_PIXEL_OFFSET, 0, pte->perfect_mips);
	//Number of vectors we need to create. Round up for 4bpp mips
	const unsigned perfect_mip_idx = (perf_mip_size_pix + vectorarea - 1) / vectorarea;
	const unsigned texels = CalcTextureSize(pte->w, pte->h, PT_PIXEL_OFFSET, pteHasMips(pte), 0, 0);
	if (perfect_mip_idx * vectorarea >= texels)
		return -EINVAL;

	//Go through every perfect mip level and add each vector to a perfect codebook
	//We do not want to add duplicate vectors
	//Start at the highest level and work down, this way any incomplete levels, like the
	//1x1 mip level, can potentially reuse any vectors from higher mip levels if they are the same
	//If we start with the 1x1 mip and have junk in the unused part, it's unlikely we will
	//find a match in the higher levels
	for(int i = (perfect_mip_idx-1)*vectorarea; i >= 0; i -= vectorarea) {
		pxlABGR8888 *src = pte->pvr_tex32 + i;
		unsigned offset = 0;
		if (pteHasMips(pte) && i == 0) {
			//The start of the texture contains the smallest mip(s), which does not use the entire vector
			//offset is always 3 pixels
			offset = 3;
		}

		unsigned match = AddFindVector(pte, perfect_cb, src, vectorarea, gen_perfect_mip_vectors, offset, pteGetConvertFormat(pte, i));
		if (match >= gen_perfect_mip_vectors) {
			gen_perfect_mip_vectors++;
			if (gen_perfect_mip_vectors >= pte->codebook_size)
				return -ENOSPC;
		}
	}

	pteLog(LOG_DEBUG, "Made %u perfect vectors\n", gen_perfect_mip_vectors);
	assert(gen_perfect_mip_vectors < pte->codebook_size);

	cbsize -= gen_perfect_mip_vectors;

	assert(cbsize <= PVR_FULL_CODEBOOK);
	assert(cbsize > 0);
	VQCompressor vqc;
	vqcInit(&vqc, VQC_UINT8, 4, vectorarea, cbsize);
	vqc.alternate_trainer = pte->alternate_trainer;
	vqcSetRGBAGamma(&vqc, pte->rgb_gamma, pte->alpha_gamma);
	int error;

	//Add uncompressed data
	const unsigned perfect_mip_pixels = perfect_mip_idx * vectorarea;
	const unsigned pxlcnt = texels - perfect_mip_pixels;
	const unsigned inperfveccnt = (pxlcnt+vectorarea-1) / vectorarea;

	if (pxlcnt % vectorarea) {
		//Because of the way compressed mipmapped 4bpp works, the bottom right index
		//is only partially used (2x4 is used out of 4x4), and the number of pixels
		//in the texture is not a multiple of the vector size.
		//~ printf("Have incomplete vector\n");
		assert(pteHasMips(pte) && pte->pixel_format == PT_PALETTE_4B);

		unsigned npxlcnt = pxlcnt - pxlcnt % vectorarea;	//Round down to whole vector
		if ((error = vqcAddPoints(&vqc, pte->pvr_tex32 + perfect_mip_pixels, npxlcnt)))
			goto failed_training_input;
		//~ inperfveccnt = npxlcnt+vectorarea-1) / vectorarea;

		//Expand the last 4x2 area into 4x4 by duplicating the 4x2 area
		pxlABGR8888 last[4*4];
		/* pvr_tex32 contains unpacked texels. The partial vector follows
		   the perfect prefix and all the complete training vectors. */
		const pxlABGR8888 *src = pte->pvr_tex32 + perfect_mip_pixels + npxlcnt;
		memcpy(last, src, 8 * sizeof(pxlABGR8888));
		memcpy(last+8, src, 8 * sizeof(pxlABGR8888));
		if ((error = vqcAddPoints(&vqc, last, 16)))
			goto failed_training_input;
	} else {
		//We can go ahead and add everything
		//~ printf("No incomplete vectors\n");
		assert(!(pteHasMips(pte) && pte->pixel_format == PT_PALETTE_4B));
		if ((error = vqcAddPoints(&vqc, pte->pvr_tex32 + perfect_mip_pixels, pxlcnt)))
			goto failed_training_input;
	}

	//Re-add some points to increase their weight
	//TODO We don't handle partial vectors which are required for 4BPP mipped, so turn off perfect mips for 4bpp mipped
	if (pte->high_weight_mips && pteHasMips(pte) && pte->pixel_format == PT_PALETTE_4B) {
		pteLog(LOG_WARNING, "***Compressed mipmapped 4BPP does not currently support high weight mips***\nCreating texture without high weight mips\n");
		pte->high_weight_mips = 0;
	}
	const unsigned highlvl = pte->mip_cnt - pte->high_weight_mips;
	unsigned double_prefix = 0;
	if (highlvl > 0 && highlvl < pte->mip_cnt) {
		unsigned high_start = perfect_mip_pixels;
		unsigned high_end = MipMapOffset(PT_PIXEL_OFFSET, 0, highlvl);
		pteLog(LOG_DEBUG, "High weight up and including to %u\n", 1u<<(highlvl-1));
		pteLog(LOG_DEBUG, "Re-adding bytes from %u to %u\n", high_start, high_end);
		if (high_end > high_start && high_end < pxlcnt) {
			if ((error = vqcAddPoints(&vqc, pte->pvr_tex32 + high_start, high_end - high_start)))
				goto failed_training_input;
			double_prefix = (high_end - high_start) / vectorarea;
		} else
			pteLog(LOG_DEBUG, "Can't add high weight mips (start %u, end %u, pxlcnt %u)\n", high_start, high_end, pxlcnt);
	}

	//Do compression and save results
	pteLog(LOG_DEBUG, "Doing compression %u...\n", vqc.point_cnt); fflush(stdout);
	vqcResults result = vqcCompress(&vqc, 200);
	pteLog(LOG_DEBUG, "Done!\n"); fflush(stdout);
	if (!result.codebook)
		return -ENOMEM;
	if (pte->metric || pte->legacy_vector_quantization)
		pteRefineMetric(pte, &result, cbsize, pte->pvr_tex32 + perfect_mip_pixels,
			inperfveccnt, double_prefix);

	//Create PVR codebook
	SMART_ALLOC(&pte->pvr_codebook, PVR_CODEBOOK_SIZE_BYTES);
	SMART_ALLOC(&pte->pvr_tex, CalcTextureSize(pte->w, pte->h, pte->pixel_format, pteHasMips(pte), 1, PVR_CODEBOOK_SIZE_BYTES));
	if (!pte->pvr_codebook || !pte->pvr_tex) {
		free(result.codebook);
		free(result.indices);
		return -ENOMEM;
	}
	ptConvertToTargetFormat(result.codebook, cbsize, vectorarea, pte->palette, pte->palette_size,
		pte->pvr_codebook + pte->pvr_idx_offset*8, pteGetConvertFormat(pte, 1));

	//Add any perfect CB vectors to end of generated CB
	unsigned perfectcbofs = pte->pvr_idx_offset + pte->codebook_size - gen_perfect_mip_vectors;
	void *cbend = pte->pvr_codebook + perfectcbofs * 8;
	memcpy(cbend, perfect_cb, gen_perfect_mip_vectors * 8);

	//Build up indices for texture
	uint8_t *texdst = pte->pvr_tex;

	//Add any perfect mips
	for(int i = 0; i < perfect_mip_idx; i++) {
		//Go though each vector and find the matching codebook entry
		pxlABGR8888 *src = pte->pvr_tex32 + i*vectorarea;
		unsigned offset = 0;
		if (pteHasMips(pte) && i == 0) {
			//The start of the texture contains the smallest mip(s), which does not use the entire vector
			//offset is always 3 pixels
			offset = 3;
		}

		unsigned format = pteGetConvertFormat(pte, i);

		unsigned match = AddFindVector(pte, perfect_cb, src, vectorarea, gen_perfect_mip_vectors, offset, format);
		assert(match < gen_perfect_mip_vectors);	//We should always find a match
		texdst[i] = match + perfectcbofs;
	}

	//Convert data from VQCompressor (int32 to uint8)
	for(int d = perfect_mip_idx, s = 0; s < inperfveccnt; d++, s++) {
		texdst[d] = result.indices[s] + pte->pvr_idx_offset;
	}

	free(result.codebook);
	free(result.indices);
	return 0;

failed_training_input:
	free(vqc.data);
	return error;
}

static unsigned block_address(unsigned x, unsigned y, unsigned w, unsigned h) {
	unsigned address = 0, bit = 0;
	while (w > 1 || h > 1) {
		if (h > 1) {
			address |= (y & 1u) << bit++;
			y >>= 1;
			h >>= 1;
		}
		if (w > 1) {
			address |= (x & 1u) << bit++;
			x >>= 1;
			w >>= 1;
		}
	}
	return address;
}

/* Lossless optional code placement for other readers that benefit from
 * adjacent representatives. No Dreamcast performance assumption. */
static int pteOrderCodebook(PvrTexEncoder *pte) {
	unsigned k = pte->codebook_size, base = pte->pvr_idx_offset;
	uint32_t (*pairs)[256] = calloc(k, sizeof(*pairs));
	if (!pairs)
		return -ENOMEM;
	unsigned degree[256] = {0};
	uint8_t *indices = pte->pvr_tex;
	bool mips = pteHasMips(pte);
	for (unsigned l = mips ? 1u : 0u; l < pte->mip_cnt; ++l) {
		unsigned w = (mips ? 1u << l : pte->w) / 2;
		unsigned h = (mips ? 1u << l : pte->h) / 2;
		const uint8_t *map = indices + (mips ? MipMapOffset(PT_RGB565, 1, l) : 0);
		for (unsigned y = 0; y < h; ++y)
			for (unsigned x = 0; x < w; ++x) {
				unsigned a = map[block_address(x,y,w,h)] - base;
				const unsigned neighbor[2] = {
					x + 1 < w ? map[block_address(x+1,y,w,h)] - base : a,
					y + 1 < h ? map[block_address(x,y+1,w,h)] - base : a};
				for (unsigned j = 0; j < 2; ++j) {
					unsigned b = neighbor[j];
					if (a == b)
						continue;
					++pairs[a][b]; ++pairs[b][a];
					++degree[a]; ++degree[b];
				}
			}
	}
	unsigned pinned = mips && pte->pixel_format == PT_YUV ? indices[0] - base : k;
	uint8_t packed[256 * 8], remap[256] = {0};
	bool used[256] = {0};
	uint8_t *book = (uint8_t *)pte->pvr_codebook + 8u * base;
	if (pinned < k) {
		used[pinned] = true;
		remap[pinned] = pinned;
		memcpy(packed + pinned * 8, book + pinned * 8, 8);
	}
	unsigned prev = k;
	for (unsigned i = 0; i < k; ++i) {
		if (i == pinned)
			continue;
		unsigned next = k, score = 0;
		for (unsigned j = 0; j < k; ++j) if (!used[j]) {
			unsigned s = prev == k ? 0 : pairs[prev][j];
			if (next == k || s > score || (s == score && degree[j] > degree[next])) {
				next = j;
				score = s;
			}
		}
		memcpy(packed + i * 8, book + next * 8, 8);
		used[next] = true;
		remap[next] = i;
		prev = next;
	}
	memcpy(book, packed, k * 8);
	size_t n = CalcTextureSize(pte->w, pte->h, pte->pixel_format, mips, 1, 0);
	for (size_t i = 0; i < n; ++i)
		indices[i] = base + remap[indices[i] - base];
	free(pairs);
	return 0;
}

static pteImage * pteHighestSrcMip(PvrTexEncoder *pte) {
	unsigned highest = 0;
	unsigned highestw = pte->src_imgs[0].w;

	for(unsigned i = 1; i < pte->src_img_cnt; i++) {
		if (pte->src_imgs[i].w > highestw) {
			highestw = pte->src_imgs[i].w;
			highest = i;
		}
	}

	return pte->src_imgs + highest;
}

//w is the width in pixels of the mip level to generate an image for
static pteImage pteGetShrinkLevel(PvrTexEncoder *pte, int w) {
	assert(pte);
	assert(pte->src_img_cnt > 0);
	assert(pte->src_imgs[0].pixels);

	unsigned level = MipLevels(w);

	if (pte->want_mips == PTE_MIP_QUALITY)
		level += 2;

	int desired_width = 1 << (level);

	//Default to first src_img, since it's known good
	pteImage best = pte->src_imgs[0];

	//If the desired width is for a level small enough that we have already created it,
	//use the existing level
	if (desired_width <= pte->w) {
		pteLog(LOG_DEBUG, "using existing mip %i (%i)\n", desired_width, level);
		best.w = best.h = desired_width;
		best.pixels = pte->raw_mips[level];
	}

	//Check rest of src_imgs for an exact match with w, this overrides everything
	for(unsigned i = 0; i < pte->src_img_cnt; i++) {
		pteImage *cur = pte->src_imgs + i;
		if (cur->w == w && cur->h == w) {
			//Have exact match
			pteLog(LOG_DEBUG, "Match\n");
			best = *cur;
			break;
		}
	}

	return best;
}

static int pteGenerateMips(PvrTexEncoder *pte) {
	assert(pte);
	assert(!pte->raw_is_twiddled);		//can't generate if already twiddled, twiddle afterwards
	assert(pte->mip_cnt == 0);	//have no mips

	//Fix size if resizing is enabled
	pteMakeSquare(pte);

	if (pteIsStrided(pte) || pte->w != pte->h || !IsPow2(pte->w))
		return -EINVAL;

	assert(pte->w == pte->h);	//have square
	assert(IsPow2(pte->w));
	assert(IsPow2(pte->h));
	assert(pte->w >= 8);

	pte->mip_cnt = MipLevels(pte->w);

	assert(pte->mip_cnt > 0);
	assert(pte->mip_cnt <= 11);

	FOR_EACH_MIP_REV(pte, i) {
		//Allocate space for mip level
		unsigned pixelcnt = mw * mh;
		assert(pte->raw_mips[i] == NULL);	//Should have no raws yet
		SMART_ALLOC(&pte->raw_mips[i], pixelcnt * sizeof(pxlABGR8888));
		if (!pte->raw_mips[i])
			return -ENOMEM;

		pteImage src = pteGetShrinkLevel(pte, mw);
		if (i != pteTopMipLvl(pte) && pte->want_mips >= PTE_MIP_BOX2 &&
		    (src.w != (unsigned)mw || src.h != (unsigned)mh)) {
			int status = vq_mip_reduce(pte->want_mips, pte->edge_method,
				pte->raw_mips[i + 1], mw, pte->raw_mips[i]);
			if (status)
				return status;
			continue;
		}
		pteLog(LOG_INFO, "Making %ux%u mip from %ux%u image\n", mw, mh, src.w, src.h);
		if (src.w == mw && src.h == mh) {
			memcpy(pte->raw_mips[i], src.pixels, mw * mh * sizeof(pxlABGR8888));
		} else {
			float shift = 0;
			if (pte->mip_shift_correction)
				shift = -0.5 + (float)mw / pte->w / 2;

			if (!stbir_resize_subpixel(src.pixels, src.w, src.h, 0,
				pte->raw_mips[i], mw, mh, 0,
				STBIR_TYPE_UINT8,	//format
				4,	//channels
				3,	//alpha
				0, //alpha flags (use default handling)
				pte->edge_method, pte->edge_method,

				STBIR_FILTER_DEFAULT, STBIR_FILTER_DEFAULT,

				STBIR_COLORSPACE_SRGB,
				//~ STBIR_COLORSPACE_LINEAR,
				NULL,	//alloc
				(float)mw / src.w, (float)mw / src.h,	//xscale, yscale,
				shift, shift	//xoffset, yoffset
				))
				return -ENOMEM;
		}
	}
	return 0;
}


int pteGenerateRawFromSource(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->src_img_cnt >= 1);
	assert(pte->src_imgs[0].pixels);
	assert(pte->w >= 8);
	assert(pte->h >= 8);
	assert(pte->w <= 1024);
	assert(pte->h <= 1024);

	size_t tex_raw_size = pte->w * pte->h * sizeof(pxlABGR8888);
	SMART_ALLOC(&pte->raw_mips[0], tex_raw_size);
	if (!pte->raw_mips[0])
		return -ENOMEM;

	//If no input mips, set raw_mips to one level, with one image from source data
	pteImage *h = pteHighestSrcMip(pte);
	if (h->w == pte->w && h->h == pte->h) {
		//If src size is equal to texture size, just copy the data over
		pteLog(LOG_INFO, "Source size matches texture size\n");
		memcpy(pte->raw_mips[0], h->pixels, tex_raw_size);
		pte->mip_cnt = 1;
	} else {
		//If src size is different to texture size, resize source to fit texture
		pteLog(LOG_INFO, "Source is getting resized from %ux%u to %ux%u\n", h->w, h->h, pte->w, pte->h);
		pte->mip_cnt = 1;
		if (!stbir_resize(h->pixels, h->w, h->h, 0,
			pte->raw_mips[0], pte->w, pte->h, 0,
			STBIR_TYPE_UINT8,	//format
			4,	//channels
			3,	//alpha
			0, //alpha flags (use default handling)
			pte->edge_method, pte->edge_method,
			STBIR_FILTER_DEFAULT, STBIR_FILTER_DEFAULT,
			STBIR_COLORSPACE_SRGB,
			//~ STBIR_COLORSPACE_LINEAR,
			NULL	//alloc
			))
			return -ENOMEM;
	}
	return 0;
}


static int pteConvertRawHeightToNormals(PvrTexEncoder *pte) {
	assert(pte);
	assert(!pte->raw_is_twiddled);

	if (pte->edge_method != STBIR_EDGE_WRAP &&
	    pte->edge_method != STBIR_EDGE_CLAMP &&
	    pte->edge_method != STBIR_EDGE_REFLECT)
		return -EINVAL;
	FOR_EACH_MIP(pte, i) {
		assert(pte->raw_mips[i]);

		v3f *norms = malloc(mw * mh * sizeof(*norms));
		if (!norms)
			return -ENOMEM;

		const pxlABGR8888 *src = pte->raw_mips[i];

		//Calculate normals from height map
		for(int y = 0; y < mh; y++) {
			for(int x = 0; x < mw; x++) {
				//TODO change this so that it copies the image to a larger temp buffer with the correct
				//edges, to avoid these per pixel checks and get STBIR_EDGE_ZERO working

				//Wrap around offsets
				unsigned l, r, u, d;
				if (pte->edge_method == STBIR_EDGE_WRAP) {
					l = x == 0 ? mw-1 : x-1;
					r = x == (mw-1) ? 0 : x+1;
					u = y == 0 ? mh-1 : y-1;
					d = y == (mh-1) ? 0 : y+1;
				} else if (pte->edge_method == STBIR_EDGE_CLAMP) {
					l = x == 0 ? x : x-1;
					r = x == (mw-1) ? x : x+1;
					u = y == 0 ? y : y-1;
					d = y == (mh-1) ? y : y+1;
				} else {
					l = mw == 1 ? 0 : x == 0 ? x+1 : x-1;
					r = mw == 1 ? 0 : x == (mw-1) ? x-1 : x+1;
					u = mh == 1 ? 0 : y == 0 ? y+1 : y-1;
					d = mh == 1 ? 0 : y == (mh-1) ? y-1 : y+1;
				}

				unsigned ofs = y*mw+x;

				norms[ofs].x = pxlU8toF(src[y*mw + l].r) - pxlU8toF(src[y*mw + r].r);
				norms[ofs].y = pxlU8toF(src[d*mw + x].r) - pxlU8toF(src[u*mw + x].r);
				norms[ofs].z = sqrtf(1 - norms[ofs].x*norms[ofs].x + norms[ofs].y*norms[ofs].y);
			}
		}

		//Replace raw_mips with normals
		for(int y = 0; y < mh; y++) {
			for(int x = 0; x < mw; x++) {
				unsigned ofs = y*mw+x;
				pte->raw_mips[i][ofs].r = pxlFtoU8B(norms[ofs].x);
				pte->raw_mips[i][ofs].g = pxlFtoU8B(norms[ofs].y);
				pte->raw_mips[i][ofs].b = pxlFtoU8B(norms[ofs].z);
				pte->raw_mips[i][ofs].a = 255;
			}
		}


		free(norms);
	}
	return 0;
}

void pteAutoSelectPixelFormat(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->src_img_cnt);

	unsigned clearpix = 0, halfpix = 0;

	for(int j = 0; j < pte->src_img_cnt; j++) {
		pteImage *img = pte->src_imgs + j;

		for(int i = 0; i < img->w * img->h; i++) {
			int a = img->pixels[i].a;
			if (a == 0)
				clearpix++;
			else if (a != 0xff)
				halfpix++;
			//else: fully opaque, no count needed
		}
	}

	if (halfpix > 0)
		pte->pixel_format = PT_ARGB4444;
	else if (clearpix > 0)
		pte->pixel_format = PT_ARGB1555;
	else
		pte->pixel_format = pte->pixel_format == PTE_AUTO_YUV ? PT_YUV : PT_RGB565;
	pteLog(LOG_INFO, "Selected pixel format %s\n", ptGetPixelFormatString(pte->pixel_format));
}

int pteEncodeTexture(PvrTexEncoder *pte) {
	int error;
	//Generate resized ABGR data from source image

	if (pte->w != pte->h && pte->mipresize == PTE_FIX_MIP_OPTIONAL)
		pte->want_mips = PTE_MIP_NONE;

	if (pte->want_mips) {
		pteLog(LOG_PROGRESS, "Generating mipmaps...\n");
		error = pteGenerateMips(pte);
	} else {
		assert(pte->src_img_cnt > 0);
		if (pte->src_img_cnt != 1)
			pteLog(LOG_WARNING, "Multiple source images have been specified, but mipmaps have not been requested in the result, only using highest level\n");
		//~ pte->src_img_cnt = 1;
		error = pteGenerateRawFromSource(pte);
	}
	if (error) return error;
	if (pteHasMips(pte) && pte->perfect_mips >= pte->mip_cnt)
		return -EINVAL;

	//If the source image is a height map, convert it to a normal map
	if (pte->pixel_format == PTE_BUMP) {
		if ((error = pteConvertRawHeightToNormals(pte)))
			return error;
		pte->pixel_format = PT_NORMAL;
	}

	if (pte->pixel_format == PT_NORMAL && pte->normal_style == PTE_NORM_TEXCONV)
		pte->pixel_format = PT_NORMAL_TEXCONV;

	//Flip image
	if (pte->flip_v) {
		pteLog(LOG_INFO, "Flipping texture...\n");
		FOR_EACH_MIP(pte, mip) {
			size_t w_bytes = mw * sizeof(pxlABGR8888);
			pxlABGR8888 *flipped = malloc(w_bytes * mh);
			if (!flipped)
				return -ENOMEM;
			pxlABGR8888 *src = pte->raw_mips[mip];

			for(unsigned i = 0, ii = mh-1; i < mh; i++, ii--) {
				memcpy(flipped + mw * ii, src + mw * i, w_bytes);
			}

			pte->raw_mips[mip] = flipped;
			free(src);
		}
	}

	//Generate palette
	if (pte->pixel_format == PT_PALETTE_4B || pte->pixel_format == PT_PALETTE_8B) {
		if (pte->pixel_format == PT_PALETTE_8B) {
			if (pte->palette_size == 0) {
				pte->palette_size = PVR_8B_PALETTE_SIZE;
			} else if (pte->palette_size > PVR_8B_PALETTE_SIZE) {
				return -EINVAL;
			}
		} else if (pte->pixel_format == PT_PALETTE_4B) {
			if (pte->palette_size == 0) {
				pte->palette_size = PVR_4B_PALETTE_SIZE;
			} else if (pte->palette_size > PVR_4B_PALETTE_SIZE) {
				return -EINVAL;
			}
		}
		if (pte->palette == NULL) {
			pteLog(LOG_PROGRESS, "Generating palette...\n");
			if ((error = pteGeneratePalette(pte)))
				return error;
		} else {
			pteLog(LOG_PROGRESS, "Using specified palette...\n");
		}
	}

	//Do dithering
	if (pte->dither && !pte->legacy_training && pte->pixel_format != PT_YUV) {
		pteLog(LOG_PROGRESS, "Dithering...\n");
		if ((error = pteDitherRaws(pte, pte->dither)))
			return error;
	}

	//Twiddle if texture is not strided
	if (!pte->stride) {
		pteLog(LOG_PROGRESS, "Twiddling...\n");
		if ((error = pteConvertRawToTwiddled(pte)))
			return error;
	} else {
		//Stride textures cannot be these formats
		//Normal maps kill PVR if bilinear is used, and strided palettes can't be set
		if (pte->pixel_format == PT_NORMAL || pte->pixel_format == PT_NORMAL_TEXCONV || pte->pixel_format == PT_PALETTE_4B || pte->pixel_format == PT_PALETTE_8B)
			return -EINVAL;
	}

	//Convert from internal ABGR8888 to final output format
	if ((error = pteCombineABGRData(pte)))
		return error;
	unsigned result_size = CalcTextureSize(pte->w, pte->h, PT_RGB565, pteHasMips(pte), 0, 0);
	if (pte->metric && ((unsigned)pte->metric > VQ_METRIC_WEIGHTED_FREQUENCY ||
	    !pteIsCompressed(pte) || (unsigned)pte->pixel_format > PT_YUV ||
	    pte->rgb_gamma != 1 || pte->alpha_gamma != 1))
		return -EINVAL;
	if (pte->locality_order && (!pteIsCompressed(pte) || (unsigned)pte->pixel_format > PT_YUV ||
	    pte->group_texels || pte->stride))
		return -EINVAL;
	if (pte->legacy_vector_quantization && (!pteIsCompressed(pte) ||
	    (unsigned)pte->pixel_format > PT_ARGB4444 || pte->group_texels ||
	    pte->perfect_mips || pte->rgb_gamma != 1 || pte->alpha_gamma != 1))
		return -EINVAL;
	if (pte->legacy_training && (!pteIsCompressed(pte) || pte->stride ||
	    (unsigned)pte->pixel_format > PT_YUV || pte->alternate_trainer ||
	    pte->perfect_mips || pte->high_weight_mips ||
	    (pte->dither != 0 && pte->dither != .5 && pte->dither != 1) ||
	    pte->rgb_gamma != 1 || pte->alpha_gamma != 1))
		return -EINVAL;
	if (pteIsCompressed(pte)) {
		pteLog(LOG_PROGRESS, "Compressing...\n");
		if ((error = pteCompress(pte)))
			return error;
		if (pte->locality_order && (error = pteOrderCodebook(pte)))
			return error;
		pteLog(LOG_PROGRESS, "Compressed...\n");

		float uncompsize = result_size;
		unsigned compsize = CalcTextureSize(pte->w, pte->h, pte->pixel_format, pteHasMips(pte), 1, pte->codebook_size*8);
		pteLog(LOG_INFO, "Compression ratio: %f\n", uncompsize / compsize);

		result_size = compsize;
	} else {
		pteLog(LOG_PROGRESS, "Converting as uncompressed...\n");
		pteGenerateUncompressed(pte);
	}

	pteLog(LOG_INFO, "Final size: %7u bytes\n", result_size);
	pteLog(LOG_INFO, "            %7u bytes (rounded up to multiple of 32)\n", ROUND_UP_POW2(result_size, 32));
	pteLog(LOG_INFO, "            %7u bytes (rounded up to multiple of 256)\n", ROUND_UP_POW2(result_size, 256));
	pteLog(LOG_INFO, "            %7u bytes (rounded up to multiple of 2048)\n", ROUND_UP_POW2(result_size, 2048));

	switch(pte->pixel_format) {
	case PT_YUV_TWID:
		pte->hw_pixel_format = PT_YUV;
		break;
	case PT_NORMAL_TEXCONV:
		pte->hw_pixel_format = PT_NORMAL;
		break;
	case PT_ARGB1555:
	case PT_RGB565:
	case PT_ARGB4444:
	case PT_YUV:
	case PT_NORMAL:
	case PT_PALETTE_4B:
	case PT_PALETTE_8B:
		pte->hw_pixel_format = pte->pixel_format;
		break;
	default:
		return -EINVAL;
	}
	return 0;
}
