# KOS Experimental iteration changelog

Copyright (C) 2026 Daniel Fairchild (portions adapted from the upstream PVR list-group work).

This complements, and does not replace, upstream `doc/CHANGELOG.md` or Git
history. Start of maintained iteration records: 2026-10-01. Earlier chat
iterations cannot be reconstructed completely from commit messages. The local
control folder contains a generated index of pinned published-branch history;
it is a historical index, not evidence that those changes passed tests.

## 2026-12-17 — KOS Video (KVX)

- Add opt-in KOSdec libKVX, host encoder, checker, bank repacker and
  Dreamcast examples. Both layouts use VQ pictures and Yamaha ADPCM.
- The banked player streams audio directly from disc into AICA RAM,
  stops at logical EOF and does not restart on underrun. Ordinary looping
  streams are unchanged. Retail playback timing remains unverified.

## 2026-12-17 — SH4DER and KOSMOS Maths

- Advance SH4DER from `7ec21f87` to `b61c48de` and KOSMOS Maths from
  `c5f875af` to `026cad78`. Preserve triangle winding when a clipped strip
  restarts on an odd triangle. Expose mesh, lighting and two-bone seam
  helpers while keeping scene and DMA ownership in KOS.

## 2026-12-17 — Compact skeleton transforms

- Update SH4ZAM from `f3c3c017` to `039c904d`. Compose normalized joint
  rotations, translations and scales directly in XMTRX and store the compact
  affine result. Rebuild consumers of the inline headers.

## 2026-12-17 — Direct GD-ROM audio playback

- Add opt-in double-buffered playback from a FAD, an ISO9660 range or a
  libAFS member. Loop banked PCM16, PCM8 and native AICA ADPCM. Check both
  playheads before live refills and restart after a missed write window.
- Add a generated three-format playback probe. Retail timing remains open.

## 2026-12-17 — Direct GD-ROM DMA to AICA

- Queue whole loads and reservation fills, or drain a direct READ2 session
  into unpublished wave RAM. Retain the G2 exclusion and FIFO drain through
  every transfer. The direct-aica example checks callbacks, data and guards.

## 2026-12-17 — libVQ indexed mipmaps

- Preserve compact and full PAL4/PAL8 VQ mip chains in PTX1 and AFS. Expand
  them on CPU upload into ordinary twiddled palette textures in VRAM.
- Add opt-in compressed residency for indexed VQ mipmaps. Keep CPU expansion
  as the archive default for Flycast pending native sampling tests on hardware.

## 2026-12-16 — KOS header compatibility

- Restore the four-button `MOUSE_BUTTONS` mask. Mouse snapshots still report
  all eight buttons.
- Use KOS linkage macros for VMU packages and metadata, ADX and the SH4DER
  adapters. Standalone host builds of these headers can add
  `-Iutils/host/include` from the repository root for the declaration macros.

## 2026-12-16 — SH4ZAM fused transforms

- Advance [SH4ZAM](addons/libsh4zam/README.md) from `865d9dd4` to `f3c3c017`.
  Rebuild inline consumers to use the fused translation, Euler rotation and
  scale helpers. The shared host and Dreamcast fixtures check all five orders
  with a projected parent, nonuniform scale and both angle formats.

## 2026-12-16 — Reusable LZ4 Block services

