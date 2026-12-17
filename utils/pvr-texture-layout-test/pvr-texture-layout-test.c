/* KallistiOS ##version##

   Host-side PVR texture surface layout tests.
   Copyright (C) 2026 Joseph Black
*/

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <dc/pvr.h>

static void expect_level(const pvr_txr_surface_t *surface, uint32_t level,
                         uint32_t width, uint32_t height, size_t offset,
                         size_t byte_size) {
    pvr_txr_level_info_t info;

    assert(pvr_txr_surface_get_level(surface, level, &info) == 0);
    assert(info.width == width);
    assert(info.height == height);
    assert(info.offset == offset);
    assert(info.byte_size == byte_size);
}

static void test_indexed_vq(void) {
    pvr_txr_surface_t s;

    /* Packed PAL4 shares an index at every boundary. The VRAM tail
       belongs to the allocation, not to any logical mip level. */
    assert(!pvr_txr_surface_init_vq(&s, 32, 32, PVR_TXR_SURFACE_PAL4BPP,
                                    16, true));
    assert(s.codebook_size == 128 && s.data_size == 86 && s.byte_size == 216);
    expect_level(&s, 0, 32, 32, 128 + 21, 65);
    expect_level(&s, 1, 16, 16, 128 + 5, 17);
    expect_level(&s, 2, 8, 8, 128 + 1, 5);
    expect_level(&s, 3, 4, 4, 128, 2);
    expect_level(&s, 4, 2, 2, 128, 1);
    expect_level(&s, 5, 1, 1, 128, 1);
    assert(!pvr_txr_surface_init(&s, 32, 32, PVR_TXR_SURFACE_PAL8BPP,
                                 PVR_TXR_SURFACE_VQ, true));
    assert(s.data_size == 171 && s.byte_size == 2048 + 176);
    expect_level(&s, 0, 32, 32, 2048 + 43, 128);
    expect_level(&s, 1, 16, 16, 2048 + 11, 32);
    expect_level(&s, 2, 8, 8, 2048 + 3, 8);
    expect_level(&s, 3, 4, 4, 2048 + 1, 2);
    expect_level(&s, 4, 2, 2, 2048, 1);
    expect_level(&s, 5, 1, 1, 2048, 1);
    assert(pvr_txr_surface_init_vq(&s, 32, 16, PVR_TXR_SURFACE_PAL4BPP,
                                   16, true) == -1 && errno == EINVAL);

    assert(pvr_txr_surface_init_vq(&s, 32, 16, PVR_TXR_SURFACE_PAL4BPP,
                                   1, false) == 0);
    expect_level(&s, 0, 32, 16, 8, 32);
    assert(pvr_txr_surface_init(&s, 256, 256, PVR_TXR_SURFACE_PAL8BPP,
                                PVR_TXR_SURFACE_VQ, false) == 0);
    expect_level(&s, 0, 256, 256, 2048, 8192);
}

