# KOSdec

KOSdec groups independently linkable Dreamcast media components:

- [libADX](libADX/README.md): ADX codec and Dreamcast middleware for KOS Experimental.
- [libSFD](libSFD/README.md): managed movie input, video decoding and presentation, with optional synchronized ADX playback.
- [libDuck](libDuck/README.md): standalone DK3 stereo and DK4 mono/stereo ADPCM to PCM16.
- [libTM2X](libTM2X/README.md): Duck TrueMotion 2X AVI, with optional libDuck audio, asynchronous direct ISO/AFS input and PVR/AICA playback.
- [libKVX](libKVX/README.md): experimental KOS Video (KVX), with two-level VQ, bounded LZ4 blocks and native Yamaha ADPCM.
- [libAHX](libAHX/README.md): incremental mono AHX decoding and streaming PCM16.
- `libMP2`: [MPEG-1 Audio Layer II](libMP2/README.md) to PCM16, with incremental input.
- [libAFS](libAFS/README.md): bounded archive reader, resident partition lookup, sparse overlays and host authoring.
- [libACX](libACX/README.md): ordinal archive reader, plus host packing and extraction tools.
- `tools`: host ADX asset compatibility checker.

libADX provides incremental float decoding, repeat and release,
buffered file and direct-disc input, ACX/AFS lookup, stream joints, and a
fiber-fed player. Checked playback is qualified for the profiles in the
[libADX guide](libADX/README.md); stock KOS integration and retail device
behavior remain unverified.

See [Copyright and licenses](PROVENANCE.md) for contributor and dependency notices.

## Build the current component

Initialize the fork's pinned SH4ZAM submodule and source the isolated checkout's
KOS build environment, then run from this directory:

```sh
make sh4
make test
make sanitize
make install PREFIX=/path/to/isolated/addons
```

For KVX, use `make kvx` for the SH-4 library or `make kvx-host kvx-test`
for the host tools and tests. `make kvx-example kvx-banked` builds the
interleaved and direct-audio examples. See [libKVX](libKVX/README.md)
for LZ4 requirements, repacking and playback.

SH-4 builds default to `-O2`. GCC builds the MPEG and TM2X picture decoders
at `-O3` and enables at most two-way loop unrolling in the ADX predictor. An explicit
`SH_CFLAGS` replaces these optimization defaults. Keep strict floating-point
options, including disabled contraction; ADX requests FMAC explicitly.
Use a fresh build directory when comparing flags. For example, to omit
SH4ZAM debug assertions in a release build while retaining per-file tuning:

```sh
make -C libSFD sh4 BUILD=.build/release SH_CC='kos-cc -DNDEBUG'
```

For TrueMotion, use `make tm2x`, `make tm2x-test tm2x-sanitize`,
`make tm2x-examples` and `make tm2x-install PREFIX=/path/to/addons`.
The bundle includes libDuck and libAFS. For audio alone use `make duck`,
`make duck-test duck-sanitize` and `make duck-install PREFIX=/path/to/addons`.
The default targets still build ADX.

Use `make tools` and `tools/.build/adxcheck FILE...` to validate a port's standalone
ADX assets against the current decoder before target playback. See
[`tools/README.md`](tools/README.md) for JSON results and validation limits.

For Dreamcast-era archives, the opt-in [libAFS component](libAFS/README.md)
provides bounded ordinal and name lookup, resident partitions and sparse overlays.
`make -C libAFS host` builds the `afs` command for inspecting, extracting,
packing and repacking archives, including authoring from ordered file lists.

The independent [libACX component](libACX/README.md) provides bounded ordinal
access and a host tool for ordered packing, listing and extraction. Build it with
`make -C libACX host`.

The SH-4 archive is `libADX/.build/sh4/libADX.a`. Installed consumers include
`<kosdec/adx.h>`, `<kosdec/adx_memory.h>`, `<kosdec/adx_stream.h>` or
`<kosdec/adx_file.h>`; buffered PCM uses `<kosdec/adx_pipe.h>`, cross-thread controls use
`<kosdec/adx_service.h>`, audio playback uses `<kosdec/adx_player.h>`, sequences use `<kosdec/adx_sequence.h>`, direct disc uses `<kosdec/adx_disc.h>` and indexed inputs use `<kosdec/adx_index.h>`. Link `-lADX` using the destination's include/library paths.
The codec/memory/stream objects have no SFD, audio-device, file-service or
scheduler dependency. The optional file and disc objects pull in only their respective transport APIs.
A native fiber/disc decode exerciser is available in `libADX/examples`; it is
separate from the archive and requires the fork's configured fiber provider.
An optional `make -C libADX audio-example` target demonstrates the public player
API with direct-disc input. Read its one-start, retained-sound and stereo-split
limits before integrating a port. The player never initializes global sound.
Host archives are test-only primitive emulation and are never installed.
No aggregate addon build defaults are changed.

See [libADX's contract](libADX/README.md) before using it. The public API is
experimental, namespaced `kosdec_adx_*`, and is not a legacy ABI replacement.

The opt-in [libSFD player](libSFD/README.md) builds independently with
`make -C libSFD sh4`; it does not change the ADX-first default targets.

The opt-in [libAHX decoder](libAHX/README.md) builds with
`make -C libAHX sh4`. FIPR synthesis is the default and
`AHX_SYNTH=fmac` selects ordered FMAC.
