#include <stdint.h>
/* Snapshot internal bytes only in the test so each trial sees the identical
   heap, including pending fastbin frees and an uninitialized first break. */
#include "pvr_mem_core.c"

static _Alignas(4096) unsigned char arena[256 * 1024];
static unsigned char saved[sizeof(arena)];
static size_t begin, heap_break, end, checks;

void *pvr_int_sbrk(size_t amount) {
    ptrdiff_t step = (ptrdiff_t)amount;
    if(step < -(ptrdiff_t)(heap_break - begin) || step > (ptrdiff_t)(end - heap_break))
        return (void *)-1;
    void *old = arena + heap_break;
    heap_break += step;
    return old;
}

static size_t check(void) {
    struct malloc_state state;
    size_t available, largest, mark = heap_break;
    memcpy(&state, &av_, sizeof(state));
    memcpy(saved, arena, sizeof(arena));
    assert(pvr_int_pressure(arena + begin, (size_t)(arena + end),
                            &available, &largest) == 0);
    assert(heap_break == mark && !memcmp(&state, &av_, sizeof(state)) &&
           !memcmp(arena, saved, sizeof(arena)));
    struct mallinfo mi = pvr_int_mallinfo();
    assert(available == end - heap_break + mi.arena - mi.uordblks);
    av_ = state; heap_break = mark; memcpy(arena, saved, sizeof(arena));
    if(largest) {
        void *p = pvr_int_malloc(largest);
        if(!p) fprintf(stderr, "rejected maximum %zu\n", largest);
        assert(p && !((uintptr_t)p & 31));
    }
    av_ = state; heap_break = mark; memcpy(arena, saved, sizeof(arena));
    void *too_big = pvr_int_malloc(largest + 1);
    if(too_big) fprintf(stderr, "admitted maximum+1 %zu\n", largest + 1);
    assert(!too_big);
    av_ = state; heap_break = mark; memcpy(arena, saved, sizeof(arena));
    ++checks;
    return largest;
}

static void reset(size_t offset, size_t limit) {
    begin = heap_break = offset;
    end = limit;
    pvr_int_mem_reset();
}

int main(void) {
    unsigned char *p[64];
    size_t n = 0;
    reset(0, sizeof(arena)); check();
    while(n < 64 && (p[n] = pvr_int_malloc(8192))) {
        memset(p[n], (int)n, 8192); ++n;
    }
    for(size_t i = 0; i < n; i += 2) pvr_int_free(p[i]);
    assert(check() < 16384);
    for(size_t i = 1; i < n; i += 2)
        for(size_t j = 0; j < 8192; ++j) assert(p[i][j] == i);
    pvr_int_free(p[1]);
    assert(check() >= 16384);
    for(size_t shift = 0; shift < 128; shift += 32) {
        for(size_t tail = 0; tail < 4200; tail += 37) {
            reset(shift, 65536 + tail);
            check();
            void *small[1024] = {0};
            for(size_t i = 0; i < 1024; ++i)
                small[i] = pvr_int_malloc(1 + (i * 37u) % 90);
            for(size_t i = 0; i < 1024; ++i)
                if(i % 13 != 9) pvr_int_free(small[i]);
            check();
        }
    }
    for(size_t limit = 4000; limit <= 8300; limit += 17) {
        reset(32, limit);
        check();
        void *blocks[260];
        size_t count = 0;
        while(count < 260 && (blocks[count] = pvr_int_malloc(1)))
            ++count;
        check();
        if(count > 6) {
            pvr_int_free(blocks[3]);
            check();
            pvr_int_free(blocks[4]);
            check();
        }
    }
    printf("%zu read-only snapshots matched actual largest and largest+1 admissions\n", checks);
    return 0;
}