static void test_plain_layouts(void) {
    pvr_txr_surface_t surface;

    assert(pvr_txr_surface_init(&surface, 64, 32,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    assert(surface.byte_size == 4096);
    assert(surface.data_size == 4096);
    assert(surface.codebook_size == 0);
    assert(surface.mip_levels == 1);
    expect_level(&surface, 0, 64, 32, 0, 4096);

    assert(pvr_txr_surface_init(&surface, 640, 512,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_STRIDE, false) == 0);
    assert(surface.byte_size == 655360);
    expect_level(&surface, 0, 640, 512, 0, 655360);
}

static void test_mipmap_layouts(void) {
    pvr_txr_surface_t surface;

    assert(pvr_txr_surface_init(&surface, 8, 8,
                                PVR_TXR_SURFACE_ARGB1555,
                                PVR_TXR_SURFACE_TWIDDLED, true) == 0);
    assert(surface.byte_size == 176);
    assert(surface.mip_levels == 4);
    expect_level(&surface, 0, 8, 8, 48, 128);
    expect_level(&surface, 1, 4, 4, 16, 32);
    expect_level(&surface, 2, 2, 2, 8, 8);
    expect_level(&surface, 3, 1, 1, 6, 2);

    assert(pvr_txr_surface_init(&surface, 8, 8,
                                PVR_TXR_SURFACE_PAL4BPP,
                                PVR_TXR_SURFACE_TWIDDLED, true) == 0);
    assert(surface.byte_size == 44);
    expect_level(&surface, 0, 8, 8, 12, 32);
    expect_level(&surface, 3, 1, 1, 1, 1);

    assert(pvr_txr_surface_init(&surface, 1024, 1024,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, true) == 0);
    assert(surface.byte_size == 2796208);
    expect_level(&surface, 0, 1024, 1024, 699056, 2097152);
}

static void test_vq_layouts(void) {
    pvr_txr_surface_t surface;
    pvr_ptr_t texture_address;
    uint16_t colors[3] = { 0x001fu, 0x07e0u, 0xf800u };
    uint16_t codebook[1024];
    size_t i;

    assert(pvr_txr_surface_init(&surface, 64, 64,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_VQ, false) == 0);
    assert(surface.codebook_size == 2048);
    assert(surface.data_size == 1024);
    assert(surface.byte_size == 3072);
    expect_level(&surface, 0, 64, 64, 2048, 1024);

    assert(pvr_txr_surface_init(&surface, 64, 32,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_VQ, false) == 0);
    assert(surface.byte_size == 2560);
    expect_level(&surface, 0, 64, 32, 2048, 512);

    assert(pvr_txr_surface_init(&surface, 8, 8,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_VQ, true) == 0);
    assert(surface.byte_size == 2070);
    expect_level(&surface, 0, 8, 8, 2054, 16);
    expect_level(&surface, 3, 1, 1, 2048, 1);

    assert(pvr_txr_surface_init_vq(&surface, 64, 64,
                                   PVR_TXR_SURFACE_RGB565,
                                   128, false) == 0);
    assert(surface.codebook_size == 1024);
    assert(surface.data_size == 1024);
    assert(surface.byte_size == 2048);
    expect_level(&surface, 0, 64, 64, 1024, 1024);
    assert(pvr_txr_surface_get_vq_index_base(&surface) == 128);

    surface.vram = (pvr_ptr_t)(uintptr_t)(PVR_RAM_INT_BASE + 0x4000u);
    surface.capacity = surface.byte_size;
    assert(pvr_txr_surface_get_texture_address(&surface,
                                                &texture_address) == 0);
    assert(texture_address ==
           (pvr_ptr_t)(uintptr_t)(PVR_RAM_INT_BASE + 0x3c00u));

    surface.vram = (pvr_ptr_t)(uintptr_t)(PVR_RAM_INT_BASE + 0x200u);
    errno = 0;
    assert(pvr_txr_surface_get_texture_address(&surface,
                                                &texture_address) == -1);
    assert(errno == ERANGE && !texture_address);

    assert(pvr_txr_surface_init(&surface, 512, 512,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_VQ, false) == 0);
    assert(surface.codebook_size == 2048);
    assert(surface.data_size == 256u * 256u);
    assert(surface.byte_size == 2048u + 256u * 256u);
    assert(pvr_txr_surface_get_vq_index_base(&surface) == 0);

    memset(codebook, 0xff, sizeof(codebook));
    assert(pvr_txr_vq_palette_build(codebook, sizeof(codebook), colors,
                                     3) == 0);
    for(i = 0; i < 4u; ++i) {
        assert(codebook[i] == colors[0]);
        assert(codebook[4u + i] == colors[1]);
        assert(codebook[8u + i] == colors[2]);
    }
    for(i = 12u; i < 1024u; ++i)
        assert(codebook[i] == 0);

    errno = 0;
    assert(pvr_txr_vq_palette_build(codebook, 2040, colors, 3) == -1);
    assert(errno == ENOSPC);
    errno = 0;
    assert(pvr_txr_vq_palette_build(codebook, sizeof(codebook), colors,
                                     0) == -1);
    assert(errno == EINVAL);
    errno = 0;
    assert(pvr_txr_vq_palette_build(codebook, sizeof(codebook), codebook,
                                     3) == -1);
    assert(errno == EINVAL);
}

static void test_yuv_input_layouts(void) {
    pvr_txr_surface_t surface;
    size_t byte_size = 0;

    assert(pvr_txr_surface_init(&surface, 16, 16,
                                PVR_TXR_SURFACE_YUV422,
                                PVR_TXR_SURFACE_LINEAR, false) == 0);
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          &byte_size) == 0);
    assert(byte_size == 384);
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV422,
                                          &byte_size) == 0);
    assert(byte_size == 512);

    assert(pvr_txr_surface_init(&surface, 1024, 1024,
                                PVR_TXR_SURFACE_YUV422,
                                PVR_TXR_SURFACE_LINEAR, false) == 0);
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          &byte_size) == 0);
    assert(byte_size == 1572864);
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV422,
                                          &byte_size) == 0);
    assert(byte_size == 2097152);

    assert(pvr_txr_surface_init(&surface, 16, 16,
                                PVR_TXR_SURFACE_YUV422,
                                PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    errno = 0;
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          &byte_size) == -1);
    assert(errno == ENOTSUP);

    assert(pvr_txr_surface_init(&surface, 8, 8,
                                PVR_TXR_SURFACE_YUV422,
                                PVR_TXR_SURFACE_LINEAR, false) == 0);
    errno = 0;
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          &byte_size) == -1);
    assert(errno == EINVAL);

    assert(pvr_txr_surface_init(&surface, 16, 16,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_LINEAR, false) == 0);
    errno = 0;
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          &byte_size) == -1);
    assert(errno == ENOTSUP);

    errno = 0;
    assert(pvr_txr_surface_yuv_input_size(&surface,
                                          (pvr_txr_yuv_format_t)2,
                                          &byte_size) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_yuv_input_size(&surface, PVR_TXR_YUV420,
                                          NULL) == -1);
    assert(errno == EINVAL);
}

