# libVQ

An optional C11 vector quantizer for offline asset tools. Build the archive with
`make -C addons/libvq` and run its unit tests with `make -C addons/libvq test`.
Include `vq.h` and link with `libvq.a` and the math library.

- `vq_train_u8` takes packed byte vectors and returns a byte codebook and
  zero-based indices. It splits clusters along an estimated principal axis,
  then refines the representatives against squared byte error.
- `vq_train_grouped_rgb` takes four RGB texels and four **group IDs** per
  input vector. Use it when group boundaries matter more than color error.
  It returns a reordered book, remapped indices and the entry count per group.
- `vq_partition` reorders an existing book without changing which record each
  input vector selects. Use base `256-k` for compact high-index books.

Group IDs are metadata, **not** texture palette indices. In PAL4/PAL8 VQ
each physical codebook entry holds packed palette indices and rendering uses
a separate color palette. The fork's private-palette layout is a separate
facility; the addon does not change that representation or its upload path.
Encoding PAL4/PAL8 VQ files does not imply the checked runtime surface
constructors accept them. Grouped training counts all supplied book slots;
it does not reserve or emit a special YUV mip-tail entry.

To try the trainer in the existing texture tool, build
`gmake -C utils/pvrtex pvrtex-libvq` in a configured KOS environment. Use
`pvrtex-libvq` in place of `pvrtex` with the same texture arguments. This
changes texture codebook training, not palette generation or file packing.
The alternate trainer uses a fixed refinement budget; the normal tool's
quality parameter does not tune it. Grouped RGB is a library API, not a CLI
mode. To check compact files against source pixels, run
`python3 addons/libvq/texture_test.py utils/pvrtex/pvrtex-libvq`.
To test full and compact PAL4/PAL8 files with generated or supplied mipmaps,
run `python3 utils/pvrtex/approvaltest/pal-vq-mips.py utils/pvrtex/pvrtex-libvq`.
