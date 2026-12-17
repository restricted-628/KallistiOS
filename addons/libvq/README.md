# libVQ

A host library for cooking Dreamcast texture payloads. Build with
`gmake -C addons/libvq` and test with `gmake -C addons/libvq test`.
Include `vq_encode.h` and link with `libvq.a` and the math library.

- `vq_encode_texture` takes RGBA8 images and returns a packed PVR payload
  and, for indexed formats, a separate palette. It supports uncompressed,
  full VQ and high-index compact VQ output, and original and alternate
  trainers. Call `vq_texture_free` to release the result.
- Input can also be BGRA8, RGB8 or BGR8, with optional inversion of a
  supplied alpha channel. For compressed direct-color textures,
  `measure_rms` compares decoded hardware colors against the input to
  compression (after resize, mip generation and dithering).
- The default distance preserves the existing tool behavior. Opt-in
  weighted and frequency-aware metrics favor green and low-frequency
  detail, respectively. These metrics are independent implementations.
  Gamma transforms are not combined with the opt-in metrics. The optional
  direct-color locality order permutes records and indices without changing
  any samples; it is separate from grouped order and has no measured speedup.
- `vq_vqf_size` queries a legacy .VQF file size without training and rounds
  the book count for the encoder. `vq_vqf_write` writes its 12-byte header
  followed by the high-index payload. Skip the header for hardware upload.
- Supply every mip level largest-first for exact authored inputs, or choose
  a generator: legacy fast/quality, alpha-weighted 2x2 or 4x4, or a Fourier
  low-pass with wrap or reflected edges. The latter filters are independent
  implementations with no SDK byte-parity guarantee.
- For the older straight-channel box filter, select `VQ_MIP_LEGACY`
  (`--mipmap=legacy`). For legacy representative rounding, select
  `legacy_vector_quantization` (`--vq-vector-rounding`). The latter
  carries color error across each 2x2 vector before packing 1555, 565,
  or 4444. These are individual stages, not a full compatibility preset.
- `legacy_training` (`--vq-legacy-train`) is an experimental initializer
  using legacy feature coordinates, covariance-axis splits and one packed
  representative update. It accepts direct-color or YUV422 VQ with no,
  half, or full block error diffusion and weights smaller mips during
  partitioning. Pair it with `--mipmap=legacy` for the original box filter.
  Regression tests cover twenty-nine complete files from synthetic R11b
  VqCalc2 and VqCalcGrouped inputs, including generated and supplied mips,
  both dither strengths, both group modes, a full 256-entry codebook,
  a 256x256 mip chain, and the RGB565 YUV mip tail.
  Degenerate output padding and untested inputs are not covered by that
  byte-parity claim. With `--vq-rms`,
  legacy training also reports the pre-update fit RMS separately.
- Grouped VQ accepts an RGB group map with the color image. For mipmapped
  YUV, the final RGB565 word for the 1x1 level uses a dedicated last book slot,
  outside the group counts.
- `vq_encode_private_palette` takes an indexed image and a caller-packed
  16-bit palette, producing the fork's private VQ palette representation
  without allocating a global PVR palette.

Use `vq.h` for lower-level training or book partitioning:

- `vq_train_u8` takes packed byte vectors and returns a byte codebook and
  zero-based indices. If the distinct vectors fit, training preserves them
  exactly. Otherwise it splits clusters along an estimated principal axis,
  then refines the representatives against squared byte error.
- `vq_train_grouped_rgb` takes four RGB texels and four **group IDs** per
  input vector. Use it when group boundaries matter more than color error.
  It returns a reordered book, remapped indices and the entry count per group.
- `vq_partition` reorders an existing book without changing which record each
  input vector selects. Use base `256-k` for compact high-index books.

Group IDs are metadata, **not** texture palette indices. In PAL4/PAL8 VQ
each physical codebook entry holds packed palette indices and rendering uses
a separate color palette. Non-mipmapped PAL4/PAL8 textures use native VQ.
For experimental native mip chains use `pvr_txr_surface_alloc_vq` with
`codebook_bytes / 8` physical slots and mipmapping enabled. Pass the exact
payload length to `pvr_txr_surface_upload` with `PVR_TXR_TRANSFER_CPU`.
For Flycast use a mipmapped twiddled surface and expand once with
`pvr_txr_surface_upload_indexed_vq_mips`. [PTX1 archives](../../doc/pvr-texture-archives.md)
support both choices.
The standalone grouped trainer counts all supplied slots. The texture
encoder owns the YUV mip tail.

Trilinear sampling uses the same cooked mip chain. The renderer owns both
trilinear pass modes and their blend and depth state. This library does not submit either pass.

`vq_shared.h` contains an experimental, lossless RGB565 packer. It merges
only referenced, identical eight-byte vectors. It reuses one book across
independent nonmipmapped index streams and emits already-biased view
descriptors. Upload through the group because a view's nominal book can
include another view's index data. `min_vram_offset` describes placement.

On Dreamcast, compile `vq_shared.c` and `vq_shared_dc.c` into the
application. `vq_shared_dc_open` validates all ranges and indices, makes
one synchronous copy into one VRAM allocation, and falls back to reserving
the prefix only when the actual address needs it. The source asset may
then be released. In each scene, obtain read-only header bindings with
`vq_shared_dc_sample`, submit all sampled groups together with
`vq_shared_dc_finish`, and retire them on the matching COMPLETE ticket.
Do not cache those addresses across scenes or edit a live book. This
first owner allows one outstanding render per group; uncertain submission
keeps the allocation pinned. The comparison test is
[vq_shared](../../examples/dreamcast/pvr/vq_shared). Physical rendering and
cache behavior need a retail test.

Use `pvrtex -i image.png -f rgb565 -o image.rawvq` in place of
`vqenc -t image.png`. Use `.kmg` for a KMG header. The `.vq` suffix
in pvrtex retains its existing DTEX meaning.

Both `pvrtex` and `pvrtex-libvq` link the library in a configured KOS
environment. The CLIs own file ingest and containers; `pvrtex-libvq` selects
the alternate trainer without changing palette generation or file packing.
An output filename ending in `.vqf` selects legacy export; `--vq-rms`
reports error from the packed direct-color VQ result.
The alternate trainer uses a fixed refinement budget; the normal tool's
quality parameter does not tune it. Grouped RGB is a library API, not a CLI
mode. To check compact files against source pixels, run
`python3 addons/libvq/texture_test.py utils/pvrtex/pvrtex-libvq`.
To test full and compact PAL4/PAL8 files with generated or supplied mipmaps,
run `python3 utils/pvrtex/approvaltest/pal-vq-mips.py utils/pvrtex/pvrtex-libvq`.