static void test_rejections(void) {
    pvr_txr_surface_t surface;
    pvr_txr_level_info_t info;

    errno = 0;
    assert(pvr_txr_surface_init(NULL, 8, 8, PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, false) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_init(&surface, 7, 8,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, false) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_init(&surface, 1000, 512,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_STRIDE, false) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_init(&surface, 64, 64,
                                PVR_TXR_SURFACE_PAL8BPP,
                                PVR_TXR_SURFACE_LINEAR, false) == -1);
    assert(errno == ENOTSUP);

    errno = 0;
    assert(pvr_txr_surface_init_vq(&surface, 64, 64,
                                   PVR_TXR_SURFACE_RGB565,
                                   0, false) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_init_vq(&surface, 64, 64,
                                   PVR_TXR_SURFACE_RGB565,
                                   257, false) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(pvr_txr_surface_init(&surface, 64, 64,
                                PVR_TXR_SURFACE_PAL4BPP,
                                PVR_TXR_SURFACE_LINEAR, false) == -1);
    assert(errno == ENOTSUP);

    errno = 0;
    assert(pvr_txr_surface_init(&surface, 64, 32,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, true) == -1);
    assert(errno == EINVAL);

    assert(pvr_txr_surface_init(&surface, 64, 64,
                                PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    errno = 0;
    assert(pvr_txr_surface_get_vq_index_base(&surface) == -1);
    assert(errno == ENOTSUP);
    errno = 0;
    assert(pvr_txr_surface_get_level(&surface, 1, &info) == -1);
    assert(errno == ERANGE);

    errno = 0;
    assert(pvr_txr_surface_get_level(&surface, 0, NULL) == -1);
    assert(errno == EINVAL);

    ++surface.byte_size;
    errno = 0;
    assert(pvr_txr_surface_get_level(&surface, 0, &info) == -1);
    assert(errno == EINVAL);
}

int main(void) {
    test_plain_layouts();
    test_mipmap_layouts();
    test_vq_layouts();
    test_indexed_vq();
    test_yuv_input_layouts();
    test_rejections();
    puts("pvr texture layout tests passed");
    return 0;
}