- [Encode and decode independent blocks](addons/liblz4/README.md#persistent-block-workers)
  on persistent fibers sharing an executor. Reuse encoder state and optional
  decoder scratch without allocating for each request.

## 2026-12-16 — Standalone texture archives

- Pack DcTx images and optional palettes into [PTX1 archives](doc/pvr-texture-archives.md).
  Read individual textures from files or AFS members and submit compatible
  images through the existing asynchronous PVR upload and residency APIs.

## 2026-12-16 — Gallery geometry and spline sampling

- Transform and shade each gallery mesh point once per draw. Reuse shared
  rings, seam vertices and the center of each tapered line segment.
- Compute Hermite weights once per four-component spline sample while
  preserving scalar evaluation order. Use SH4ZAM for Compact clip distances.

## 2026-12-16 — Upstream KOS through 59e69be3

- Send queued TCP data when an advancing ACK frees window space. Use the
  dedicated Maple detection frame so device polling can run in the same frame.
- Unlink VBlank handlers before freeing them at shutdown. Keep the fork's
  integer handles, callback ordering, deferred removal and ASIC claim checks.
- Exercise last-in, last-out read locks. Link examples with either ports layout
  and use the existing six-triangle default in Bruce's Balls.

## 2026-12-15 — Compact graphics and animation

- Add per-node flag queries, spline and Bézier sampling, line and plane
  queries, and capsule tests for boxes and convex hexahedra.
- Add projected UVs, intensity lighting, mesh particles, fades and staged
  or banded framebuffer capture. Rebuild callers of `pvr_geometry_sink_t`
  and `pvr_chunk_render_policy_binding_t` because both structures grew.

## 2026-12-15 — SH4ZAM math refresh

- Update SH4ZAM from `a17a33e8` to `865d9dd4`. Rebuild inline consumers.
  Check the exact unit-base specular response and specular saturation
  independently. The quotient argument of `shz_remquof` is now `int *`.

## 2026-12-15 — SH4DER and Compact rendering

- Update SH4DER-PVR from `2e128b0a` to `7ec21f87`, bringing KOSMOS Maths
  from `3e2b2d96` to `c5f875af`. Add Compact sphere culling, subdivision
  and modifier light shafts. Preserve exact near-plane contact handling.
- Use the upstream glow builder with paired KOS uploads. Add per-batch
  byte allowances, nested pauses, an OPB observer and a standalone
  channel 3 upload benchmark. Rebuild add-on consumers for the batch layout.

## 2026-12-15 — Dreamcast scenes and render targets

- Add textured backgrounds, scene regions, deferred presentation, per-pass
  vertex routing, batched YUV conversion and scene filtering. PAL expansion
  and experimental strip buffering are opt-in. The background reservation
  adds 96 bytes per TA bank before alignment.
- Select RGB565, ARGB1555 or ARGB4444 render targets independently of scanout.
  The techniques gallery and four-pass example exercise these scene controls.
  Flycast used the gallery's vertex mask fallback for accumulation blending.

## 2026-12-15 — Dreamcast VQ texture encoding

- Use libVQ in pvrtex and migrate the three vqenc example recipes to raw
  VQ and KMG output. Keep vqenc available for existing builds.
- Add grouped and shared codebooks, supplied mip chains, legacy VQF export
  and an exact-fit path for the alternate trainer. Checked texture surfaces
  accept full and compact PAL4/PAL8 VQ without mipmaps.

## 2026-12-13 — Offline movie authoring

- Add optional host TM2X video and stereo DK4 audio encoders for 30 fps AVI.
  Round-trip generated movies through libTM2X and libDuck, including malformed
  input checks. No change to the installed decoder interface.

## 2026-12-13 — Movie playback and checked audio service

- Let movie players advance checked sound refills cooperatively while retaining
  pending buffers through DMA completion. Exercise busy, retry and stop paths.
- Overlap SFD playback and presentation, optimize dense residual decoding,
  and reduce TM2X reconstruction and read-ahead stalls.

## 2026-12-13 — KOSdec playback and TrueMotion 2X

- Add libTM2X for classic TM2X AVI and libDuck for DK3/DK4 audio, with
  standalone decoders and Dreamcast playback examples. Support asynchronous
  ISO9660 reads, including bounded AFS members, with cooperative read-ahead
  and checked cancellation before cache reuse.
- Service buffered audio during long SFD pictures and presentation waits.
  Expose ADX output service independently of file and title progression.
  Rebuild consumers and remeasure caller-owned workspaces.

## 2026-12-13 — KOSdec video and audio

- Reduce MPEG block processing and reuse chroma across four RGB565 pixels.
  Filtered wide frames no longer use a fixed 320-byte row buffer.
- Decode full ADX groups into contiguous PCM space and halve the AHX
  cosine table. Document [per-file SH-4 build settings](addons/libkosdec/README.md#build-the-current-component).
  Hardware playback timing remains unmeasured.

## 2026-12-12 — Compact Chunk and PVR math

- Share SH4ZAM transforms and billboard checks across host and Dreamcast.
  Route lighting, particle, animation, collision and tile bounds math through
  the pinned APIs. Add a [graphics archive check](doc/sh4zam-consumer-audit.md#graphics-archive-check-2026-12-12)
  for unexpected libm calls while retaining wide-range calculations.

## 2026-12-12 — SH4DER transfer batches

- Add [caller-polled transfer batches](addons/libsh4der/README.md#scheduling-transfers)
  for full images, heap textures, glow pairs and retained RGB565 snapshots.
  Compaction refreshes queued handles. New transfers wait for complete
  scenes; cancellation drains active requests. Console checks are pending.

## 2026-12-12 — Opt-in Holly texture readback

- Add [Holly PVR-DMA readback](doc/pvr-readback.md) for completed render
  targets and movable textures. Keep channel-2 uploads and CPU readback
  as before. CPU compaction can move other textures during readback.
  The two DMA paths are serialized, not run concurrently.
  Hardware comparison targets are provided; console validation is pending.

## 2026-12-12 — SH4DER and KOSMOS Maths

- Advance SH4DER to `2e128b0a` and KOSMOS Maths to `3e2b2d96`. Expose
  short-strip and clipped-fan helpers, vertex math and 4-bit texture
  twiddling through the flat and `kosmaths/` include paths. KOS retains
  PVR DMA ownership. The SH4ZAM pin and build flags are unchanged.
- Add optional Compact cache capture for short strips with near clipping
  and a runtime PAL4 texture adapter for the existing KOS upload path.
  Existing cache draws and cooked textures are unchanged.

## 2026-12-10 — KOSdec movie sizes and playback copies

- Add native 320×224, 352×240, 320×448, 640×448, 320×480 and 352×480
  streaming movie profiles, with separate exact and fractional film clocks on
  the 448-line profiles.
- Preserve ADX pitch quantization without double-precision logarithm and
  exponential calls. Decode complete compressed groups directly from the ADX
  stream buffer; split groups keep their original scratch path.
- Use SH4ZAM for aligned main-RAM picture staging, preserving byte-aligned
  input and render lifetimes. No SDK language or optimization default changed.

## 2026-12-10 — Tile-major clip transitions

- Adapt Daniel Fairchild's clip-change separator from upstream KOS #1594 to
  the five-aperture example. No kernel, DMA ownership or render-ticket ABI change.

## 2026-12-10 — SH4ZAM transfer-size assertion

- Advance the pristine SH4ZAM pin from `f82f2d5b` to `a17a33e8`, including
  Falco Girgis's upstream FPSCR.SZ fix. No local patch or change to release
  flags is required.

## 2026-12-10 — JVS reset and thread-backed POSIX IDs

- Merge official KOS through `60229d9c3`. MIE sends two broadcast resets
  and waits 750 ms before addressing a JVS board.
- `getpid()` now returns the calling thread's ID. Use it instead of
  `KOS_PID`; the process CPU clock still totals all threads. Priority calls
  now operate on scheduler priorities and keep named threads alive during
  lookup and access. They cannot reprioritize idle or discard a mutex boost.

## 2026-12-10 — Makefile-based kos-ports and CMake

- Merge official KOS through `0bc522c5f`. New kos-ports checkouts use
  `$KOS_BASE/sysroot/$KOS_ARCH`; legacy checkouts retain their existing
  include and library paths. Re-source the environment after updating.
  SDK distclean does not remove the ports installation. Includes upstream
  pkg-config fix `60229d9c3` for ports with an absolute installation prefix.

## 2026-12-10 — SH4DER and KOSMOS Maths header update

- Advance SH4DER to `d190519b` with its KOSMOS Maths pin `58661273`.
  Expose the flat Maths header names and preserve existing namespaced
  includes. Keep KOS in charge of rendering and the SH4ZAM pin unchanged.

## 2026-12-06 — SH4DER and KOSMOS Maths pins

- Update SH4DER from `95a36248` to `5b2b36c3` and its KOSMOS Maths
  dependency from `1871c177` to `268f4143`. Keep the existing CPU adapter
  and KOS-owned rendering; the new upstream weather and GPU paths are not linked.

## 2026-12-06 — Upstream Dreamcast header moves

- Merge official KOS through `5b404a5c5`. The Dreamcast DMAC, GDB and MMU
  headers now live under `dc/`; the old `arch/` paths forward with a warning.
  Preserve the fork's checked MMU declarations and startup policy.

## 2026-12-06 — SH4ZAM scalar updates

- Update SH4ZAM from `6b22b851` to `f82f2d5b` for its inline power,
  exponential and special-function changes. Rebuild inline callers.
  No new fast-math policy or hardware timing claim.

## 2026-12-06 — Documentation and runnable examples

- Add a short fork quickstart mapping public interfaces to existing examples
  and their ownership rules. Refresh the media overview, local links and API
  reference inputs.
- Add asset-free AFS member and fragmented MP2 decode examples. Both run on
  the host and build as Dreamcast ELFs. Neither requires disc or sound hardware.

## 2026-12-04 — Upstream VMU reconciliation and guarded SH4DER water

- Merge official KOS through `d335eed24`. The fork already zero-fills
  partial VMU blocks; keep its bounded transaction implementation and
  existing empty-file behavior.
- Update SH4ZAM from `4fb8aa07` to `6b22b851` for the inline
  quadratic-roots optimization. Rebuild consumers against the new headers.
- Update SH4DER from `593bbe30` to `95a36248` with KOSMOS Maths unchanged.
  The native world example uses the new opt-in water-strip adapter to
  drop projected slivers before KOS submission. Other geometry and the
  core render path are unchanged. Hardware appearance remains unverified.

## 2026-12-03 — SH4DER scene and managed texture compaction

- Update SH4DER from `0a2f8175` to `593bbe30` and expose the required
  KOSMOS Maths headers from its `1871c177` pin. SH4ZAM stays at `4fb8aa07`.
- Add a read-only PVR allocator pressure query for the largest allocatable
  aligned payload, alongside aggregate free space. The opt-in texture heap
  moves unpinned surfaces within its own reservation and invalidates cached
  sampling addresses by generation. It does not move general allocations.
- Exercise prepared Compact lighting, projected shadows, camera shake and
  impact effects through KOS-owned submission. The Flycast example preserved
  all 16,384 comparison pixels after moving the managed atlas and rebuilding
  its headers. Physical timing and image checks remain open.

## 2026-12-03 — Upstream KOS example fixes

- Merge official KOS through `869a1eec7`: retain frame pointers at the
  profiling example's link step and add the left-channel PCM16 playback
  example.
- Keep the fork's existing PCM16 splitter unchanged. It already fixes
  stereo channel and sample-pair order and preserves a partial destination
  cache line; upstream's store swap assumes a different register layout.
  No dependency pins change.

## 2026-12-02 — KOSdec movie playback and standalone MP2

- libSFD supports wider pictures, audio-track selection, checked stereo pan,
  and frame stepping while synchronized playback is paused. Rebuild clients
  against the updated libSFD configuration headers.
- Add libMP2 for decoding complete or fragmented MPEG-1 Layer II frames to
  caller-owned PCM16. It is independent of libSFD and the sound device.
- All six KOSdec archives built and linked into a Dreamcast consumer. Combined
  movie playback and the vertical filter's effect on hardware pixels are
  not yet verified.

## 2026-12-02 — G2 DMA startup failures

- Stop peripheral initialization if G2 DMA cannot acquire its resources.
  Default boot now halts before constructors or `main` instead of starting
  an application with unavailable DMA. An explicit peripheral reinitialization
  returns the failure to its caller and releases its sound-memory gate.

## 2026-12-02 — Upstream kernel and graphics dependencies

- Reconcile upstream KOS `6415eaeb` (from common ancestor `9926b70a`),
  including DHCP/TCP fixes, scheduler and newlib changes, and PVR overflow
  statistics. Keep the fork's multipass OPB limit and checked sound queue.
- Update SH4ZAM from `9c2d0d77` to `4fb8aa07`, including the three-light
  dot-product fix, and SH4DER from `63e686b3` to `0a2f8175`. Rebuild
  consumers of inline math; upstream demos do not change render ownership.

## 2026-11-28 — Dreamcast floating-point environment

- Provide a Dreamcast `<fenv.h>` backend for rounding, sticky flags, and
  environment save and restore. Add mode and GNU exception-enable mask
  controls. The hardware arithmetic check remains open; software exception
  raising reports failure for an enabled trap.

## 2026-11-28 — Linked libSFD playback and display controls

- Play consecutive program streams through the managed A/V owner, with
  bounded video read-ahead and timestamp rebasing across same-format audio
  records. The checked mono retained profile supports initial and live
  attenuation on the wider A/V ring.
- Admit the fixed outer movie wrapper before scanning the program stream.
  Add display-filter modes and document the movie quad's relationship to
  the application's PVR clip plane. Mounted input and linked playback
  were exercised in Flycast; physical playback is unverified.

## 2026-11-28 — Native libSFD picture decoder

- Replace the bundled MPEG-1 decoder with an in-tree picture core. Keep
  both SH-4 IDCTs, the supported stream profiles, and the frame loan and
  display-order contracts. The 360-frame synthetic fixture retains its
  decoded plane hash in resident and fragmented streaming modes.

## 2026-11-28 — KOSdec attribution and documentation

- libAHX regenerates its synthesis tables without libSFD. The window
  comes from the MPEG audio standard and the compiled table is unchanged.

- Correct source credits for original KOSdec work and keep third-party
  notices limited to the code and data they cover. Consolidate public media
  documentation around supported interfaces and their limits.

## 2026-11-28 — Managed SFD playback

- The opt-in movie player now supports incremental file and queue input,
  synchronized video and audio, and managed texture presentation.
- Named input recognizes raw MPEG video and mixed program streams. Linked
  raw-video playlists can mix VFS and direct ISO9660 files and archive
  members without restarting the timeline. Linked program-stream audio
  and mounted playback remain unqualified.
- An optional 44.1 kHz mono stream can start at a requested attenuation and
  confirm live volume changes through the retained playback backend. Stereo
  gain, device pan and on-target verification of combined A/V remain open.

## 2026-11-28 — Storage, platform, renderer and toolchain fixes

- Direct GD-ROM now orders command acknowledgements and interrupt clears;
  BIOS and ATA transfers retain G1 ownership until the DMA engine is idle.
  Managed firmware reads share that exclusion. Repeated disc fills can
  target a wave-RAM reservation before the application adopts it.
- BIOS ISO9660 reads leave partial final sectors to the cache. FAT reads
  and writes honor the reserved-sector offset and active or mirrored copies.
- Rendering to a 16-bit texture from a 24/32-bit display restores the
  display pack mode after rendering. The flash settings reader preserves
  split telephone-number fields across block reads.
- The Dreamcast Newlib patch includes `fnmatch` without requiring the
  optional POSIX collation subsystem. Existing toolchains need a Newlib
  rebuild to pick up the change.
- LZ4 uses the pinned upstream v1.11.1 submodule. Initialize the new
  submodule when updating an existing checkout. `LZ4_SH4ZAM_COPY=1` opts
  into SH4ZAM copies; standard copies remain the default.

## 2026-11-27 — Sheltered rain example

- Hide raindrops under an eave without pausing their motion or lifetime.
  The example checks that a surviving drop reappears on its original
  trajectory and that fog changes its color without changing pixel coverage.
  No particle API or renderer changes.

## 2026-11-27 — Closed proxy-shadow example

- Extrude a fixed convex caster under a directional light and submit the
  closed volume through the existing PVR modifier path. The example compares
  its rendered mask with an independently authored volume, including when
  the caster crosses the near plane. No renderer or public API changes.

## 2026-11-27 — Optional SH4DER cone spotlight

- Light ordinary Compact vertices with a prepared cone, finite range and
  distance attenuation. The callback multiplies base RGB and leaves alpha,
  offset color, UVs and geometry intact. The moving-room example checks
  falloff, backfaces and invariance under a rigid change of coordinates.

## 2026-11-27 — Compact joint seam example

- Bind pairs of vertices across two skinned meshes and copy their posed
  positions before drawing. The example tests seven elbow poses without
  changing either mesh's normals or UVs.

## 2026-11-27 — Optional SH4DER two-volume lighting

- Compact draws can prepare up to three directional lights once and route
  their RGB contributions independently to the inside and outside material.
  The vertex callback preserves alpha, UVs, commands and geometry. This
  adapter was first qualified at the packet level.
- Add the routed-lighting example with a host-cooked receiver. Its direct
  PVR and Compact three-light paths produce identical 64×64 RGB565 images
  on the tested Flycast per-pixel renderer; hardware timing is unmeasured.

## 2026-11-27 — KOSdec archive and codec updates

- libADX reads unencrypted v4 mono/stereo streams with signed initial
  predictor histories and one supported embedded loop. Rebuild callers that
  embed the decoder state.
- libAFS adds caller-owned resident partitions, sparse overlays, sector-range
  queries and file-list authoring. Existing member views keep their selected
  source when a partition is detached.
- libSFD skips the dense transform for zero and DC-only blocks. The alternate
  two-matrix transform is fixture-only; the default dense path is unchanged.
  Remove the unused integer video transform from the bundled header.
- Restore Kyle Mayer's copyright notices in the affected libADX and libAHX
  files.

## 2026-11-27 — Fiber Service Executor startup and stop

- Reject detached carriers before startup and register the joinable carrier
  before its first dispatch. Once a service is stopping, new mailbox posts
  fail with `ECANCELED`.
- A partial startup failure preserves the original error and pending work for
  retry. The executor clears child handles before destroying them so a stop
  request cannot act on a retired fiber.

## 2026-11-27 — Standalone ACX archives

- Add an allocation-free SH-4 reader for bounded reads by member number.
  The host `acx` tool packs ordered file lists, lists entries and extracts
  into a fresh directory. Existing libADX playback paths are unchanged.

## 2026-11-27 — Checked graphics math and incremental target builds

- Preserve representable clip intersections and projected coordinates at large
  and small homogeneous scales. Large finite 2D rotations no longer saturate
  the hardware phase conversion; ordinary angles keep the fast path.
- Track inline-header changes in the SH4DER, libSFD, libAHX and libADX target
  builds. No dependency repin or public interface change.

## 2026-11-27 — Public documentation refresh

- Updated integrated branch navigation, file-backed VM and direct DMA coverage.
  Media guides and capability inventories describe native contracts and their
  limits. Documentation only; no ABI, firmware or dependency update.

## 2026-11-27 — Wave-RAM reservation and orderly shutdown

- The sound allocator can privately reserve an unpublished wave-RAM span
  across successive fills. Only its current writer can finish a fill, and
  adoption requires the full range. This is not a public repeat-load API.
- Sound and SPU reconfiguration refuse live reservations. Orderly platform
  exit and exec close reservation admission before teardown; stock shutdown
  retires SPU workers and checks G2 shutdown before clearing wave RAM.

## 2026-11-27 — Mixed tile passes and explicit async list flush

- A scene can first use direct store queues or flush a buffered list after
  earlier groups have been built. The driver submits those groups in order.
  This adapts Daniel Fairchild's mixed list-group follow-up.
- `pvr_list_flush_async()` issues a DMA receipt; `pvr_list_flush_wait()`
  retires it. Existing `pvr_list_flush()` remains synchronous. A timed-out
  receipt still owns the source buffer.
- `pvr_init_multipass_ex()` can opt into Daniel's largest-pass overflow
  budget or share opaque modifier bins with translucent polygons in the
  same autosorted pass. Existing initializers keep their original layout.
- Add a five-aperture example comparing buffered, direct/mixed, synchronous
  and asynchronous submission across both frame banks.

## 2026-11-27 — Demand-page reclaim and standalone AHX/AFS

- Opt-in disc-page admission can now reclaim enough idle read-only pages of
  the same file to fit a newly requested range. Manual prefetch is unchanged.
- Add libAHX incremental mono decoding and finite-source streaming, with
  separate FIPR and FMAC synthesis builds.
- Add a standalone libAFS member reader and a host tool for listing,
  extracting, packing and repacking Dreamcast-era AFS archives.

## 2026-11-27 — PVR registration and tile restart

- Adapt Daniel Fairchild's single-INIT OPB bank-switch ordering from
  [KallistiOS #1593](https://github.com/KallistiOS/KallistiOS/pull/1593).
  Each new TA bank receives its own real overflow limit after INIT; list
  continuation does not reinitialize the bank.
- Correct the explicit CLEAR contract and the depth/portal examples using
  Fairchild's Dreamcast background-plane observation in
  [#1594](https://github.com/KallistiOS/KallistiOS/pull/1594). The ordinary
  clear-first/preserve-later policy and public ABI are unchanged.

## 2026-11-27 — Automatic read faults on disc-backed data

- Added the opt-in `libvmdemand` archive. A normal read of an admitted,
  absent page now loads it from immutable direct ISO9660 media and retries
  the faulting SH-4 instruction. Applications do not call prefetch on this
  path. The default kernel and explicit prefetch API remain available.
- The Dreamcast example checks cold reads, a partial final page and refault
  after eviction. Flycast interpreter and dynarec passed with both supported
  fiber-provider builds. Concurrent reads of the same page shared one load;
  distinct missing pages were loaded separately.
- Host tests cover read errors and cancellation. The final fail-stop state
  after an optical error or cancellation has not been independently observed
  in the current Flycast guest; physical media have not been tested.

## 2026-11-27 — Direct optical DMA

- Added `gdrom_direct_load_aica()`: allocate an unpublished retail sound-RAM
  block, DMA sectors directly from disc, and return its offset only on success.
  Flycast interpreter and dynarec read back 17 sectors (34,816 bytes), checked
  the adjacent guards and verified GDSTAR pointed into sound RAM. This is a
  synchronous loading operation, not a live-playback or queued stream API.
- Direct one-shot DMA recognizes both lower texture-memory mirrors without
  changing their 32/64-bit layouts. Queued reads validate the entire span
  before submission. Core routing stays direct by default with no BIOS fallback.

## 2026-11-27 — Graphics dependency refresh

- Official KOS `master` at `9926b70a` was already included; no kernel merge.
- SH4ZAM advances from `2d32eebb` to `9c2d0d77` without a fork patch.
  Regression fixtures now check perspective look-at composition and 64-bit
  fills across cache-line boundaries, including empty and guarded spans.
- SH4DER advances from `32912914` to `63e686b3`. The public SH4DOW header
  and the addon/host builds use the consolidated upstream layout. This
  preserves the existing KOS renderer; it does not enable upstream PVR
  backends or make a hardware performance claim.

## 2026-11-21 — Ordinary ADX playback and checked AICA operations

- The libADX named-file opener rejects raw paths of `PATH_MAX` bytes or
  longer with `ENAMETOOLONG` before allocating state or calling the
  filesystem. On this error the caller's file and cleanup outputs are
  unchanged. Shorter paths still go through normal filesystem checks.

- Pause and discard now support a direct source with an embedded repeat
  in the documented Flycast profiles. Releasing the loop
  while paused preserves the first surviving frame and drains the full
  output before PLAYEND. Retail hardware was not part of this milestone.

- Checked ordinary libADX playback can apply stock attenuation before
  START, repeatedly during a stereo track, and on same-title replay.
  Both Flycast CPU modes matched the expected PCM through five live
  changes without gaps or another sound allocation.

- The private checked PCM16 player can stage exact per-channel attenuation
  before playback and apply it live without restarting. Stereo updates are
  sequential; a partial update requires checked stop. The default linear
  volume path and AICA firmware are unchanged.

- Checked stereo libADX playback now reports logical PLAYEND only after
  both channels pass the last real source frame and checked stop succeeds.
  Stopping a replacement track early reports STOP, not natural completion.
  Both Flycast CPU modes verified the distinction on the same reservation.

- Qualified both libADX compatibility time getters through live transpose,
  pause, discard, resume and logical playback end. Delivered NTSC and PAL
  clock events passed in both Flycast CPU modes with matching stereo PCM.
  No production clock code changed.

- Closed `ADXT_SetTranspose` for checked fixed-width Flycast playback.
  A title can change pitch before playback starts and replay a source with
  a different nominal rate on the same allocation. Both Flycast modes
  matched stereo PCM for a 44.1 → 22.05 → 44.1 kHz source sequence.

- With Flycast checked restart enabled, a stopped ADX title can play a
  new source on the same sound allocation and change pitch during playback.
  Both Flycast CPU modes played a stereo A → B → A sequence, with B
  starting two octaves up and returning to unity without a restart.

- The opt-in Flycast PCM16 restart path can reuse a stopped stream's
  channels and sound RAM for a new producer. Before overwriting the ring,
  it verifies the old slots, counts 160 mixer ticks with Timer B, and
  checks that both stopped cursors are zero. This is specific to the
  qualified Flycast mixer; it does not authorize reuse on retail hardware.

- A checked stereo ADX title can start two octaves up and return to
  normal pitch during playback on the same allocation. Above 88.2 kHz,
  libADX waits for two rings of decoded PCM or finite EOF before starting.
  Both Flycast CPU modes reproduced the +24-to-unity stereo waveform.

- The private checked PCM16 player can start at the same rates it can
  switch to during playback. Rates above 88.2 kHz require 65,504 frames
  per channel. Startup still checks both stereo cursors independently;
  the opt-in Flycast pause player keeps its previous startup limits.

- Ordinary stereo ADX playback can now stage transpose after a checked STOP
  and reuse the same handle. The next successful START applies the pitch;
  a failed START leaves the previously reported rate intact. Host tests and
  a Flycast dynarec run verified the half-rate restart.

- A finite Flycast ADX title can now request +12 semitones while paused
  and resume at 88,200 Hz on the same allocation. Select a 32,768-frame
  ring per voice before starting. Mono and stereo passed in both BIOS
  CPU modes: after discarding 128 frames they resumed on the expected
  source frame, crossed two high-rate wraps, paused again and returned
  to unity through logical PLAYEND. The 16,384-frame ring retains its
  previous limits. A separate mono BIOS dynarec run verified the
  186,736 Hz held restart on a 65,504-frame ring.

- A mono or stereo Flycast title paused at a confirmed source frame can
  now request a different pitch for resume (22,050–44,100 Hz). Staging
  the request does not move the clock or change a stopped voice. Resume
  applies the last accepted rate at the first surviving sample; failed
  restart does not report it as applied. A still-pending cut remains busy.

- The public checked mono and stereo ADX players now support the full
  live pitch-word range verified for running 8–44.1 kHz source titles.
  Startup limits are unchanged. If a refill is needed before a pitch
  update, service the player and retry; the previous rate stays in use.
  A decoded tail still accepts updates while real samples remain to play.
  Changing pitch on an already paused title remains unsupported.

- The private ordinary PCM16 renderer now uses the same live-rate check
  for one voice as for stereo. Both Flycast BIOS CPU modes passed mono
  playback at 3,997 Hz with an 8,192-frame ring and at 176,400 and
  186,736 Hz with a 65,504-frame ring. An extended-range update that
  needs another refill first returns `EAGAIN` without posting;
  the stream can be serviced and the update retried. This does not
  change START rates, the separate Flycast pause limits, or public
  libADX transpose admission.

- A pause-enabled ADX title can now change pitch while playing, then
  pause, discard and resume on the same voice or voice pair. In the
  Flycast regression a 44.1 kHz source changed to 22.05 kHz; source
  time kept the 44.1 kHz denominator. Stereo updates need not arrive
  on the same mixer tick. Both voices stop at the same source-frame
  boundary and restart the first survivor at the admitted pitch.

- The opt-in Flycast pause profile now accepts fixed source and playback
  rates from 32,000 through 44,100 Hz. At 32 kHz, mono and stereo titles
  passed five post-wrap pause/discard/resume cycles and reached natural
  PLAYEND in both BIOS CPU modes. Public time uses the nominal source
  rate; the firmware checks the programmed pitch of each active voice.
  This does not enable pause after a live transpose.

- The optional Flycast player can now pause a finite 44.1 kHz **mono**
  title after a ring wrap, discard unread samples and resume on the same
  voice. It owns two 32 KiB banks. The public sample-time and PAL-clock
  tests each check five cuts, including a retry, against decoded PCM in
  both BIOS CPU modes. The default firmware and ordinary playback path
  do not enable this feature.

- A finite mono ADX title can opt into checked live transpose and source
  time on one PCM16 voice with a 32 KiB sound ring. Both Flycast BIOS CPU
  modes played a 44.1 → 22.05 → 44.1 kHz transition through ring wraps;
  time kept the nominal 44.1 kHz denominator. Logical PLAYEND followed
  real source drain and checked stop, not the submission of padded output.
  Active mono pause/discard is separate and is not enabled by this change.

- The optional Flycast stereo ADX player can now pause after multiple
  sound-ring wraps, including when the pause request and cut fall on
  opposite sides of a wrap. The SH-4 checks each voice's reported position
  against its last confirmed traversal before authorizing the AICA cut.
  Resume keeps the same two channels and 128 KiB reservation.

- A paused Flycast stereo ADX title can now resume near the end of a finite
  track even when the remaining PCM cannot fill a bank. It plays only the
  surviving frames and excludes padding from elapsed source time. Discarding
  the entire tail needs no device restart; a temporary input shortage
  returns `EAGAIN` instead of reporting completion.

- The Flycast active-pause profile now supports NTSC and PAL compatibility
  clocks as well as sample time. Pause freezes the displayed time; discard
  re-anchors it without charging discarded frames, and resume starts from
  the confirmed running position. The regression exercises a signed display
  offset, counter wrap and a withheld pause result in both BIOS CPU modes.

- The optional Flycast libADX player now exposes active pause, sample
  discard and resume for finite 44.1 kHz stereo ADX. Five cycles through the
  public API passed in both BIOS CPU modes: source time froze while paused,
  a lost cut result could be retried, and both channels resumed on the
  exact surviving frame. See the libADX README for the synthetic test and
  the limits on eligible sources, pause timing and end-of-stream data.

- A Flycast-only build of the ordinary PCM16 backend can pause and resume one
  44.1 kHz stereo stream on the same two channels. It alternates between two
  reserved banks (128 KiB total); resume inserts 64 silent frames before the
  caller's first surviving frame. Both processors must opt in at build
  time and the caller must enable the profile before startup. Default
  firmware is unchanged.

- Ordinary opt-in stereo ADX playback accepts a live transpose after decoding
  ends while slot 0 still has real source frames to play. An all-padding
  tail, a right-only tail, or a stopped player does not qualify.

- Opt-in libADX players can transpose a playing stereo ADX stream up to
  88.2 kHz with a 32,768-frame ring per channel. Smaller rings keep the
  8–48 kHz range and reject unsupported changes without interrupting playback.
  Both voices must acknowledge the update. Sample time stays in source-rate
  units and excludes padding.
- The private ordinary stereo PCM16 backend now accepts live rates from
  1,889 through 186,736 Hz. Above 48 kHz it requires at least 32,768 ring
  frames per channel; above 88.2 kHz it requires 65,504. Startup remains
  8–48 kHz. A rate change into or out of the extended range can return
  `EAGAIN` before either frequency update: poll the stream, then retry.
  A failure after submission is terminal. The public libADX range above
  does not automatically expand with this backend.
  It checks both voices before reusing a buffer and credits a refill only
  after both DMA legs complete. The owner must let those transfers finish
  and stop the stream before sound or G2 teardown. Default streams are unchanged.
- Concurrent libADX titles can now report natural completion independently.
  Each title still requires its own confirmed output drain and checked stop.
- libADX no longer reports decode completion when phased playback encounters
  an output error while the decoder is still active. The compatibility state
  stays PLAYING; the native player still reports the error and requires stop.
- The aligned SH-4 PCM16 splitter now preserves left/right channel order and
  the order of adjacent frames. For a final half cache line it uses ordinary
  stores so the bytes beyond the requested output are preserved.
- `snd_stop_all()` stops configured voices, resident MIDI and sequences,
  and completes checked stop for ordinary streams. Stop other playback
  producers and quiesce private stream owners first. A timeout can follow
  partial progress; the call does not free handles or sample memory.
  Driver status queries remain read-only.
- An open direct music port can opt into AICA MIDI FIFO input. Input is off
  at boot, and an old port generation cannot enable it on a replacement port.
  The receiver handles channel running status and resynchronizes after FIFO
  overflow. External MIDI hardware has not been qualified.
- DSP authors can update selected modules in a four- or eight-module spatial
  program using their own position tables. A stale program generation or an
  invalid coefficient span is rejected before any coefficient is written.
- At setup, applications can optionally partition voices among MIDI, managed
  or automatic sound effects, and ordinary PCM streams. Stereo streams reserve
  both voices together. The default is still one shared pool; raw callers
  remain responsible for coordinating explicitly numbered channels.
- An ordinary stereo ADX player can re-prime its existing allocation after
  checked stop and producer shutdown. Before first output, discard on a
  paused, fully decoded direct source reports the frames actually removed
  from the PCM queue. It cannot recall samples already sent to AICA.
- Ordinary PCM streams expose refill readiness and can start at a fractional
  rate when the requested pitch word has an integer transport representation.
  Managed shots gain checked parameter reset, close-all, finite-frame
  observation and optional fast release. A looped shot can also start with
  a time limit in milliseconds; its timer cannot stop a replacement shot.
  Neither timed nor explicit key-off releases sample RAM.
- The driver exposes pending command state and an optional synchronous error
  callback. Bulk transfer disposal preserves busy descriptors for retry.
  Native ABK banks can stage resident or externally read members together;
  clearing their mappings does not erase sample data.

## 2026-11-21 — libADX channel-limit rejection before playback

- The phased player now stops and drops its unused direct input when a
  recognized plain v3 ADX stream exceeds the player's two-channel capacity.
  It keeps the unsupported-format diagnosis and the stopped time offset.
  Malformed headers do not take this compatibility path.

## 2026-11-21 — AICA mixer, command queue, DSP and memory-backed PCM

- Application-polled streams can restore one channel's startup controls
  without changing the shared rate, restore all streams' startup settings,
  or stop all eligible streams without freeing their handles. Service-owned
  and retained streams remain under their owners' control.
- Read back CD-audio volume and pan and the master output mode. The host
  sound command mutex exposes an advisory lock query, not an ARM busy flag.
- DSP callers can install identified program and output presets and query
  the selected IDs. A single return adjustment preserves the output ID.
- Private retained PCM16 streams can play a finite or repeating in-memory
  source. The transfer cursor counts committed source frames, not played
  frames. Software stop does not release a played channel or its sound RAM.

## 2026-11-21 — Fixed-volume stereo ADX loop playback

- Verified the ordinary player streaming a mounted 44.1 kHz stereo ADX file
  with one aligned loop and release. Both Flycast CPU modes produced identical
  captured audio across all 131,072 frames, including the wrap and final tail.
  No live gain, firmware change or retail hardware was involved.

## 2026-11-21 — Stereo position checks after a live volume change

- After a volume-only update, a retained stereo stream can use the last
  confirmed position of each unchanged channel to bound its new reading,
  including after a delayed acknowledgement. This avoids a false EPIPE;
  acknowledging a volume write does not itself advance playback credit.
  Ordinary polling and refill checks are unchanged.

## 2026-11-21 — Stereo position checks before a live volume change

- Before sending a retained stereo volume change, the driver can use each
  channel's previous qualified position to prove that playback stayed behind
  committed audio. This avoids a false EPIPE when the latest observation is
  less precise. Both channels must pass independently; an observed crossing
  or equality still fails. Ordinary polling and refill checks are unchanged.

## 2026-11-21 — libADX time after an unrecognized header

- When a rejected header leaves a phased direct stream in the legacy DECINFO
  phase, compatibility time queries return the configured offset in the
  selected time units. This is not elapsed playback. The native player still
  reports failure; other failure cases still return ENODATA without changing
  the caller's outputs.

## 2026-11-21 — libADX status after an unrecognized header

- When a phased direct stream rejects an unrecognized header before playback,
  the compatibility status getter reports DECINFO (header inspection) rather
  than DECEND (end of decoding). Service still returns EIO, the native player
  still reports failure, and checked stop still reports STOP. Querying the phase
  does not read more input or retry playback.

## 2026-11-21 — Mono volume changes through the libADX player

- Verified three live volume changes through one 44.1 kHz mono libADX player
  in both Flycast CPU modes. With an 8,192-frame sound ring, a 32,768-frame
  decoded queue and a fiber producer serviced at 1 ms intervals, all 65,673
  source frames were accounted for through eight ring wraps. Live gain remains
  opt-in; this result does not qualify stereo or physical hardware.

## 2026-11-21 — Live attenuation for retained mono PCM

- A playing mono stream can change its AICA attenuation through the optional
  retained PCM interface. Only its active channel receives a command or reports
  an acknowledgement. Source progress resumes after a fresh playback position
  is confirmed. The stereo path and the ordinary stream API keep their behavior.

## 2026-11-21 — libADX starting volume during preparation

- For a new retained stream that opts into initial attenuation, decoder setup
  reads the cached 16-bit volume. A later request made before playback starts
  sets the starting level from the full signed argument. Volume readback still
  returns the cached 16-bit value. Cancelling preparation discards the staged
  level; reusing an existing stream does not apply it.

## 2026-11-21 — Retained mono playback cursor check

- When a fresh observation alone cannot establish that the playback cursor
  stayed within committed audio, a fixed-rate mono stream can also use its
  preceding valid observation to prove that bound. It credits only observed
  frames. Reaching the committed write position still reports an error; this
  does not qualify the 48 kHz, 2,048-frame mono profile.

## 2026-11-21 — Live transpose for ordinary mono libADX playback

- An ordinary mono compatibility player can request a pitch change while
  playing. Success means the frequency command was queued, not that AICA
  applied it at a particular sample. An explicit native rate override takes
  precedence. Stereo and retained playback do not accept this operation.

## 2026-11-21 — Initial pitch for retained libADX playback

- A retained PCM player can start at an exact ADX pitch within its existing
  8–48 kHz output range. Rebinding a source on the same lease preserves the
  rate; unsupported pitches fail before sound allocation. This does not
  enable pitch changes during playback. The tested ring held 8,192 frames
  per channel; the separate 48 kHz mono failure at 2,048 frames remains open.

## 2026-11-21 — Finer initial pitch for ordinary libADX playback

- Stage semitone and cent offsets for 8–48 kHz source PCM. At startup the
  player selects an integer rate that produces the requested AICA pitch word,
  or rejects it before sound allocation. No conversion runs during refill.
  This does not add live or retained pitch control. The measured default
  SH-4 player consumer grew by 6,896 bytes of linked text, including libm.

## 2026-11-21 — libADX initial music volume

- Retained mono and stereo playback can apply the cached ADX volume before
  sound starts, without enabling live gain. Build with `ADX_RETAINED_CLOCK=1`
  and `ADX_RETAINED_START_TL=1` and opt in on the ready player. Default
  playback is unchanged. A failed startup keeps the original error while
  allowing the caller to retry cleanup.

## 2026-11-21 — libADX compatibility service and initial transpose

- Add caller-owned service phases for titles and file requests, pre-output
  pause, and logical completion after the final source has drained and software
  stop succeeds. Logical completion does not release sound RAM.
- Add opt-in initial transpose for ordinary playback of 44.1 kHz sources:
  one octave down, neutral, or one octave up. The 88.2 kHz case was verified
  with the fiber-backed producer; the slower phased-service test short-refilled.
  Neither the default rate limits nor retained pitch support changed. Rebuild
  consumers against the matching libADX headers and archive.

## 2026-11-21 — Retained PCM initial channel gain

- Private retained PCM callers can start mono or stereo playback at an exact
  AICA total level. The opt-in path checks support before filling the ring
  and confirms each channel's setting before synchronized start. Default
  linear-volume startup is unchanged.

## 2026-11-20 — AICA effects-send routing

- On channel start and routing updates, pack the DSP send level and input bus
  into the high and low nibbles of slot register 0x20. The previous firmware
  wrote the level to the adjacent reserved byte. Direct output is unchanged.

## 2026-11-20 — libADX decoder, input and player backlog

- Correct the ADX scale mask, v3 coefficient rounding and predictor handling;
  extend stream, loop, container and recovery support. The player can report
  staged input for direct reads and the active sequence entry. Add ordered
  joint loans and linked reloads without transferring provider ownership.
- Add opt-in source-attributed playback time and NTSC/PAL VBlank timing.
  The default archive does not enable retained output. Rebuild applications
  against the matching headers and archive; public player and reader state grew.
- Two composed playback cases remain unqualified: consecutive live stereo
  gain changes and concurrent retained stereo players can fail with EPIPE.
  Software stop is not permission to reuse played sound RAM.

## 2026-11-20 — Live stereo attenuation on retained PCM

- Let the retained stereo PCM owner request raw AICA total-level bytes and
  distinguish each channel's acknowledgement from local request admission.
  Qualified playback accounting resumes after both replacement observations;
  stopping still retains played sound RAM. No same-sample or hard-mute guarantee.
- This requires a negotiated feature in the source-built firmware. Existing
  linear-volume controls, the prebuilt fallback and the libADX conversion from
  requested dB to register values are unchanged.

## 2026-11-20 — Retained PCM playback for libADX integration

- Add a private fixed-rate PCM16 stream that tracks each source separately,
  excludes inserted silence, and requires fresh observations from both
  channels before crediting stereo playback.
- Confirm STOP on each channel and preserve progress across a timed-out stop.
  The source-built AICA driver accepts valid STOP commands without changing
  the wire protocol. Stopping does not release played channels or sound RAM:
  final device fetch and audible completion remain unverified on hardware.

## 2026-11-20 — Compact world materials and reflection capture

- Route SH4DER light pools, sparks, water and transmission, and SH4DOW
  heightfield shadows through the existing graphics stack. Add a translated
  SH4ZAM Y-billboard without leaving XMTRX modified.
- Sample a KOS-owned planar render target on flat or curved Compact surfaces
  using prepared per-index reflection data. Include a two-pass native fixture
  with RGB565 readback. Neither upstream GPU submission nor a second math
  provider is linked. Physical Dreamcast timing and visuals are unqualified.

## 2026-11-20 — SH4DER and Compact UV warp

- Update SH4DER-PVR (including SH4DOW) from 17a1f062 to 32912914.
  Add an opt-in Compact callback for prepared UV warps. It changes only U/V;
  the existing renderer retains projection, strip, material and scene ownership.
  Other new effect families are tracked separately in the addon coverage table.

## 2026-11-20 — SH4ZAM correctness update

- Advance pristine SH4ZAM from 5b7dfc22 to 2d32eebb for SH-4 stack handling,
  matrix arithmetic and updated math helpers. Preserve the two exclusive fiber
  providers, existing renderer ownership and the separate SH4DER pin.

## 2026-11-20 — KOS upstream through 9926b70ae

- Merge the ten upstream commits since 6b1248c4d: BIOS disc streaming,
  FAT directory iteration, filenames and in-place writes, and TCP accept/close.
- Release nonblocking BIOS DMA through the fork's G1 arbiter. Keep direct
  disc routing and the pinned graphics libraries unchanged by this merge.
- Preserve the final eight UCS-2 characters of a full-length FAT name during
  enumeration without writing beyond the terminator.

## 2026-11-14 — libADX source and middleware backlog

- Add owned synchronous filenames and checked source loans, immutable memory/
  range/ACX/AFS selection, provider-bound partition views, explicit file/player
  collections and bounded fair polling. Preserve separate transport retirement.
- Add input-buffer policy, independent diagnostic reporting and bounded native
  recovery. Checked software stop retains sound allocations; replay preparation
  does not authorize device-memory reuse or global sound reset.
- Add strict opt-in adjacent ADX records, atomic queue/link snapshots and finite
  SFA ring publication. Preserve fixed formats, predictor resets at record
  boundaries, strict standalone EOF and whole-group backpressure.
- Accept explicit contexts, native event-driven service and namespaced facade
  interfaces instead of SDK globals/ABI. Rebuild consumers for state growth.
  All 55 host and 55 sanitizer executables, strict GCC 16.2 SH-4 archive/install
  and staged C/C++ consumer links pass on the integrated Audio base.
- Audible seams, output clocks, device retirement/reuse, broader conformance
  and unknown-length SFD framing remain open. No full middleware-parity claim.

## 2026-11-14 — Resident AICA music, sequences and layered banks

- Activate explicit managed music ownership, bounded sequence resource/control
  services, fair port admission and opt-in four-layer native banks. Preserve
  v1 bank data and reject v2 staging without the layered-bank capability.
- Retain played sound memory and channel leases after logical stop; sequence
  CPU-resource reclamation is separate. Add an explicit ARM image/layout/helper
  validation target and rebuild firmware embeddings and private consumers.
- Focused host/sanitizer suites, strict ARM/SH-4 builds and bounded Flycast
  interpreter/dynarec fixtures pass. No audible-fidelity, atomic layer onset,
  physical final-fetch, latency or whole middleware-parity claim.
- Known composition restriction: do not replace or clear DSP programs while
  resident music/sequence producers can run. Command-queue exclusion does not
  acknowledge an ARM service-boundary pause; that integration remains unresolved.

## 2026-11-13 — Retire the SH4ZAM alignment overlay

- Use pristine upstream source at the unchanged `5b7dfc22` pin. Remove the
  residual matrix-alignment patch and its apply option; retain exact pin,
  license/header identity and clean-source verification, including staged edits.
- Preserve raw-buffer alignment regressions and document the remaining transpose
  pointer-typing and software-state alignment concerns. Reconcile older patched
  checkouts without discarding unrelated edits and rebuild consumers.
- Fifteen checker tests, six host suites in normal/sanitizer modes, a forced
  GCC 16.2 KOS rebuild and graphics/media/core/addon-fiber consumer links pass.
  Native O2 integration and O0 release fixtures pass both Flycast modes.
  No hardware/performance claim or FFT, provider, renderer or pin change.

## 2026-11-13 — libADX signed pan and AUTO controls

- Add per-channel signed pan (-15 through +15), independent AUTO selection and
  a requested-setting getter. Preserve settings across source bindings and the
  exact byte behavior of the existing output-control API.
- Live pan updates leave volume/rate unchanged. Invalid arguments do not mutate
  settings; update failures retain the previous software snapshot and require
  checked stop because hardware updates can be partial. Rebuild consumers for
  the expanded player state.
- Focused/full host and sanitizer suites, strict SH-4 archive installation and
  staged C/C++ links pass. No shared Audio/default/pin changes. Audible output,
  stereo atomicity and exact logarithmic volume parity remain unqualified.

## 2026-11-13 — Opt-in libSFD video prototype

- Preserve the bounded video-only SFD prototype as an independently linkable
  `libSFD.a`, with namespaced C/C++ headers and a standalone OIX/AMX example.
  Retain the bundled MPEG decoder's MIT notice and the separate SH4ZAM math path.
- Keep ADX-first addon defaults, shared drivers and dependency pins unchanged.
  No SDK/game assets are bundled. The example owns its cache/MMU lifecycle;
  the library does not change global platform state.
- Host and sanitizer checks reproduce the 360-frame reference hash, all-color
  conversion and address-profile selectors. Strict SH-4 archive and example
  builds pass; staged C/C++ consumer links are checked separately.
- This is a fixed-profile resident prototype, not complete middleware. Audio,
  streaming, general format admission, native performance and hardware validation
  remain open; historical player execution does not qualify this migrated build.

## 2026-11-13 — AICA bank registry and private music foundations

- Publish the bounded resident bank registry and host ownership/adoption path,
  including malformed-receipt retention, aggregate service budget and quiesce
  admission. Rebuild ARM firmware and its SH-4 embedding together.
- Add private sequence/MIDI cores, bank resolution, timed-note integration and
  callback command/receipt client. These are not selected by live firmware;
  command registration, physical channel pool and memory placement remain held.
- Add original ASQ sequence authoring/admission and DSP instruction, gain,
  delay/reverb/modulation builders. Include the retained SPU/stream lifetime
  regression delivery. No proprietary implementation or resources are imported.
- Current-base host/sanitizer checks, ARM/KOS build, firmware embedding and
  consumer links pass. Sealed and fresh unplayed-bank probes pass both Flycast
  modes. No played-sample retirement, audible DSP, timing or hardware claim;
  the emulator's missing NOFL behavior leaves linear-delay execution unqualified.

## 2026-11-13 — libADX request, format and loader backlog

- Add bounded sector requests with linear or native-joint destinations and a
  caller-owned 16-entry range loader with flow control, pause and checked stop.
  Providers remain borrowed; software completion never retires their DMA or
  closes their descriptors.
- Add bounded PCM WAV, AU and AIFF readers and playback bindings, packed legacy
  WAV4 software conversion and the verified mono-PCM16 SPSD subset. Add prepared
  start gating independently of production pause. Reject unsupported layouts.
- Record platform/UI applicability without success stubs. Rebuild consumers
  for expanded request and playback state. Fresh full host/ASan/UBSan suites,
  strict SH-4 archive build and 24 staged C/C++ consumer links pass.
- Audible output, physical retirement, broader format conformance and complete
  middleware parity remain open; this publishes the frozen parts 12 through 24.

## 2026-11-13 — SH4DER and SH4DOW adapter completion

- Complete caller-owned glow, focus, warp, chromatic aberration, shadow shafts,
  lens, visor, torch/fog, retained trail/TAA, exposure/feedback and cavity-AO
  adapters. Reuse admitted surfaces, cached headers and prepared geometry;
  KOS remains the sole renderer and resource owner.
- Add native Compact posed-skin, limb-shadow, cooked AO and textured-foot
  consumers. No dependency repin or competing vendor renderer is introduced.
- Fresh normal/sanitizer host suites, clean GCC16.2 build and consumer links
  pass. Fourteen fixtures pass in both Flycast modes with explicit RTT readback.
  Physical hardware, performance and exact inversion of clipped/bilinear effects
  remain unqualified; callers retain producer/reader and surface lifetimes.

## 2026-11-13 — SH4ZAM rotation and scalar update

- Advance the pinned upstream dependency from `ad2f8909` to `5b7dfc22`, including
  combined Euler/u16 rotations, optimized quaternion XMTRX init/apply, register
  permutations, scalar fixes and assembly function sections. Refresh the exact
  alignment overlay without changing its edits; preserve upstream negation.
- Document special-value/FPSCR negation differences, typed C++ angle overloads
  and rotation-only extraction. No renderer algorithm, decoder arithmetic,
  fiber-provider selection or global compiler/FFT policy changes.
- Add shared host/native rotation regressions with independent scalar oracles,
  nonidentity inputs, control-mode checks and native bit-pattern permutations.
  Clean GCC16.2 build, focused host/sanitizer suites and consumer/provider links
  pass. Integration and O0 release tests pass in both Flycast execution modes;
  selected exclusive-provider math/service checks pass. Hardware performance
  and unrelated outstanding media/numerical questions remain unqualified.

## 2026-11-13 — Upstream polygon strip configuration

- Merge upstream through `6b1248c4d`, adding per-context strip partition
  selection and the updated SH4ZAM balls example.
- Preserve the fork's six-triangle default in all four polygon context
  initializers and raw polygon command headers. Explicit choices of one, two,
  four or six are encoded by ordinary and two-volume polygon compilers.
- Rebuild libraries and applications together: `pvr_poly_cxt_t` gains a field.
  Compact material copies retain the caller's selection; sprite and modifier
  commands are unchanged. SH4ZAM and SH4DER dependency pins are unchanged.
- Clean GCC16.2.0 build, focused host suites and native consumer links pass.
  Packet encoding and checked Compact scene completion pass in Flycast's
  interpreter and dynarec; these are not hardware or performance results.

## 2026-11-13 — libADX sparse AFS partition overlays

- Add caller-owned overlay links with newest-first sparse range resolution.
  Zero offsets fall back; nonzero empty entries override. The newest directory's
  count bounds visible IDs, and missing new-ID holes return NOT_FOUND safely.
- Preserve selected archive identity and counted metadata lifetimes. Pop,
  different-base replacement, unbind and registry close detach owned links;
  same-base binding preserves overlays. Rebuild consumers for registry growth.
- Full host/ASan/UBSan suites and strict staged SH-4 C/C++ links pass, including
  a10000-step independent layer/reference model. Filename/sector services and
  audible/hardware qualification remain separate; no shared driver changes.

## 2026-11-13 — libADX resident AFS partition metadata

- Add caller-owned AFS directory loading, work-size discovery and a256-ID
  registry. Each step reads at most512 bytes and validates at most64 entries;
  member access waits for whole-table validation. Short reads, WAIT, cancellation
  and capacity failures retain explicit state without publishing partial tables.
- Count registry references before allowing metadata close. Copied member views
  survive directory close but retain their explicit archive-provider lifetime.
  Native byte ranges do not claim the SDK's packed sector ABI or file ownership.
- Full host/ASan/UBSan suites and strict staged SH-4 C/C++ links pass. The private
  SDK AFS fixture's five ranges match independently parsed metadata. No shared
  Storage/Audio change, physical playback or hardware timing claim is included.

## 2026-11-13 — libADX compressed zero-group insertion

- Add bounded whole-group insertion into compressed ring input, preserving
  wrap/mirror accounting and outstanding DATA borrows. FREE borrows and sealed
  input reject insertion; each call writes at most512 compressed bytes.
- Zero residual groups retain predictor history and may produce a PCM transient.
  Callers retain header-length/group-ordering responsibility; output-side sample
  discard and playback-clock adjustment remain separate Audio work.
- Full host/ASan/UBSan suites and strict staged SH-4 C/C++ links pass, including
  all tested ring offsets, mirror extents and carried-history decode cases.
  No physical playback or timing qualification is claimed.

## 2026-11-13 — libADX bounded amplitude analysis

- Add caller-owned mono/stereo peak-window analysis with bounded strided PCM
  input, typed work sizing and forward-only source-frame record selection.
  Manual input backpressures; the optional decoder-filter adapter leaves PCM
  unchanged and reports a sticky fault if analysis storage cannot keep up.
- Separate record timestamps from a qualified audible clock and document the
  baseline format/corpus boundary without claiming full middleware parity.
- Full host/ASan/UBSan suites pass, including peak/window and concurrent queue
  checks. Strict staged SH-4 C/C++ links retain the eight new APIs. No physical
  playback, hardware timing or shared Audio interface change is claimed.

## 2026-11-13 — libADX decoded loop-count queries

- Publish a lock-free decode-side loop count through the PCM pipe and native
  player status. The count records stream rewinds modulo 2^32, not audible
  playback progress; sequences and forward-only joint sources report zero.
- Preserve the count across pause/cancel/terminal states and clear it on source
  rebinding. Rebuild consumers for the enlarged pipe and player-info structures.
- Full host/ASan/UBSan suites and strict staged SH-4 C/C++ links pass. No live
  loop-enable control, audible-clock or physical-hardware qualification is added.

## 2026-11-13 — libADX joint sources in the native player

- Add explicit joint-source constructors for the PCM pipe, control service and
  native player, plus same-format rebinding without another output allocation
  or start. An optional feed callback runs only on the serialized producer;
  consumer, paused, full-pipe and cancelled paths do not feed.
- Preserve checked sealing, first-error handling and separate producer/provider
  retirement. NEED_END now follows the input-wait deadline. Joint sources reject
  unsupported sequence/loop controls instead of claiming implicit seek support.
  Rebuild consumers for enlarged reader/pipe and embedding player state.
- Full host/ASan/UBSan suites and staged SH-4 C/C++ links pass, including actual
  native player code exercised with pthread-backed fiber and Audio mocks. This
  does not qualify audible playback, final hardware fetch or physical timing;
  no shared Audio firmware/driver interface changes are included.

## 2026-11-13 — libADX live joint PCM reader

- Connect compressed-byte joints to the existing strict incremental decoder,
  with one bounded decode step per read and optional producer-side PCM filters.
  Retain whole input chunks until consumed to avoid partial-return allocation
  failures after decoder progress; large queue heads can add backpressure.
- Add explicit input sealing and queue-prefix detach. Empty unsealed input is
  starvation, not EOF; DONE still requires valid framing and sealed exhaustion.
  Cancellation retains borrowed input until checked close. Close discards unread
  admitted tail but never joins providers or frees/resets their storage.
- Fresh full host/ASan/UBSan suites and staged SH-4 C/C++ links pass, including
  97 reader cases/142,328 assertions per lane. Rebuild joint-state consumers.
  Native player binding, seeking/looping and audible/hardware validation remain
  separate from this forward-only reader.

## 2026-11-13 — libADX caller-owned chunk queues

- Extend byte joints with four FIFO lines, caller-owned nodes, whole-chunk
  Separate mode and partial/adjacent-span Join mode. Payload is not copied;
  potentially joined spans must share their original backing allocation.
- Reserve a node per borrow so full rollback remains possible under pool
  pressure. Seed rejects overlapping ranges; partial operations can report
  LIMIT without mutation. Reset forgets references without freeing payload.
  Rebuild consumers for enlarged joint and query structures.
- Full host/ASan/UBSan suites pass, including173,087 queue assertions and
  1,555,979 existing memory/ring assertions per lane. Strict staged SH-4 C/C++
  links pass. Live decoder adaptation and audible/hardware validation remain
  separate; native pool accounting is not legacy ABI compatibility.

## 2026-11-13 — libADX compressed-byte joints

- Add caller-owned memory and ring transports with split/Get/Put/Unget,
  availability queries, synchronous error hooks and checked reset/close.
  Ring wrap storage mirrors only committed bytes; outstanding borrows prevent
  reset or close. These are serialized compressed-input buffers, not concurrent
  PCM pipes or DMA ownership mechanisms.
- Preserve explicit one-borrow-per-line and disjoint-storage contracts, with
  stale/foreign/out-of-order return rejection. Empty input means starvation,
  not EOF. Native status and identity are not legacy ABI compatibility.
- Full host and sanitizer suites pass, including1,555,979 joint assertions per
  lane. Strict SH-4 archive and staged C/C++ consumer links pass. UNI queues,
  live decoder adaptation and audible/hardware qualification remain separate.

## 2026-11-13 — libADX producer-side PCM filters

- Add optional caller-owned filters for decoded PCM and persistent sequence
  filtering. Callbacks run once per channel on nonempty returned spans before
  pipe publication, without feeding filtered samples back into predictor history.
- Preserve filters across stream seeks while excluding discarded samples;
  initialization clears them. Configuration and callback lifetime belong to the
  serialized producer. Callbacks must not block, yield, reenter the source,
  retain PCM storage or change FPU control modes. Rebuild all consumers for
  enlarged decoder and embedding reader/sequence state.
- Fresh full host/sanitizer suites,106 filter cases and794 checker cases per
  lane pass; strict staged SH-4 C/C++ links retain both new setters. No Audio
  interface changed. Audible-time metering, performance and hardware validation
  remain separate from this native PCM hook.

## 2026-11-13 — libADX encoder padding and SFA prefixes

- Admit 0..31 inserted leading frames in supported v3 single-loop headers and
  expose the count in validated metadata. The encoded timeline, predictor
  history and PCM math remain unchanged; nonaligned encoded loop starts remain
  unsupported. Consumers must rebuild for the metadata structure change.
- Add caller-buffer construction of validated 288-byte SFA ADX prefixes, without
  an encoder, allocation, I/O or active-stream mutation. This is not an SFD
  demuxer or live stream-joint insertion implementation.
- Fresh full host/sanitizer suites, including512 initialization cases and794
  checker cases per lane, pass. Strict GCC16.2 SH-4 archive and staged C/C++
  links pass. These are not emulator playback, audible output, physical hardware
  or complete historical format/middleware parity claims.

## 2026-11-13 — experimental bank authoring, validation and upload

- Add an original private ABK authoring tool, byte-safe native validator and
  caller-owned PCM load plan. Validate once at admission, with bounded extents,
  explicit source/output alias rules and unchanged outputs on rejection.
- Add a private SH-4 uploader using existing sound allocation and SPU requests.
  READY requires exact completed bytes and destruction of the final request;
  cancellation and uncertain retirement retain ownership. No bank is published
  to ARM, and no voice is started by this utility.
- Current-base authoring, validator and uploader host tests pass, including
  ASan/UBSan for actual native C. Matching SH-4 builds and both scoped Flycast
  modes pass aligned AUTO-DMA/unaligned AUTO-PIO byte readback and allocation
  restoration. These checks do not establish physical DMA/cache behavior,
  audible playback, final sample-fetch retirement or a stable public bank ABI.

## 2026-11-13 — retained SH4DER frame sampling

- Bind checked RGB565 linear/stride render surfaces once, precompute sparse
  sampling offsets and read only after the identified producer completes.
  Caller ownership covers writes, reads, replacement and shutdown; borrowing
  does not pin storage or retire later GPU readers.
- Add generation/render-tagged metadata history with explicit reset and stale
  slot rejection, plus host regressions and an original bounded RTT fixture.
  No scanout inference, full-frame copy or competing renderer is introduced.
- Host/sanitizer tests and GCC16.2 addon/native links pass. The unchanged native
  RTT fixture passes both Flycast execution modes with explicit RTT readback;
  the default GPU-cache-only path failed CPU pixel checks. Strip-header and
  grade tests, and checked Compact render completion/shutdown, also pass both
  modes. Hardware visibility/performance, pixel-exact blending and remaining
  effect coverage are not established by these emulator results.

## 2026-11-13 — managed audio ports, observation and finite completion

- Add cooperative generation-tagged channel reservations, managed mono playback
  and command receipts. Preserve existing legacy channel allocation and the
  cooperative status getter; capabilities negotiate against the loaded firmware.
- Add bounded ARM observation and finite PCM16 end records, with matching host
  readers and priority refresh. Completion does not free retained sample memory,
  prove final hardware fetch or recover LOST attachments automatically.
- Keep playback linkage optional for non-users, and regenerate the embedded
  firmware after its source build in the same root invocation. Original examples
  exercise reservation, observation, playback and completion.
- Current-base normal and ASan/UBSan model suites, the GCC16.2/ARM7DI full build
  and seven affected consumer links pass. The ARM image matches the object,
  archive member and firmware-using ELFs; repeat builds preserve the firmware
  and embedding without regenerating them. Earlier scoped emulator
  evidence used the separately validated ARM-interpreter build; it is not proof
  for every emulator backend or physical hardware. Full driver parity, bank
  publication, audible quality and safe sample reclamation remain open.

## 2026-11-13 — caller-owned SH4DER grading packets

- Build ordered, aligned header/quad packets for SH4DER look grading through
  the existing PVR context compiler. Admit changing inputs/capacity before output
  writes; leave list routing, sorting and resource ownership with the caller.
- The Compact example retains a constant authored grade and submits complete
  packets through one route. No direct-SQ bypass or scanout sampling is added.
- Host/matching sanitizer tests and SH-4 addon/test/example links pass. Host
  context mocks do not establish native packet encoding or visual blending;
  framebuffer exposure, remaining effects and native visual tests remain open.

## 2026-11-13 — reusable bloom and foot-shadow geometry

- Add caller-buffer bloom triangles and SH4DOW foot receiver-plane quads, plus
  a host/load-time ARGB4444 foot alpha-mask bake. Keep projection, clipping,
  materials, texture upload and retirement with the existing KOS renderer.
- Preserve output on insufficient capacity and rejected foot receivers; migrate
  the Compact example to the reusable bloom builder.
- Host and matching sanitizer cases pass; GCC16.2 addon/example links pass.
  Textured foot-shadow rendering, visual/hardware validation and the remaining
  screen-effect integration are not claimed complete.

## 2026-11-13 — reusable Compact SH4DER/SH4DOW composition

- Add caller-owned model-indexed sidecar binding and a reusable Compact callback
  for blade/hologram colors, AO and prepared limb shadows, composed with existing
  lighting through explicit replacement, modulation or saturating addition.
- Preserve actual model indices, UV/offset fields, caller ownership and XMTRX.
  Bind immutable data once; do not revalidate model streams per vertex or frame.
  Migrate the existing Compact example to the addon instead of private callbacks.
- Exact candidate host/sanitizer tests and SH-4 builds/links pass; integration
  host tests and the example link also pass with the six-strip default. Native
  visuals/hardware remain unverified. Full screen-effect integration is still
  in progress, tracked explicitly in the addon's capability coverage document.

## 2026-11-13 — six-strip polygon partition default

- Set the polygon command's internal strip partition length to six (encoded as
  three), inherited by ordinary and two-volume material/Compact compilation.
  Submitted strip vertex counts, sprite and modifier-volume commands are unchanged.
- Correct the legacy `auto_strip_len` field documentation: it enables updating
  the partition setting, not automatic length selection. Preserve its API name.
- Material, Compact binding and cache host suites pass. GCC16.2 KOS rebuild and
  Compact SH4DER example/native packet-regression links pass. The native regression
  has not been run; rendering, retail-hardware behavior and speedup are unverified.

## 2026-11-11 — libADX validated metadata and prefix queries

- Add a read-only validated metadata snapshot and header/endcode prefix probes
  using the existing decoder parser. Preserve outputs on incomplete/error input,
  bound scans to one record and distinguish record validity from file/playback
  completion. adxcheck consumes the snapshot without changing its JSON contract.
- Document deliberate strict native recognition versus SDK permissive recognition
  and supplied-span sizing. Decoder admission, PCM math and Audio are unchanged.
- Add 39 query cases, passing in host and sanitizer suites, and validate staged
  SH-4 C/C++ consumers. Full historical-format and middleware parity remain open.

## 2026-11-11 — KOSdec libADX music foundation

- Add the original, explicitly built libADX addon: incremental mono/stereo ADX
  decoding, coefficient setup, memory/file/direct-disc sources, bounded ACX/AFS
  lookup, loop/sequence controls, seek, PCM pipe and fiber-backed producer.
- Add a fork-native player and filename BGM example with bounded compressed-input
  caching, embedded-loop release and same-format source transitions. Include the
  host adxcheck compatibility tool, synthetic regressions and install targets.
- Preserve explicit SH-4 FMAC arithmetic and pinned SH4ZAM definitions; no codec
  dependency repin, global sound initialization or aggregate-build change.
- Host and sanitizer suites pass; current-fork SH-4 archive/examples and staged
  consumer link pass. Full SDK middleware parity, qualified audible completion,
  reusable sound retirement and retail-hardware validation remain open. libSFD
  and libAHX directories are placeholders, not delivered playback libraries.

## 2026-11-11 — bounded sound-status retry

- Release and restore G2/IRQ state between channel-status snapshot attempts.
  Permit rescheduling only for an ordinary, fully interrupt-enabled thread with
  active preemptive threading; preserve caller exclusion and errno otherwise.
- Keep the eight-attempt limit and EAGAIN result. This is not a wall-time bound,
  writer-progress guarantee, consumed-source clock or hardware-retirement proof.
- Exact-body host regression covers 1,307 checks, including masked/IRQ/inactive
  contexts and failure paths; current-fork SH-4 compilation passes.

## 2026-11-11 — caller-owned SH4DER-PVR foundation

- Pin SH4DER-PVR at 17a1f0623 as an unmodified submodule. Build an optional
  six-source CPU addon with SH4ZAM, retaining both custom dependency licenses.
- Add a Compact blade/hologram callback and caller-owned geometric-bloom example,
  plus host regression for repeated/reversed vertex indices, sidecar rebind,
  preserved vertex fields, output capacity and bloom projection.
- No vendor scene, framebuffer, RTT, fog, allocation or history-buffer owner is
  enabled. Those GPU backends remain separate integration work; no hardware
  performance or visual-parity claim is made.

## 2026-11-11 — upstream VMU size reconciliation

- Merge official KOS through 38aeee7e9, covering the two VMU payload-size fixes.
  Preserve the fork's existing logical-size/capacity/package-offset separation:
  reads, writes, SEEK_END, total, fstat and package writeback already operate on
  logical payload size rather than header-inclusive card allocation.
- No VMU implementation change is needed; retain the fork's exact payload EOF,
  overflow checks, gap filling and metadata handling. Package/chain host tests
  pass; physical VMU validation remains separate.

## 2026-11-05 — upstream reconciliation

- Merge official KOS through d81aa3fda: Maple receive-buffer cache preparation,
  MIE center-first wheel calibration, elf2bin destination/error handling, and
  kos-chain GDB Python/static-build and Windows-host maintenance.
- Preserve the fork's equivalent architecture-before-final-flags environment
  ordering, GCC fallback and SH4ZAM linkage when resolving upstream conflicts.
  No compiler-profile, language-default or dependency-pin change.

## 2026-10-26 — prepared directional lighting

- Add caller-owned basic/extended lighting snapshots that validate and normalize
  directional lights once for reuse across a batch. Preserve existing checked
  APIs, packed-color/error semantics and dynamic point/sample checks.
- Reuse one snapshot per frame in the scene workload, with an opt-in checked
  comparison. No heap allocation, hidden cache, FTRV batching or math-policy
  change. Reprepare when source values change; keep snapshots immutable in use.
- Host parity/sanitizer and scene tests, GCC16.2 builds/links and retained
  Flycast parity/state/complete-scene checks pass. Fixture light admission and
  normalization counts fall from 9,828 to 18. Preparation adds storage/copy cost
  and loses for single-reference host batches; hardware speed is unmeasured.

## 2026-10-26 — SH4ZAM v0.10 compatibility integration

- Advance the official submodule from `9a214a2` to `ad2f890`; build the new
  SH-4/software matrix wrappers and retire obsolete archive members. Refresh
  the exact-base patch, removing the public alignment correction now upstream.
- Document the native matrix/prepared-joint layout change and mandatory clean
  consumer rebuild. Preserve the FFT optimization override and math policy.
- Update the example version check, exercise the out-of-line matrix dispatcher
  on both backends, and restore explicit-patch checker regression coverage.
- GCC16.2 full fork build, C/C++ layout checks, both exclusive fiber-provider
  links, ADX-fiber link, focused host fixtures and selected Flycast checks pass.
  Hardware validation, performance claims and separate numerical investigations
  remain outside this compatibility acceptance.

## 2026-10-21 — checked network software retirement

- Close BBA admission before retiring TX, complete polled RX operations and
  owned DMA/callback tails; prevent late link events from reopening a stopped
  device and serialize worker lifetime, initialization and restart.
- Propagate retirement refusal before protocol/platform destruction or exec
  IRQ masking. Require exact typed checks for custom shutdown-pointer hooks;
  preserve the original refusal reason in a terminal diagnostic wait.
- Retain acquired/partial BBA hardware. Final NIC/SRAM/loader release remains
  held, so BBA-using exit/exec may deliberately wait indefinitely. This is not
  completion of the NetBSD port or physical-hardware validation.
- Host ASan/UBSan and GCC16.2 SH-4 build pass. Five SH archive/link cases,
  five real-library pointer probes and interpreter/dynarec scheduler probes
  pass. Mach-O archive cases explicitly skip; no hardware result is claimed.

## 2026-10-21 — project-driven P1 overlay example

- Convert the original direct-disc example to an explicit slot/member manifest,
  generated linker reservation and trusted package catalog. Remove the bespoke
  two-pass resident link and duplicate identity/ELF checking logic.
- Check the final reservation with the shared project tool; preserve the normal
  heap boundary and document the fixed layout's unused-gap cost. No runtime,
  shared linker, provider, package-format or MMU-default change.
- All 27 host tool tests and both GCC16.2 provider builds pass. Core and SH4ZAM
  fiber variants each pass Flycast interpreter/dynarec with unchanged A/B/A,
  suspended-return, escaped-reference and corruption results. Hardware remains
  unverified; overlay demand paging remains deferred.

## 2026-10-21 — explicit overlay project tooling

- Add a project manifest for game-selected slots and their fixed-linked members.
  Generate P1 linker reservations, member base fragments, trusted resident
  package metadata and per-member size/headroom reports using unchanged DCo@ v1.
- Check final resident P1 NOBITS reservations, section overlap and explicit
  heap/stack/RAM budgets; refuse unsupported resident address layouts.
- Host regression tests and actual GCC16.2 SH-4 member/catalog links pass,
  including deterministic output and invalid final-link bounds. No runtime,
  provider, storage or default build changes. Overlay demand paging is deferred.

## 2026-10-21 — explicit translated overlay consumer

- Add explicit DCo@ profile-2 packaging and `ovl_slot_create_vm`, using the
  existing resident executable VM owner. Fixed-P1 packaging and execution stay
  supported without requiring the MMU; no demand paging or implicit selection.
- Copy and zero through the bounded VM writer, verify/close before publication,
  and retain failed cleanup for retry. Preserve generation tokens, short locks,
  notification ordering and application-owned context lifetime across carriers.
- Add original direct-disc translated A/B/A fixtures, page/staging crossings,
  independent-thread preemption, retained yielding callbacks, safe admission
  negatives and actual-VM fault-injected cleanup retries. Document memory costs.
- Twenty packaging tests, O0/O2 host ASan/UBSan and 204 SHA comparisons pass.
  GCC16.2 builds and both exclusive fiber providers pass Flycast interpreter
  and dynarec. Hardware cache/IIX/timing, real boot/shutdown and whole-system
  memory high-water remain unverified; no Kernel/provider/driver edits.

## 2026-10-21 — resident executable VM foundation

- Add opt-in `kos/vm_exec.h` ownership for fully resident translated code,
  separate from ordinary-data VM APIs. Reserve fixed 4 KiB-aligned slots,
  prepare copied page permissions and write through bounded synchronous copies
  into private backing before publication.
- Preserve the old image on preparation failure. Once replacement begins,
  retain failed-load ownership until cache/TLB retirement and cleanup succeed;
  never release backing merely because publication or cleanup failed.
- Check the caller-owned selected context/ASID at admission boundaries and
  retire physical operand-cache, execution-address instruction-cache and TLB
  state before reuse. No scheduler/provider, storage or default-MMU change.
- Actual-code host/sanitizer and focused page/cache/TLB model tests pass.
  GCC16.2 target builds and original direct-disc A/B/A execution pass with
  core and SH4ZAM fiber providers separately in Flycast interpreter/dynarec.
  Hardware coherence/IIX/timing remain unverified. DCo@ translated loading and
  full cross-carrier/token/callback integration remain a subsequent slice.

## 2026-10-20 — fixed-P1 overlay runtime

- Add independent `DCo@` v1 packaging and restricted static-C SH4 ELF admission,
  preserving the entire original ELF and binding trusted package length/SHA-256.
- Add optional, explicitly built `libkosoverlay`: bounded single-pass direct
  `/cd` loading, exact BSS, cache-before-admission ordering and separate primary/
  close errors. Preparation failure preserves the old image; destructive-stage
  failure leaves the slot empty rather than publishing incomplete code.
- Retain images with stable generation tokens across fiber suspension and
  escaped references. Reject replacement while users remain; keep source,
  teardown and caller-context restrictions explicit. No shared Kernel, Fibers,
  Storage or dependency change, implicit scheduler, or executable-MMU service.
- Add an original two-member example with a real resident BSS slot, two-pass
  linker reservation checks, and direct-disc replacement/corruption tests.
- Eighteen host packaging tests, actual-C O0/O2 ASan/UBSan tests, 204 SHA
  differential checks and GCC16.2 target builds pass. Core and SH4ZAM-backed
  provider executables each pass Flycast interpreter and dynarec. Physical
  cache/timing/boot/shutdown and peak-resource measurements remain unverified.

## 2026-10-20 — overlay build foundation

- Integrate the previously prepared host-only SH ELF load-plan tool. Record
  image identity, execution slot, initialized ranges, exact zero tails and page
  permission intent without treating linker physical addresses as backing.
- Reject malformed, overlapping, out-of-slot and unsupported loading layouts;
  keep metadata deterministic and free of host paths. This is not a runtime
  loader, ABI certification, reservation or executable-MMU service.
- Nine host tests and GCC 16.2.0/Binutils 2.47 compile/link checks at P1 and P0
  addresses pass, including exact BSS, deterministic output and overflow
  rejection. No target execution, cache, DMA or hardware result is claimed.

## 2026-10-20 — sprite transform precision boundary

- Keep quaternion magnitude validation in a private non-inlined helper so
  GCC restores single precision before the sprite transform's SH4ZAM
  FIPR/FSRRA instructions. Preserve validation thresholds, error behavior and
  failure-atomic output; no dependency, public API or compiler-default changes.
- Extend cell regressions for scaled and signed planar rotations, small valid
  magnitudes, zero/near-zero and nonfinite rejection. Relink the target fixture
  when its KOS or SH4ZAM archive changes.
- GCC14 host and Clang16 ASan/UBSan tests pass. GCC16.2 incremental kernel build
  and affected target links pass; cell tests pass Flycast interpreter/dynarec,
  with additional O3, Os and O2 LTO consumer builds passing dynarec. Instruction
  inspection confirms the precision boundary; the broader SH4ZAM integration
  also passes dynarec. Physical hardware and timing remain unverified.

## 2026-10-20 — SH4ZAM quaternion update

- Advance the official SH4ZAM pin from `c18faab` to `9a214a2`, retaining the
  exact existing matrix-alignment patch and unchanged licenses/provenance.
- Add upstream's named XYZ/ZYX/ZXY/YXZ quaternion constructors, including
  16-bit-angle variants, and corrected XYZ Euler extraction. Document the
  deprecated constructor's YXZ-to-XYZ behavior change; no tracked fork caller
  needs migration. No graphics algorithm or fiber-provider change is made.
- Extend the shared host/target release fixture with independent quaternion
  composition, signed/odd u16 angles, Euler round trips, gimbal-lock orientations
  and Z-only extraction. Keep approximate extraction tolerances separate from
  the tighter constructor checks.
- GCC14 host release/cell tests and Clang16 ASan/UBSan release tests pass.
  Fresh GCC16.2 full build, integration/cell/fiber probe links and new C++ API
  compilation pass. Full integration passes Flycast interpreter and dynarec;
  physical hardware and GCC17 experimental-LRA behavior remain unverified.
- Standalone target cell test exposes an existing mixed-precision instruction
  scheduling failure: FIPR/FSRRA execute before single precision is restored.
  Both previous-pin and updated-pin consumers fail the same rotation assertion
  in Flycast. Track separately; do not count that target test as passing.

## 2026-10-20 — upstream reconciliation with GCC retained

- Integrate upstream through `5f834c134`, including the merged VMU timestamp
  and soft-gUSA PRs. Preserve the fork's existing timestamp implementation and
  logical-stack/fiber bounds checking with debug-I/O reporting unchanged.
- Adopt the upstream `env/` layout and optional experimental LLVM/LLD files,
  while retaining GCC as the default and preserving old environment entry
  points. Initialize architecture settings before composing final compiler
  and linker flags; keep SH4ZAM in the link group.
- Preserve GNU17/GNU++17 defaults. Environment-equivalence checks cover old/new
  entry points, implicit/explicit GCC and Dreamcast/NAOMI selection; logical-SP
  host regressions pass in GNU17 and C23. LLVM is not a validated fork toolchain.
- Fresh GCC 16.2.0/ARM GCC 8.5.0 full build and C++ chrono, VM4 direct-disc and
  IRQ-stack target links pass. No new emulator or hardware execution is claimed.

## 2026-10-20 — explicit read-only file residency

- Add file-owned virtual reservations with synchronous page prefetch, bounded
  resident backing, eviction and reload. Publish only fully initialized
  read-only pages; reuse per-file staging and preserve independent pin lifetimes.
- Keep source immutability and final consumer retirement explicit. Cancellation
  is not I/O abort, prefetch is not a lease, and close rejects active loads/pins.
  No automatic page-fault I/O, writeback, compressed paging or overlays are added.
- Add production-code host coverage and an ISO9660 /cd example selecting direct
  GD-ROM. Sanitizers pass 2,615,842 checks; GCC 16.2.0 build/link and recorded
  core/exclusive-addon interpreter/dynarec direct-disc probes pass. Provider
  probes reuse accepted archives with the fresh VM object.
- Physical media/cache/DMA, loader return, hardware timing and ISO mount-drain
  remain unverified. Existing unrelated drivers, providers and defaults are
  unchanged; the example does not use an embedded RAM filesystem.

## 2026-10-18 — resident page pinning and physical byte runs

- Add independent pin tokens for committed ordinary-data regions, with exact
  physical byte-run enumeration. Reject overlapping mapping/backing mutations
  until every covering token is released; preserve unrelated-page progress.
- Keep final ownership explicit: callers retire all handle users and consumers
  before release. Pinning does not submit DMA, synchronize caches, resolve
  faults, select an address space or automatically drain cancelled work.
- Production-code host/sanitizer tests, GCC 16.2.0 build/link and recorded
  core/exclusive-addon interpreter/dynarec pin and carrier-blocking probes pass.
  Provider links reuse accepted provider archives with the new VM object.
  Hardware DMA/cache, loader and emulator-alignment limits remain unverified;
  no VM-buffer driver adapter, file-backed paging or overlay loader is added.

## 2026-10-18 — prepared resident fault recovery

- Add explicit one-page zero-commit and guard tickets with thread-context
  preparation, resident-only fault resolution and separate ticket/page lifetime.
  Preserve fatal handling for unarmed or ineligible accesses; no exception-time
  allocation, I/O, blocking or provider switch is introduced.
- Add production-code host coverage and a full-state translated recovery probe.
  Host checks, GCC 16.2.0 builds/links and recorded interpreter/dynarec recovery
  and complete-provider tests pass. Real-loader return, physical teardown,
  dynarec alignment and target raw-gUSA/nested behavior are not certified.
- This is not DMA pinning, file-backed paging, managed stacks or overlays.

## 2026-10-18 — exception register dumps bypass stdio

- Send generic exception dumps directly to the selected debug device, retaining
  severity filtering, register values, text and stack/unwind calls. A bounded
  private integer converter avoids stdio and shared formatting storage.
- Sanitized host regressions and GCC 16.2.0 emitted-code checks pass. The generic
  fault reproducer now reaches its dump, panic and abort output in the tested
  interpreter; static dump stack use is unchanged. Backend progress, nested
  failures and existing stack formatter limitations remain outside this fix.

## 2026-10-18 — panic output bypasses filesystem locking

- Route panic and abort messages through debug string output so exception
  reporting does not re-enter the mutex-protected filesystem path. Preserve
  abort-message filtering and the existing teardown sequence.
- Actual-function host regressions, GCC 16.2.0 builds and recorded fatal-output
  emulator checks pass. Printed abort output is not proof of completed shutdown
  or loader return; arbitrary debug-backend progress is not guaranteed.

## 2026-10-18 — keep logical-stack recovery visible to the compiler

- Use `__is_defined()` in the saved-stack accessor so disabled soft-gUSA code
  remains compiler-checked. Preserve saved-r1 recovery, marker bounds and the
  existing fiber-aware scheduler checks; do not adopt upstream's deferred check.
- Route the host regression to the real KOS configuration macros. Host checks
  and GCC 16.2.0 consumer compiles pass; helper assembly is identical before and
  after at both O0 and O2 for soft-gUSA and non-atomic modes. No new hardware
  or interrupt-runtime validation is claimed.

## 2026-10-18 — opt-in resident virtual data regions

- Add explicit reserve/commit/protect/decommit/release/query APIs above the
  checked MMU helpers, with zeroed backing and rollback/retirement before reuse.
  Exclude OCRAM; retain caller-owned context/ASID selection and quiescence.
  Ordinary allocation, P1 access, scheduler and memory defaults are unchanged.
- Add focused production-code host regressions and a translated-data probe
  spanning page tables, core fibers and carrier preemption. Current-base host
  and sanitizer checks, GCC 16.2.0 builds/links and both private strict-MMU
  Flycast modes pass. A separate emulator alignment-test failure remains open.
- This is resident CPU data only, not paging, DMA pinning, managed stacks,
  fault recovery or executable loading. No hardware/cache/performance claim.

## 2026-10-17 — upstream empty command-line correction

- Merge upstream `8e704086ecd4990627b85fb4905770dfffe29c00`, including
  `310899d0`: pass a writable, null-terminated argument-pointer array to
  `main()` when `argc` is zero. Preserve fork MMU and shutdown sequencing.
- GCC 16.2.0 kernel rebuild and strict probe links pass. The startup argument
  probe and SH4ZAM integration probe pass in both Flycast modes. No physical
  hardware validation or unrelated startup-policy change is claimed.

## 2026-10-17 — SH4ZAM blend and software-backend update

- Advance the official SH4ZAM pin from `7747e5d` to `c18faab`, preserving
  licenses and the explicit exact-base matrix-alignment correction.
- Add weighted 3x4/4x4 accumulation regression coverage and route API guidance
  to upstream's new documentation site. Existing graphics algorithms remain
  unchanged; the update also fixes software-backend inverse-trig endpoints.
- Clang/GCC host consumers, sanitized release fixtures, fresh GCC 16.2.0
  kernel/addon builds and affected example links pass. The full integration
  probe passes in both Flycast modes. Runtime host endpoint checks reproduce
  the old fast-math NaNs and pass on the new pin. No hardware speed claim.

## 2026-10-14 — LZ4 frame and cancellation regressions

- Add a deterministic 4,693-case resident-frame corpus covering truncation,
  checksums, lengths, dictionaries, multiple blocks and buffer offsets. Each
  case exercises synchronous decode and three stepped output budgets.
- Cover cancellation after partial output, callback-time destruction refusal,
  and job/output reclamation before service continuation. Production decoder,
  service, executor and upstream LZ4 sources remain unchanged.
- All five host lanes pass: Clang GNU17/C2x, GCC GNU17/C23 and Clang ASan/UBSan.
  The GCC 16.2.0 Compact asset consumer builds/links against current core/addon
  archives. Scheduler/IRQ doubles do not prove real executor races; no new
  target execution, DMA/cache, hardware or performance validation is claimed.

## 2026-10-14 — direct-stream cancellation regression

- Extend the no-media fiber/disc probe to cancel queued transfers, active
  transfers and their parent sessions while holding transfer callbacks past
  parent destruction. Verify detached requests cannot be destroyed until their
  callbacks retire. Existing request-engine retirement guards are unchanged.
- GCC 16.2.0 probe build/link and strict warning check pass. Flycast interpreter
  and dynarec runs pass the stream suite (230 checks, six cleanups) and enclosing
  RAM/GAPS routing suite (six sibling steps, fourteen callbacks).
- Transport spies exercise real request/fiber/callback workers, not physical
  disc commands or DMA. Hardware/cache/media and global teardown remain separate.

## 2026-10-12 — exception-return guard and core fiber diagnostics

- Set BL together with RB before restoring saved SPC/SSR on both normal and
  forced exception return. Preserve saved task SR, register layout and public
  ABI; production code has no diagnostic instrumentation.
- Add an emitted-code regression, separate live-SR diagnostic and public core
  fiber-runtime probe. Correct the older local-switch probe's coverage claims.
- GCC 16.2.0 affected builds and target links pass. In Flycast interpreter and
  dynarec modes, corrected live-SR and both fiber probes pass; the original
  return sequence fails the live-BL negative control as expected in both modes.
- No physical-hardware exception-window, NMI/UBC, general nesting or exclusive
  addon-provider validation is claimed. Separate TLS/mutex findings remain open.

## 2026-10-12 — bounded acceptance workflow

- Owner subsequently authorized Integration to commit/publish routine reviewed
  changes to fork master once required gates pass, without another permission
  round. Unresolved designs, upstream PRs and history rewrites remain excluded.
- Keep one owner, patch and compact handoff per issue; reuse matching evidence
  and limit Integration rechecks to the actual diff and acceptance gaps.
- Return specific corrections to the owner and integrate the delivered patch
  rather than rebuilding it from a second investigation. Preserve explicit
  source, runtime and hardware gates.

## 2026-10-12 — upstream TCP close retirement

- Merge upstream `568c3404c292a941bcf550465bd968f4fa249aa2` unchanged: reset
  established connections closed with unread data or receiving payload after
  application close, and bound selected closing states when the peer disappears.
- Fresh isolated GCC 16.2.0 utilities/kernel/addon build and HTTP server example
  link pass. Existing warnings remain. No packet-level runtime, emulator or
  hardware validation; BBA shutdown findings remain separate. SH4ZAM unchanged.

## 2026-10-11 — subsystem-owned review-ready delivery

- Make the assigned subsystem responsible for investigation, implementation and
  focused validation, with an exact diff/evidence handoff for Integration review
  and authorized commit. Return corrections to the owner instead of routinely
  reimplementing findings in Integration.
- Retain the source gate, isolated ownership, shared-interface coordination and
  explicit blockers; replace the blanket findings-only/pre-code-review default.
  Documentation-only workflow change, not a runtime fix or validation claim.
- The subsequent all-helper restart permits a bounded parallel round with
  isolated ownership; review/master integration remains serialized and specific
  research/design holds remain in force.

## 2026-10-11 — SH4ZAM update and local alignment correction

- Advance SH4ZAM from `ae8d4c1` to official `7747e5d`, retaining its source
  history and license. Carry an explicit exact-base matrix-alignment patch;
  setup applies it on request and verification rejects unexpected changes.
- Let native matrices/software state retain their required vector alignment.
  Keep raw-buffer XMTRX paths independent of that type alignment, preserving
  existing SH-4 instruction strings, dispatch checks and precise memory spans.
  The KOS memcpy bridge no longer requires equal native/legacy alignment.
- Isolated validation: eight GCC/Clang host-suite runs and a Clang sanitizer
  run pass; Mac utilities rebuild; GCC 16.2.0 force-rebuilds kernel/addons and
  links six integration/context examples. Focused SH-4 O2 wrapper assembly is
  unchanged apart from source-line annotations. Inherited build warnings remain.
- Follow-up canonical rebuild: utilities, kernel/addons and the six selected
  examples rebuild; all eight host-suite runs pass. SH4ZAM integration (including
  native/raw alignment) and the core fiber context probe pass in Flycast v2.7
  interpreter and dynarec modes. Existing unrelated source edits are preserved;
  this dirty-checkout run does not accept those edits as reviewed changes.
- Rebuild other consumers before use because native containing-layout strides
  can change. No hardware or performance claim; alternate fiber bundles and
  unrelated dirty experiments remain outside this validation.

## 2026-10-10 — upstream IRQ compiler-state correction

- Merge upstream `84ed47b77b2c7823c13e48aea32e4f4c0f3d5b14`: declare the T
  register clobbered by `arch_irq_restore()` so compiler condition-state
  tracking accounts for SR restoration. IRQ masks, saved values and the
  separate exception-return sequence are unchanged. SH4ZAM stays pinned.
- Fresh GCC 16.2.0 SH-4 kernel/addon/utility build and four synchronization/
  context example links pass. Focused C/C++ IRQ-header probes pass at three
  optimization levels; no old-code wrong-branch failure was reproduced.
- GCC 14.4 logical-stack host tests pass. Document the Clang host-header
  limitation; legacy general-threading/C++ examples retain their unrelated
  warning exceptions. No emulator or physical-hardware validation is claimed.

## 2026-10-10 — publication of reviewed integration fixes

- Publish the accepted fiber-event ownership, disc-request retirement and
  ordinary PCC1 single-admission changes as separate focused commits, followed
  by their fork guidance and decision records. Complete fiber bundles and
  upstream PR branches are unchanged.
- Rechecked the exact source against the retained October 3 validation
  artifacts and reviewed the outgoing diffs. The test/build results below are
  retained evidence, not newly executed tests for this publication pass.
- Kernel TLS, mutex and condition-variable findings remain research awaiting
  bounded implementation and regression work. Other unaccepted subsystem
  candidates and private research are not part of this publication.
- No new emulator, physical-hardware, DMA/cache timing or FPS claim is made.

## 2026-10-03 — sequential subsystem implementation policy

- Clarify that Kernel's phased investigation covers its complete primary/shared
  responsibility, starting with coverage and whole-startup mapping, rather than
  treating G2-focused lifecycle work as the entire scope.
- Record D17 and a dependency-ordered implementation plan with one lead lane,
  explicit completion gates and mandatory recorded documentation/SDK/Ghidra
  evidence before dependent changes. Source-only exceptions need review.
- Guidance only; no runtime changes or new validation claims in this iteration.

## 2026-10-03 — request retirement and single-pass cooked-cache loading

- Retain disc requests until completion handling, worker references and callbacks
  retire. Destruction rejects live internal owners; callback-free waits preserve
  wait-then-destroy behavior, while callback-bearing ordinary waits remain early.
  DMA stop policy, GAPS ownership and direct-disc defaults are unchanged.
- Add ordinary PCC1 header-only sizing and single-admission loading APIs, including
  module exports. The chunk-scene consumer now validates the payload once instead
  of three times and avoids redundant native-cache scans. Existing checked APIs
  remain supported; failed admission leaves output storage and draw state intact.
- Fresh isolated validation: 14 modeled request cases pass ASan/UBSan; cache tests
  pass normally and with sanitizers, including 1,888 mutation comparisons; scene
  integration/failure-cleanup checks pass using final public headers. GCC 16.2.0
  rebuilds affected SH-4 code and links three disc consumers plus chunk-scene
  against checkout-local archives. Unchanged build prerequisites are reused.
- These are local integrations, not published branch updates. No new emulator,
  physical-console, timing or FPS result is claimed.

## 2026-10-03 — fiber event ownership and graphics work direction

- Check the caller's fiber-runtime ownership before an already-signaled event
  can return success. Foreign and unattached callers receive `EXDEV`; preserve
  IRQ rejection, owner-main immediate success and child-fiber parking behavior.
- Clarify the public event-wait contract and add the focused ownership cases
  to the existing fiber-sync example. The core provider gains no SH4ZAM or
  Service Executor dependency; alternative provider branches are unchanged.
- Integration reran all 11 modeled host cases with Clang ASan/UBSan successfully
  and rebuilt the affected SH-4 code/example with GCC 16.2.0. Unaffected isolated
  build prerequisites were reused. Reviewed helper interpreter/dynarec logs
  each pass 42 ownership checks and the original synchronization sequence;
  no fresh emulator or physical-console run is claimed by integration.
- Record the accepted host-preparation/repeated-check-removal direction in D16.
  Single-admission cooked-cache loading is assigned work, not delivered code.

## 2026-10-01 — upstream ancestry and MMU example reconciliation

- Merge upstream from `7d0972e32d2d9e7af8d90f52bf0eb5a4dec1bfd7` through
  `d458073c00025f065cc68bebb8ef15ea83264e2b`, preserving the fork's direct-I/O
  defaults and previously adapted ISO9660 locking rather than replacing them
  with upstream's single-lock implementation.
- Retain shared SQ mappings (`SH=1`) through the fork's P2 helper. Add the
  upstream ASID example using startup-owned MMU lifecycle and checked mapping
  failure handling. Keep the existing whole-object keyboard initialization.
- Adopt unsigned Maple enumeration indexes and upstream documentation while
  retaining checked function descriptors and NULL results for invalid masks.
  Update the controller snapshot example's out-of-range index accordingly.
- Import upstream's TCP poll-wakeup lock-order fix and GCC 13.5 profile/patch
  maintenance. The active GCC 16.2 toolchain and pinned SH4ZAM revision
  `ae8d4c190bc52d4e01e8ec7a0a9b5a7b4fd7d69b` are unchanged.
- Host validation: MMU page and TLB models, SQ ownership, all 41 ISO9660 cases,
  and a focused Maple enumeration probe with ASan/UBSan pass. These do not
  establish physical cache, bus or DMA behavior.
- A fresh isolated build of the kernel, addons and utilities passes with SH-4
  GCC 16.2.0 (GNU17 kernel). ASID, controller snapshot, asynchronous ISO9660
  and direct ISO9660 examples compile with GNU17/Wall/Wextra/Werror and link.
  Maple header checks pass for GNU17 and GNU++17. Inherited build warnings
  remain; no emulator or physical-hardware run was performed.

## 2026-10-01 — ISO9660 cache lifetime and storage guidance

- Keep shared sector-cache bytes protected through foreground parsing/copying
  on both backends. Adapt upstream `aeee10d9b2de2d6644be5f303921baa9079717bb`
  without forcing direct async admission under BIOS stream serialization.
- Preserve short descriptor publication/finalizer locking, deferred remount,
  generation-aware snapshot invalidation and callback reentry. Keep I/O errors
  distinct from missing paths and reject failed mount reads correctly.
- Add a production-driver host fixture: 41/41 cases pass on integration rerun.
  Storage also reports 41/41 with ASan/UBSan; its transport, requests and VFS
  scheduling are modeled. Driver and two consumer objects compile with SH-4
  GCC 16.2.0/GNU17/Wall/Wextra/Werror; no full target link or hardware result.
- Correct direct-DMA documentation for segmentation/deadlines, callback
  retirement, caller-owned GAPS leases and existing cooperative stream APIs.

## 2026-10-01 — Kosh and Conio baseline import

- Include editable Kosh and Conio addon sources at upstream revisions
  `535a1f04c141aa61ae176dc2d11c373ab8b6c493` and
  `36c234b93c6ba44b58417c18b45828ec62b4d1c2`, respectively, preserving author
  notices and KOS licensing. Record upstream provenance in each addon README.
- Use in-tree header routing and addon archives; remove upstream Makefile
  writes into kos-ports. Neither library is auto-started or kernel-linked.
- Runtime sources/headers are unchanged; interactive console support remains future work.
- Validation: both archives compile with SH-4 GCC 16.2.0, GNU17, -O2,
  -m4-single. Existing basic, debug-I/O and Kosh examples link to the new
  archives, checked in linker maps. Link smoke uses existing core/SH4ZAM
  artifacts, not a fresh full-kernel build. Inherited keyboard-deprecation and
  directory-entry const warnings remain. No emulator/hardware run.
- No console feature or inherited runtime behavior changes in this import.

## 2026-10-01 — project handoff foundation

- Add `AGENTS.md` for safe fork maintenance and subsystem coordination.
- Add `notes.md` distinguishing accepted decisions from implementation status.
- Start this fork-specific iteration log without altering upstream release notes.
- Adopt the owner's KOS Experimental project name. Relocate the local checkout
  and repair its Git/submodule registration without changing commit history.
- Add 21 selectively loaded component guides under `doc/agents`, with source
  entry points, contracts, interface partners, tests and handoff boundaries.
- Assign AICA audio to a dedicated sixth subsystem lane, with distinct
  ARM firmware/toolchain, SH-4 host and DSP validation responsibilities.
- Add dedicated LZ4 and Kosh addon lanes and two guides (23 total).
  Record the owner's Kosh-based parity direction, including substantial Conio
  changes where justified. Initial assignments are source/design audits only.
- Require relevant shared-source/tool consultation for subsystem investigations,
  with pinned binary-analysis evidence and original-reference preservation.
- Inventory 1,390 unique changed/local/side-branch-only paths against pinned
  snapshots. This is a routing audit, not a full correctness certification.
- Validation: documentation structure, source anchors and privacy checks only;
  no runtime changes, target build, emulator run or hardware test in this pass.
- Guidance belongs to the experimental fork, not a blanket upstream submission.
  Private research and host-specific handoffs remain outside the repository.

## 2026-10-01 — documentation publication cleanup

- Master commit: `ebfee67bccd106ca2478f2b6365b7a8462eaed8b`.
- Remove eight unapproved documentation paths from affected published branch
  tips and repair references; corresponding cleanup commits cover eight branches.
- Verified planned documentation-only diffs and scanned all 30 published tips.
- Runtime code and pre-existing local edits were unchanged. Published history
  was not rewritten; local recovery material is kept outside the repository.

## Baseline before maintained iteration records

Selected committed milestones, not a complete retrospective changelog:

| Commit | Recorded change |
| --- | --- |
| `c78d405d4` | Interactive 2D/3D rendering showcases |
| `b86108d1e` | Bounded toon color rounding through SH4ZAM |
| `fa4f144b4` | Cooperative direct-stream waits in the fiber-disc adapter |
| `17996703a` | Direct reads into caller-owned GAPS leases |
| `10b70ede9` | Halt when DMA cannot relinquish its destination |
| `a49ac5762` | SH4ZAM dependency update after v0.9.1 |
| `e861241ac` | Upstream merge through `7d0972e3` |

Milestones above were confirmed in history, not retested during documentation
setup. Uncommitted graphics, G2 and NetBSD-port work is not a released milestone.

## Entry convention

For each accepted iteration: date and ID; subsystem; before/after commits (or
explicitly uncommitted); what changed and why; exact validation evidence and
limits; compatibility/dependency impact; remaining risks and next action.
Keep detailed logs and private paths outside this file. Link reviewable commits
instead of copying every experiment into the published changelog.
