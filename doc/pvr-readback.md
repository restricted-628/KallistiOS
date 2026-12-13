# Holly texture readback

Use `<dc/pvr/pvr_readback.h>` to copy a whole stored texture to main RAM
between scenes. This is an opt-in Dreamcast path, not a replacement for
`pvr_txr_surface_readback()`. The latter still copies on the CPU. Uploads
still use channel 2. No SH4DER driver or private scene hooks are required.

For a completed render target, pass the writing ticket, a separate 32-byte
aligned P1 buffer and the exact surface byte count (a multiple of 32):

```c
pvr_readback_id_t id;
if(pvr_readback_begin(&surface, &writer, pixels, surface.byte_size, &id) == 0) {
    int rc;
    while((rc = pvr_readback_poll(id)) == 0)
        thd_pass();
    /* 1: use pixels. -1/EIO: retired, discard pixels.
       Other errors: keep both buffers and resolve ownership first. */
}
```

The ticket must describe this target and pitch; admission checks COMPLETE,
not DISPLAYED. Pass NULL only for an already idle non-rendered texture.
Use one owner thread and drain earlier access first. Do not issue raw SQ,
external transfers, or render work while the request is outstanding.
A missed deadline is not cancellation: keep polling the same ID. A pending
request blocks PVR shutdown; process exit refuses teardown before destructors.

For a movable texture, first retire its upload or render pin. Use
`pvr_texture_heap_readback_begin(heap, handle, dst, bytes, &id)` and the
same poll. Only that texture is pinned. While its readback is pending,
the same thread may call `pvr_texture_heap_compact_step()` to move other
textures into disjoint holes. Apply every returned handle change as usual.
The source cannot move or be reused until the final poll. The compactor
uses CPU copies, not a second DMA request.
Readback includes the stored codebook and mip levels without untwiddling;
compact VQ reads from storage, not the biased texture address.

## Checks

- Host: `make -C utils/pvr-texture-heap-test test` drives the actual owner
  with controlled register, cache and IRQ boundaries.
- Dreamcast: build the `readback` target in
  [sh4der_world](../examples/dreamcast/pvr/sh4der_world) for two Compact
  RTT comparisons and [texture_compaction](../examples/dreamcast/pvr/texture_compaction)
  for relocated full VQ, compact VQ and twiddled bytes. Run the resulting
  `sh4der-readback.elf` and `heap-readback.elf` and check the serial output.
  These are correctness tests, not throughput measurements.
