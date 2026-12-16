/* KallistiOS ##version##
   Standalone hardware measurement. Exclusive channel 3, no scenes,
   streaming, callbacks or other users of this allocation. */
#include <kos.h>
#include <dc/dmac.h>
#include <dc/pvr/pvr_dma.h>
#include <stdio.h>

enum { GAP = 32768, ROUNDS = 64 };
static alignas(32) uint32_t source[GAP / 4];

static const dma_config_t copy = {
    .channel = DMA_CHANNEL_3, .request = DMA_REQUEST_AUTO_MEM_TO_MEM,
    .unit_size = DMA_UNITSIZE_32BYTE,
    .src_mode = DMA_ADDRMODE_INCREMENT, .dst_mode = DMA_ADDRMODE_INCREMENT,
    .transmit_mode = DMA_TRANSMITMODE_BURST
};

static int measure(pvr_ptr_t vram, bool ch3, size_t bytes) {
    volatile const uint32_t *words = vram;
    uint64_t total = 0;
    for(unsigned n = 0; n < ROUNDS; ++n) {
        for(unsigned i = 0; i < bytes / 4; ++i)
            source[i] = (n << 24) ^ (i * 0x9e3779b9u) ^ (ch3 ? 0x80000000u : 0);

        uint64_t start = timer_us_gettime64();
        if(ch3) {
            if(dma_transfer(&copy, hw_to_dma_addr((uintptr_t)vram),
                            dma_map_src(source, bytes), bytes, NULL) < 0)
                return -1;
            /* No callback or IRQ wakeup on this private polling path. */
            while(dma_is_running(DMA_CHANNEL_3)) {
                if(timer_us_gettime64() - start > 1000000) {
                    puts("DMAC3 timeout. Keeping RAM and VRAM reserved until reset.");
                    for(;;)
                        thd_sleep(1000);
                }
            }
            if(dma_transfer_get_remaining(DMA_CHANNEL_3))
                return -1;
        }
        else if(pvr_txr_load_dma(source, vram, bytes, true, NULL, NULL) < 0)
            return -1;
        total += timer_us_gettime64() - start;

        for(unsigned i = 0; i < bytes / 4; ++i) {
            if(words[i] != source[i]) {
                printf("Upload mismatch at word %u on round %u\n", i, n);
                return -1;
            }
        }
    }
    printf("%s %u x %u bytes, %llu us, all words matched\n",
           ch3 ? "DMAC3" : "PVR DMA", ROUNDS, (unsigned)bytes,
           (unsigned long long)total);
    return 0;
}

int main(void) {
    if(pvr_init_defaults() < 0)
        return 1;
    int result = 1;
    pvr_ptr_t vram = pvr_mem_malloc(GAP);
    if(vram && !dma_is_running(DMA_CHANNEL_3) && pvr_dma_ready()) {
        result = 0;
        for(size_t bytes = 8192; bytes <= GAP; bytes *= 4) {
            if(measure(vram, false, bytes) || measure(vram, true, bytes)) {
                result = 1;
                break;
            }
        }
    }
    if(vram)
        pvr_mem_free(vram);
    pvr_shutdown();
    puts(result ? "SH4DER DMA check failed" : "SH4DER DMA check passed");
    return result;
}
