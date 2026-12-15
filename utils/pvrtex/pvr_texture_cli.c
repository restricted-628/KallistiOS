#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include "pvr_texture_encoder.h"
#include "file_pvr.h"
#include "stb_image.h"
#include "mycommon.h"

void pteLoadFromFiles(PvrTexEncoder *pte, const char **fnames, unsigned filecnt) {
	assert(filecnt < PVR_MAX_MIPMAPS);

	unsigned maxw = 0, maxh = 0;

	//Check if .PVR, .DT, or DCTEX
	if (filecnt == 1) {
		const char *extension = strrchr(fnames[0], '.');
		if (extension) {
			PvrTexDecoder load;
			ptdInit(&load);

			if (strcasecmp(extension, ".pvr") == 0) {
				int fail = fPvrLoad(fnames[0], &load);
				ErrorExitOn(fail, "Error reading .PVR as input\n");
			} else if (strcasecmp(extension, ".dt") == 0) {
				extern int fDtLoad(const char *fname, PvrTexDecoder *dst);

				int fail = fDtLoad(fnames[0], &load);
				ErrorExitOn(fail, "Error reading .DT as input\n");
			} else if (strcasecmp(extension, ".tex") == 0 || strcasecmp(extension, ".vq") == 0) {
				ErrorExit("'%s' not supported as an input yet\n", extension);
			} else {
				ptdFree(&load);
				goto not_tex;
			}

			assert(load.w > 0);
			assert(load.w <= 1024);
			assert(load.h > 0);
			assert(load.h <= 1024);
			assert(load.mip_cnt > 0);
			assert(load.mip_cnt <= PVR_MAX_MIPMAPS);

			//If we are loading a stride texture, and we aren't resizing it,
			//we're going to need to output a stride texture to do anything,
			//so force stride on.
			if (load.stride && pte->resize == PTE_FIX_NONE)
				pte->stride = true;

			//Transfer over image data to PTE src_imgs
			FOR_EACH_DEC_MIP(&load, m) {
				assert(load.result_mips[m]);
				pteImage *img = pte->src_imgs + m;
				img->w = mw;
				img->h = mh;
				img->channels = 4;
				SMART_ALLOC(&img->pixels, mw * mh * sizeof(pxlARGB8888));
				memcpy(img->pixels, load.result_mips[m], mw * mh * sizeof(pxlARGB8888));
			}
			pte->w = load.w;
			pte->h = load.h;
			pte->src_img_cnt = load.mip_cnt;

			ptdFree(&load);
			return;
		}
	}

not_tex:
	for(unsigned i = 0; i < filecnt ; i++) {
		pteImage *img = pte->src_imgs + i;
		img->w = img->h = 0;
		img->channels = 4;
		img->pixels = (void*)stbi_load(fnames[i], &img->w, &img->h, &img->channels, 4);
		ErrorExitOn(img->pixels == NULL,
			"Could not load image \"%s\", exiting\n", fnames[i]);

		if (filecnt > 1) {
			ErrorExitOn(!IsPow2(img->w) || !IsPow2(img->h),
				"When using custom mipmaps, the size of all levels must be a power of two"
				" (resize is not supported). %s has a size of %ux%u\n", fnames[i],
				img->w, img->h);
			ErrorExitOn(img->w != img->h,
				"When using custom mipmaps, all levels must be square"
				" (resize is not supported). %s has a size of %ux%u\n", fnames[i],
				img->w, img->h);
		}

		maxw = MAX(maxw, img->w);
		maxh = MAX(maxh, img->h);
	}
	pte->src_img_cnt = filecnt;
	pte->w = maxw;
	pte->h = maxh;
}

void pteGeneratePreviews(PvrTexEncoder *pte) {
	assert(pte);
	assert(pte->pvr_tex);

	PvrTexDecoder ptd;
	ptdInit(&ptd);
	ptdSetSize(&ptd, pte->w, pte->h, pteHasMips(pte));
	ptdSetPixelFormat(&ptd, pte->hw_pixel_format);
	if (pteIsPalettized(pte))
		ptdSetPalette(&ptd, pte->palette_size, pte->palette);
	ptdSetStride(&ptd, pteIsStrided(pte));
	if (pteIsCompressed(pte)) {
		ptdSetCompressedSource(&ptd, pte->pvr_tex,
			pte->pvr_codebook + pte->pvr_idx_offset * PVR_CODEBOOK_ENTRY_SIZE_BYTES,
			pte->codebook_size, pte->pvr_idx_offset);
	} else {
		ptdSetUncompressedSource(&ptd, pte->pvr_tex);
	}
	ptdDecode(&ptd);

	if (pteHasMips(pte)) {
		//Create preview image with combined mips
		assert(pte->final_preview == NULL);
		unsigned mp_w = pte->w * 1.5;

		pte->final_preview_w = mp_w;
		SMART_ALLOC(&pte->final_preview, pte->h * mp_w * sizeof(pxlABGR8888));
		pxlABGR8888 *mp = pte->final_preview;
		unsigned mipy = pte->h - 1;

		//Create preview with all mips
		FOR_EACH_MIP(pte, i) {
			assert(ptd.result_mips[i]);

			//The highest mip level goes to the top left, the rest are on the right
			//For the non-top levels, we start at the bottom then go up
			unsigned mipx = pte->w;
			mipy -= mh;
			if (i == pteTopMipLvl(pte)) {
				mipy = 0;
				mipx = 0;
			}

			//Copy rows from preview_mips to final_preview
			for(unsigned y = 0; y < mh; y++) {
				memcpy(mp + (y + mipy)*mp_w + mipx,
					ptd.result_mips[i] + y*mw,
					mw * sizeof(pxlABGR8888));
			}
		}
	} else {
		//Create preview image without mips
		pte->final_preview_w = pte->w;
		SMART_ALLOC(&pte->final_preview, pte->h * pte->w * sizeof(pxlABGR8888));

		assert(ptd.result_mips[0]);
		memcpy(pte->final_preview, ptd.result_mips[0], pte->w * pte->h * sizeof(pxlABGR8888));
	}

	ptdFree(&ptd);
}
