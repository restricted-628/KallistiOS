# Shared VQ sampling check

Two different 32×32 RGB565 textures sample one physical 64-entry book in
the same scene. Their header addresses differ by 256 bytes and their
index biases are 192 and 160 (the packer may put either texture first).
It uses the libVQ packer and production group owner. Neither view owns
the memory. The group is pinned from header creation through the exact
render-completion ticket, and the test checks a refused early close.

Build with `gmake` in a configured Dreamcast environment. Run
`vq-shared.elf` on a retail Dreamcast, or boot a CDI made from it with
`mkdcdisc -e vq-shared.elf -o vq-shared.cdi -n "Shared VQ Comparison"`. The guest
compares all 2,048 RGB565 pixels with a render using separately backed
compact books, once for nearest and once for bilinear. Both runs must
print zero differences. The nonblank and distinct-map checks reject an
empty render or a duplicated image as the reference. A swapped-half
render and a return to normal reject stale readback from the reused target.
Capture waits two test-only VBlanks after COMPLETE for emulator readback;
these waits are not part of the owner contract. The screen reports PASS
or FAIL and waits for START. Detailed counts are printed on the console.

In Flycast enable **Copy Rendered Textures to VRAM** for this check. With
the option disabled both readbacks can be blank and the test will fail.

The shared payload is 1,024 bytes vs. 1,536 for the two private cook
payloads. The guest prints actual reserved bytes, including the
1,536-byte fallback prefix if needed near the bottom of VRAM. This is
not a timing or hardware-cache benchmark.
