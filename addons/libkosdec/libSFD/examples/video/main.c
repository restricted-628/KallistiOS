/* Standalone bounded VIDEO ONLY example; no proprietary source or assets. */
#include <kos.h>
#include <dc/maple/controller.h>
#include <dc/cache.h>
#include <arch/mmu.h>
#include <stdlib.h>
#include <kosdec/sfd.h>
#include <kosdec/sfd_video.h>
#include <kosdec/sfd_mpeg.h>
#include "movie_data.h"
#ifdef MEDIA_MPEG_IDCT_TEST
#include <dc/biosfont.h>
#include "../../src/idct.h"

static const struct {
    const char *label;
    kosdec_sfd_private_idct_fn dense;
} idct_modes[] = {
    { "HYBRID (DEFAULT)", NULL },
    { "FALCO TWO-MATRIX", kosdec_sfd_private_idct_dual_f32 },
    { "NORMALIZED", kosdec_sfd_test_idct_normalized_f32 }
};
#endif

#ifndef CAPTURE_HOLD_MS
#define CAPTURE_HOLD_MS 0
#endif
#ifndef MEDIA_OIX
#define MEDIA_OIX 1
#endif
KOS_INIT_FLAGS(INIT_DEFAULT);

#if MEDIA_OIX
#include "oix_workspace.h"
#endif

