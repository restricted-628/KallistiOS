# KOS Video (KVX)

KVX is an independent 640×448, 30 Hz picture codec with continuous stereo
48 kHz Yamaha ADPCM. It uses its own `.kvx` container. The host uses
libVQ to train a YUV book and a dictionary of larger patterns. The SH-4
expands bounded blocks to a twiddled PVR texture, not a linear framebuffer.

## Try it

From this directory with GNU make, Python 3 and host LZ4 development files:

```sh
gmake host test sanitize
.build/native/kvxenc frames.yuv stereo.s16le movie.kvx 21800
.build/native/kvxcheck movie.kvx decoded.yuv
gmake example
```

Override CPPFLAGS and HOST_LZ4 for nonstandard host headers and libraries.
Use planar 8-bit YUV420p and exactly 1,600 stereo PCM16LE pairs per picture.
Use fresh output paths. The optional video byte target (4,096–24,000,
default 20,992) is soft: the base may exceed it. Audio and headers cost
extra. Append `--color` to give each U and V error twice the default
weight during pattern selection and corrections, trading some brightness
detail for fewer color errors. Playback is unchanged.
The optional checker output is reconstructed YUV420p before PVR
filtering, not a captured display.

The example requires an initialized fork SDK with liblz4. It reads
`/cd/MOVIE.KVX` by default. START skips. After a path, select 0 (plain),
1 (textured background with masked margins), 2 (three quads), or 3
(background with two overlays). The overlays approximate a mild vertical
filter using two half-texel offsets. Test timing and sampling on target.

One serialized owner supplies a fresh contiguous direct ISO9660 descriptor
and 32-byte aligned cache in positive multiples of 32 KiB. Call
`kvx_disc_init`, `kvx_open`, then `kvx_poll` (0 continue, 1 end, -1 error).
On end, skip or error retry `kvx_close` until successful, then
`kvx_disc_close` until retired before releasing the cache and descriptor.
Uncertain submission pins the session. There is no seeking or error concealment.

## Interleaved layout

Both layouts are KVX. The four-byte signatures identify incompatible audio
layouts, not release numbers. The interleaved layout uses little-endian
fields, reflected ZIP CRC-32 and no padding or trailing records.

- Header: `KVX2`, u16 width/height, u32 fps, sample rate, tick count and
  total file bytes, `YA4S`, u32 CRC over bytes 0–27 then the lead audio.
- Lead: first min(16, tick count) audio ticks. Each stereo pair is a byte,
  left high nibble, right low. Split successive samples low first per
  channel. Never restart prediction at tick boundaries.
- Tick i: u32 video bytes with opcode in high byte, u16 stored base bytes,
  u16 correction count, u32 CRC over first eight bytes then body. Body:
  1,600 audio bytes for tick i+16 when present, then up to 24,000 video bytes.
- Opcodes 0/1: raw or raw-block LZ4 base, exactly 20,992 bytes expanded.
  First 2,048 bytes are 256 YUV422 2×2 PVR vectors; next 1,024 bytes
  define 256 patterns of four vector indices. The remaining 17,920 bytes
  select a pattern per 4×4 cell, in 10×7 raster tiles of 64×64 pixels,
  Y-first Morton within each tile. Corrections follow the stored base:
  strictly increasing u16 cell ordinal and four replacement indices.
- Opcode 2: hold prior picture, zero video bytes, base and corrections.
  Opcode 3: raw LZ4 block expanding directly to the 91,136-byte upload
  including book and twiddle gaps, no corrections.

One 1024×512 VQ surface costs 130 KiB; the active rectangle requires
only the first 89 KiB uploaded. Holds need no upload. The sample also uses
384 KiB disc cache and two 8 KiB AICA rings, excluding player, drivers,
framebuffers and TA storage.

## Banked layout: direct audio (experimental)

With this fork's direct GD-ROM driver, repack an interleaved KVX file:

```sh
gmake banked
.build/native/kvxbank movie.kvx banked.kvx
python3 tests/bank.py movie.kvx banked.kvx
```

Use `play-banked.elf` with the repacked file at `/cd/MOVIE.KVX`. For a
consumer, compile with `-DKVX_BANKED`, call `kvx_open_banked` in place of
`kvx_open`, and link `libKVX-banked.a` before liblz4 and KOS. Do not mix
player variants or link another gdstream object. The sample initializes
direct-only streams with `snd_stream_init_ex(2,0)`. In a shared service,
configure at least 16 KiB/channel if allocating a separation buffer.
Use a contiguous retail direct ISO file and a 384 KiB cache. The player
rejects groups larger than the cache. No automatic staged fallback.

Opening reads metadata. One ordinary thread polls frequently; an audio
poll **can block** for a protected transfer. Never run it from an IRQ or
a fiber that must not block. The player primes both halves after the first
video group, then advances by the observed channel-zero sample position.
A missed window, stalled clock or read failure stops playback; no replay.
EOF is the first observed crossing of the logical frame count, not a
sample-accurate physical key-off. Keep polling through final presentation.
Use the same close and disc retirement sequence as the interleaved player, including on skip.

The host preserves picture payloads and source ADPCM nibbles. Stereo banks
are 8 KiB left then 8 KiB right, low nibble first. Each spans 16,384
stereo frames. One padded tail plus a guard bank keeps the predictors
running toward silence. The sound ring occupies **32 KiB ARAM** instead
of 16 KiB. There is no 50 KiB player audio queue. The schedule uses
8 bytes per group plus 4 in main RAM, excluding driver state.

- Same header with magic `KVX3`. Header CRC covers bytes 0–27 then
  N video group lengths and N+1 audio CRCs (all u32), padded to a sector
  after the CRC-covered directory. N = ceil(ticks × 1600 / 16384).
- Physical order: directory, V0, A0, A1, then Vg and A(g+1) for g=1..N−1.
  Each Vg holds the pictures starting in bank g. Record CRC covers the
  first eight bytes and picture only. Group lengths exclude sector padding.
  A final group can be empty. Bank N is the guard.
- Audio CRCs are for **offline verification**. Live direct DMA bypasses the
  CPU cache; check the authored image before use. The player validates
  directory, picture records, request sizes and retirement, not live audio CRCs.
  Physical drive timing, AICA output and coexistence with other streams still
  need target validation.
