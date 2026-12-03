# Shared VQ sampling check

Two different 32×32 RGB565 textures sample one physical 64-entry book in
the same scene. Their header addresses differ by 256 bytes and their
index biases are 192 and 160. Neither view owns the memory. The example
uploads the payload once and waits for the tracked render to complete
before readback or release.

Build with `gmake` in a configured Dreamcast environment. Run
`vq-shared.elf` on a retail Dreamcast with console output. The guest
compares all 2,048 RGB565 pixels with a render using separately backed
compact books, once for nearest and once for bilinear. Both runs must
print zero differences. The nonblank and distinct-map checks reject an
empty render or a duplicated image as the reference.

The shared payload is 1,024 bytes vs. 1,536 for the two private cook
payloads. The standalone shared allocation also reserves a 1,536-byte
prefix to make the fictitious bases valid anywhere in VRAM. This is not
a timing test or a claim about savings in a particular allocator.