struct presentation {
    uint64_t epoch, first, last, worst_late, holds;
    uint64_t decode_resume, decode_us, flip_times[31];
    uint64_t convert_us, hud_us, deadline_us, vblank_us;
    unsigned show_fps10, decode_fps10;
    size_t flips, late;
    bool cancelled;
#ifdef MEDIA_MPEG_IDCT_TEST
    unsigned method;
#endif
};
static bool cancel_requested(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    cont_state_t *s = dev ? maple_dev_status(dev) : NULL;
    return s && (s->buttons & CONT_START);
}
static int wait_until(uint64_t deadline, struct presentation *p) {
    for(;;) {
        if(cancel_requested()) { p->cancelled = true; return -1; }
        uint64_t now = timer_us_gettime64();
        if(now >= deadline) return 0;
        uint64_t left = deadline - now;
        thd_sleep(left > 2000 ? (int)((left - 1000) / 1000) : 1);
    }
}
static int present(const uint8_t *planes, size_t index, void *opaque) {
    struct presentation *p = opaque;
    uint64_t entered = timer_us_gettime64();
    p->decode_us += entered - p->decode_resume;
    if(index != p->flips) {
        printf("KOSDEC_SFD_FAIL order index=%lu expected=%lu\n", (unsigned long)index, (unsigned long)p->flips);
        return 1;
    }
    if(cancel_requested()) { p->cancelled = true; return 1; }
    p->decode_fps10 = p->decode_us ? (unsigned)((index + 1) * UINT64_C(10000000) / p->decode_us) : 0;
    /* Initialization leaves vram_s at the next draw slot. Each flip advances it.
       Borrowed planes are used synchronously; no DMA or retained callback data. */
    uint64_t phase = timer_us_gettime64();
    kosdec_sfd_rgb565(planes, vram_s);
    uint64_t stamp = timer_us_gettime64();
    p->convert_us += stamp - phase; phase = stamp;
    kosdec_sfd_overlay(vram_s, (unsigned)index + 1, p->show_fps10, p->decode_fps10);
#ifdef MEDIA_MPEG_IDCT_TEST
    bfont_draw_str(vram_s + 212 * 320 + 8, 320, true, idct_modes[p->method].label);
#endif
    stamp = timer_us_gettime64();
    p->hud_us += stamp - phase;
    if(!index) p->epoch = timer_us_gettime64();
    uint64_t deadline = p->epoch + index * UINT64_C(1000000) / 30 + p->holds;
    phase = timer_us_gettime64();
    if(wait_until(deadline, p)) return 1;
    stamp = timer_us_gettime64();
    p->deadline_us += stamp - phase; phase = stamp;
    /* At least one refresh between selections, even if decoding is late. */
    vid_waitvbl();
    vid_flip(-1);
    p->last = timer_us_gettime64();
    p->vblank_us += p->last - phase;
    uint64_t late = p->last > deadline ? p->last - deadline : 0;
    if(late > 1000) ++p->late;
    if(late > p->worst_late) p->worst_late = late;
    if(!index) p->first = p->last;
    size_t intervals = index < 30 ? index : 30;
    if(intervals) {
        uint64_t span = p->last - p->flip_times[(index - intervals) % 31];
        p->show_fps10 = span ? (unsigned)(intervals * UINT64_C(10000000) / span) : 0;
    }
    p->flip_times[index % 31] = p->last;
    ++p->flips;
    if(index % 30 == 0 || index == 179 || index == 359)
        printf("KOSDEC_SFD_PRESENT index=%lu decoded=%lu flips=%lu show_fps10=%u decode_fps10=%u elapsed_us=%llu late_us=%llu VIDEO_ONLY\n",
               (unsigned long)index, (unsigned long)index + 1, (unsigned long)p->flips,
               p->show_fps10, p->decode_fps10,
               (unsigned long long)(p->last - p->first), (unsigned long long)late);
#ifdef MEDIA_MPEG_IDCT_TEST
    if(index == 179)
        printf("KOSDEC_SFD_IDCT_VISUAL method=%u frame=179\n", p->method);
#endif
    if(CAPTURE_HOLD_MS && (index == 0 || index == 179)) {
        uint64_t start = timer_us_gettime64();
        if(wait_until(start + UINT64_C(1000) * CAPTURE_HOLD_MS, p)) return 1;
        p->holds += timer_us_gettime64() - start;
    }
    p->decode_resume = timer_us_gettime64();
    return 0;
}
int main(void) {
    /* Serial only: framebuffer console drawing would violate display ownership. */
    dbgio_dev_select("scif");
#if MEDIA_OIX
    printf("KOSDEC_SFD_ADDRESS MCR=%08lx AMX=%lu EXT=%lu SZ=%lu route=%s BCR1=%08lx RAM=%lu\n",
           (unsigned long)startup_mcr, (unsigned long)((startup_mcr >> 3) & 7),
           (unsigned long)((startup_mcr >> 6) & 1), (unsigned long)((startup_mcr >> 7) & 3),
           oix_route == ADDRESS_PHYSICAL ? "untranslated-A25" :
           oix_route == ADDRESS_TRANSLATED ? "translated-A25" : "unsupported",
           (unsigned long)startup_bcr1, (unsigned long)HW_MEMSIZE);
    if(oix_admission != 1 || !address_profile_supported(startup_bcr1, startup_mcr, HW_MEMSIZE)) {
        printf("KOSDEC_SFD_OIX REFUSED memory profile or startup ownership\n"); return 1;
    }
#else
    printf("KOSDEC_SFD_COMPARISON OIX_OFF: not the required mapped product path\n");
#endif
    printf("KOSDEC_SFD_VIDEO start input=%lu capture_hold_ms=%u ccr=%08lx OIX=%u\n",
           (unsigned long)sizeof(movie_sfd), (unsigned)CAPTURE_HOLD_MS,
           (unsigned long)(*(volatile uint32_t *)0xff00001c),
           !!(*(volatile uint32_t *)0xff00001c & CCR_OIX));
    struct kosdec_sfd_info info;
    if(kosdec_sfd_video_extract(movie_sfd, sizeof(movie_sfd), NULL, 0, &info) != KOSDEC_SFD_OK) {
        printf("KOSDEC_SFD_FAIL input\n"); return 1;
    }
    size_t video_bytes = info.video_bytes;
    uint8_t *video = malloc(video_bytes);
    if(!video) { printf("KOSDEC_SFD_FAIL allocation\n"); return 1; }
    if(kosdec_sfd_video_extract(movie_sfd, sizeof(movie_sfd), video, video_bytes, &info) != KOSDEC_SFD_OK) {
        printf("KOSDEC_SFD_FAIL extraction\n"); free(video); return 1;
    }
    printf("KOSDEC_SFD_DEMUX bytes=%lu packets=%lu audio_skipped=%lu VIDEO_ONLY\n",
           (unsigned long)video_bytes, (unsigned long)info.video_packets,
           (unsigned long)info.audio_packets);
    if(vid_check_cable() == CT_NONE ||
       vid_init_checked(DM_320x240 | DM_MULTIBUFFER, PM_RGB565)) {
        printf("KOSDEC_SFD_FAIL mode\n"); free(video); return 1;
    }
    vid_framebuffer_info_t draw, display;
    if(vid_get_framebuffer_info(VID_FRAMEBUFFER_DRAW, &draw) ||
       vid_get_framebuffer_info(VID_FRAMEBUFFER_DISPLAYED, &display) ||
       draw.width != 320 || draw.height != 240 || draw.pixel_mode != PM_RGB565 ||
       draw.stride_bytes != 640 || draw.visible_bytes != 153600 ||
       draw.capacity_bytes < draw.visible_bytes || draw.address != vram_s ||
       draw.address == display.address || vid_mode->fb_count < 2) {
        printf("KOSDEC_SFD_FAIL framebuffer\n"); free(video); return 1;
    }
    printf("KOSDEC_SFD_DISPLAY slots=%u bytes_per_slot=%lu draw=%ld display=%ld\n",
           (unsigned)vid_mode->fb_count, (unsigned long)draw.capacity_bytes,
           (long)draw.index, (long)display.index);
    struct presentation p = {0};
    struct kosdec_sfd_mpeg_stats stats;
#if MEDIA_OIX
    struct mapped_workspace workspace = {0};
    if(workspace_acquire(&workspace, kosdec_sfd_mpeg_movie_workspace_size(),
            kosdec_sfd_mpeg_movie_workspace_alignment())) {
        printf("KOSDEC_SFD_FAIL OIX workspace\n"); free(video); return 1;
    }
#endif
    unsigned passes = 1;
#ifdef MEDIA_MPEG_IDCT_TEST
    passes = sizeof(idct_modes) / sizeof(idct_modes[0]);
#endif
    enum kosdec_sfd_mpeg_status result = KOSDEC_SFD_MPEG_INVALID;
    unsigned complete = 0;
    for(unsigned method = 0; method < passes; ++method) {
        p = (struct presentation){0};
#ifdef MEDIA_MPEG_IDCT_TEST
        p.method = method;
        kosdec_sfd_test_idct_override(idct_modes[method].dense);
#endif
        p.decode_resume = timer_us_gettime64();
#if MEDIA_OIX
        result = kosdec_sfd_mpeg_decode_movie_workspace(video, video_bytes, 360,
            workspace.view, workspace.bytes, NULL, present, &p, &stats);
#else
        result = kosdec_sfd_mpeg_decode_movie(video, video_bytes, 360, NULL, present, &p, &stats);
#endif
        if(result != KOSDEC_SFD_MPEG_OK || p.flips != 360)
            break;
        ++complete;
#ifdef MEDIA_MPEG_IDCT_TEST
        printf("KOSDEC_SFD_IDCT_VISUAL_DONE method=%u frames=%lu flips=%lu\n",
               method, (unsigned long)stats.frames, (unsigned long)p.flips);
#endif
    }
#ifdef MEDIA_MPEG_IDCT_TEST
    kosdec_sfd_test_idct_override(NULL);
#endif
    if(complete != passes && result == KOSDEC_SFD_MPEG_OK)
        result = KOSDEC_SFD_MPEG_INVALID;
#if MEDIA_OIX
    int retired = workspace_release(&workspace);
    printf("KOSDEC_SFD_OIX retired=%d table=%p ASID=%lu CCR=%08lx (restore at late shutdown)\n",
           retired, (void *)mmu_cxt_current, (unsigned long)(*(volatile uint32_t *)0xff000000 & 255),
           (unsigned long)(*(volatile uint32_t *)0xff00001c));
    if(retired) result = KOSDEC_SFD_MPEG_INVALID;
#endif
    /* Keep the selected final/last good image unchanged through another refresh. */
    if(p.flips) vid_waitvbl();
    free(video);
    printf("KOSDEC_SFD_PHASE decode_us=%llu convert_and_vram_us=%llu hud_us=%llu deadline_wait_us=%llu vblank_flip_us=%llu\n",
           (unsigned long long)p.decode_us, (unsigned long long)p.convert_us,
           (unsigned long long)p.hud_us, (unsigned long long)p.deadline_us,
           (unsigned long long)p.vblank_us);
    printf("KOSDEC_SFD_COMPLETE status=%d decoded=%lu flips=%lu blocks=%lu work=%lu arena=%lu "
           "elapsed_us=%llu capture_holds_us=%llu late=%lu worst_late_us=%llu show_fps10=%u decode_fps10=%u result=%s VIDEO_ONLY\n",
           result, (unsigned long)stats.frames, (unsigned long)p.flips,
           (unsigned long)stats.blocks, (unsigned long)stats.work, (unsigned long)stats.allocated,
           (unsigned long long)(p.last - p.first), (unsigned long long)p.holds,
           (unsigned long)p.late, (unsigned long long)p.worst_late,
           p.show_fps10, p.decode_fps10,
           result == KOSDEC_SFD_MPEG_OK && p.flips == 360 ? "PASS" : p.cancelled ? "CANCEL" : "FAIL");
    if(!p.cancelled) {
        printf("KOSDEC_SFD_HOLD last image retained; press START to exit\n");
        while(!cancel_requested()) thd_sleep(20);
    }
    /* Normal KOS shutdown owns restoring loader video. */
    return result == KOSDEC_SFD_MPEG_OK || p.cancelled ? 0 : 1;
}
