# Standalone PTX1 texture archives

Use a standalone archive for sprites, UI or shared textures. It needs no
model. The same bytes work as an AFS member or a file. For example, from the
repository root with the host tools built, run

```sh
utils/pvrtex/pvrtex-libvq -i wall.png -o wall.dt -f rgb565 -c 64
utils/pvrtex/pvrtex-libvq -i icons.png -o icons.dt -f pal4bpp
python3 utils/pvrtex/ptx.py level.ptx 7=wall.dt 19:4=icons.dt
addons/libkosdec/libAFS/.build/host/afs pack game.afs level.ptx
```

Use a new output path. Each argument gives a unique ID (0–8191), an optional
palette bank and a DcTx file from either pvrtex frontend. Indexed images need
a bank and the matching `.dt.pal` file. PAL4 banks 0–63 and PAL8 banks 0–3
share 1024 entries. Choose disjoint ranges for different simultaneous palettes.
The packer preserves encoded bytes including compact VQ indices. Partial
textures and compressed stride are unsupported.

PAL4 and PAL8 VQ mip chains stay compressed in PTX1 and AFS. Choose the
residency layout when initializing the surface prototype.

- `pvr_chunk_texture_image_surface_init` keeps the Flycast fallback. It expands
  each chain once on upload into twiddled palette indices. In Flycast the
  PAL4 2×2 and 1×1 levels differed from the reference despite correct VRAM
  readback.
- `pvr_chunk_texture_image_surface_init_native` keeps the packed codebook and
  indices in VRAM. This path is experimental. Hardware sampling offsets still
  need verification and Flycast expects different offsets.

For both paths size VRAM from the prototype's `byte_size`, use separate caches
for different layouts and upload with `PVR_TXR_TRANSFER_CPU`. Packed archive
chains require padding or expansion, so SQ, DMA and async return `ENOTSUP`.

## Load by ID

Include `<dc/pvr_texture_archive.h>`. For AFS, also include `<kosdec/afs.h>`
and link libAFS. Get a member by ordinal or name. The reader below keeps
every position relative to the selected member.

```c
static ptrdiff_t read_member(void *ctx, uint64_t pos, void *dst, size_t n) {
    struct kosdec_afs_member *member = ctx;
    size_t used;
    if(pos > member->bytes ||
       kosdec_afs_read(member, pos, dst, n, &used) != KOSDEC_AFS_OK)
        return -1;
    return used;
}
```

1. Call `pvr_txr_archive_open(&archive, read_member, &member, member.bytes,
   directory, capacity, &needed)`. Passing NULL and zero for the workspace
   returns ENOSPC and the size needed. A standalone file uses a seek/read
   callback and its exact size. Keep the source and directory immutable.
2. Use `pvr_txr_archive_find` for metadata or `pvr_txr_archive_get` to enumerate.
   On a cache miss, `pvr_txr_archive_read(&archive, 7, staging, bytes, &entry)`
   reads one image synchronously and checks its CRC. Use `entry.image.data_size`
   from the metadata to size staging.
3. Initialize a surface prototype with `pvr_chunk_texture_image_surface_init`.
   Use separate [residency caches](pvr-texture-residency.md) for different
   layouts and distinct cache keys across archives. Reserve a matching slot.
   For indexed images, select ARGB8888, retire previous users of the bank,
   apply the palette with `pvr_txr_archive_apply_palette` and bind `entry.bank`.
4. When staging and image lengths are 32-byte aligned and no padding or
   expansion is needed, use `pvr_txr_archive_upload_async`. Otherwise use
   `pvr_chunk_texture_image_upload` with `PVR_TXR_TRANSFER_CPU`. For async
   uploads, keep staging and the destination alive until terminal completion,
   including after a timeout. Destroy the completed request.
   Publish the slot on success. Abort a reservation on submission failure or
   terminal failure. Unpin after the last render using it retires.

## Layout and checks

PTX1 offsets are archive-relative. The 64-byte header and sorted 32-byte
entries retain their existing format. The streamed reader checks the header,
directory, layouts and ranges up front, then checks each requested image.
The original whole-section validator also checks the aggregate data CRC.

If present, the gap before the data region contains `PAL1`, a little-endian
CRC32 of the rest of the gap, and one 8-byte descriptor per texture in table
order. Each descriptor contains the 32-bit offset from PAL1, 16-bit color
count, 8-bit bank and one zero byte. Non-indexed descriptors are zero.
Little-endian ARGB8888 arrays follow in order with zero padding to 32 bytes.

Run `gmake -C utils/pvr-chunk-texture-asset-test test-archive` for the host
round trip. With the Dreamcast environment active and KOS rebuilt, the
`archive-dreamcast` target builds `.build/archive-test.elf` for VRAM readback.
