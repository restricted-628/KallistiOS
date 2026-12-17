#include "../src/audio.h"
#include "../src/reader.h"
#include "../src/decode.h"
#include <assert.h>
#include <stdio.h>
#include "../../../../kernel/arch/dreamcast/sound/snd_stream_split.h"

static void clock_test(unsigned frames) {
    static uint8_t data[240*TICK];
    for(size_t i=0; i<sizeof(data); ++i)
        data[i] = (uint8_t)(i*13+17);
    kvx_sound s = {.remaining = frames*TICK};
    unsigned tail = ahead(frames);
    assert(!enqueue(&s,data,tail));
    unsigned sent=0, played=0;
    for(unsigned i=0; i<frames; i++) {
        /* Playback consumes TICK pairs per picture; prefill, then half-ring polls. */
        if(s.remaining) {
            assert(!enqueue(&s,data+tail,TICK));
            tail += TICK;
        }
        while(sent < played+RING || (!i && sent < 2*RING)) {
            const uint8_t *p = consume(&s,RING);
            assert(p && !s.fault);
            for(unsigned j=0; j<RING; j++,sent++)
                assert(p[j] == (sent < frames*TICK ? data[sent] : (sent&1 ? 0x88 : 0)));
        }
        played += TICK;
    }
    assert(played == tail && !s.remaining && sent >= tail);
}

int main(void) {
    for(unsigned i=1;i<=240;i++) clock_test(i);
    kvx_sound empty = {.remaining=TICK};
    assert(!consume(&empty,RING) && empty.fault);
    uint8_t input[] = {0x12,0x34,0x56,0x78}, left[2]={0}, right[2]={0};
    snd_stream_split_exact(4,input,left,right,4);
    assert(left[0]==0x31 && left[1]==0x75 && right[0]==0x42 && right[1]==0x86);
    assert(~update(~0u,(const uint8_t *)"123456789",9) == 0xcbf43926u);

    static uint8_t scratch[BASE_BYTES], body[BASE_BYTES+12], h[RECORD];
    static kvx_texture tex;
    kvx_op op;
    put32(h,BASE_BYTES);
    put32(h+4,BASE_BYTES);
    assert(!parse(&op,h,0));
    memset(body+BOOK,0x9a,PATTERNS);
    assert(!reconstruct(&tex,scratch,&op,body));
    unsigned visited[87]={0};
    for(unsigned i=0;i<TILES;i++) {
        unsigned slot=tile_slot(i);
        assert(slot<87 && !visited[slot]++);
        assert(tex.cells[slot*TILE+255]==0x9a9a9a9au);
    }
    put32(h,BASE_BYTES+12);
    put32(h+4,BASE_BYTES+(2u<<16));
    assert(!parse(&op,h,1));
    assert(reconstruct(&tex,scratch,&op,body)); /* duplicate correction */
    put32(body+BASE_BYTES+6,CELLS);
    assert(reconstruct(&tex,scratch,&op,body));
    put32(body+BASE_BYTES+6,CELLS-1);
    assert(!reconstruct(&tex,scratch,&op,body));
    assert(!tex.cells[87*TILE-1]);
    put32(h+4,0);
    put32(h,HOLD<<24);
    assert(parse(&op,h,0) && !parse(&op,h,1));
    for(int k=PACKED;k<=DIRECT;k+=2) {
        put32(h,(k<<24)|1);
        put32(h+4,1);
        assert(!parse(&op,h,0));
        assert(reconstruct(&tex,scratch,&op,body));
    }
    put32(h,LIMIT+1);
    assert(parse(&op,h,1));
    puts("KVX (interleaved): clock, split, CRC, tiles, LZ4 bounds, corrections and holds passed");
}
