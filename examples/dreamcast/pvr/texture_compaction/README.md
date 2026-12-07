# Managed texture compaction

Build with `gmake` and load `texture_compaction.elf`; it needs no asset disc.
The example renders an RGB565 pattern, leaves a hole in a private texture
heap, compacts it, then rebuilds the texture header from a new sampling view.
It compares 4,096 rendered pixels before and after the move. Success prints
`RESULT: PASS VRAM compaction 4096 RGB565 pixels`.

Do not cache the VRAM address across a move. Keep a sampling view pinned
through render completion. The ordinary PVR allocator is not compacted.
See [the public texture heap header](../../../../kernel/arch/dreamcast/include/dc/pvr/pvr_texture_heap.h).
