# SH4DER-PVR for KOS Experimental

Pinned dependency: [JiltedValkyrie/SH4DER-PVR](https://github.com/JiltedValkyrie/SH4DER-PVR)
at `b61c48de803e9363640b2225232017ecaa885443`. Initialize these dependencies
from the KOS root:

```sh
git submodule update --init -- addons/libsh4zam/upstream addons/libsh4der/upstream
git -C addons/libsh4der/upstream submodule update --init -- third_party/kosmaths
```

The addon and its consumers use KOS's SH4ZAM pin. The public upstream colour,
look, PSM raster, SQ sender and view-cull headers also use KOSMOS Maths at
`026cad788a378c08b7676016acad064367c46367`. Use the flat header names
(for example, `<ksma_colour.h>`); older `<kosmaths/...>` includes still work.

Use `<ksma_mesh.h>` to validate and adopt indexed records or bake them in
strip order. The mesh retains a pointer to the polygon header, so keep that
header alive while drawing. `<ksma_mesh_lit.h>` and `<ksma_mesh_lit2.h>`
provide lit submission. `<ksma_light2_pass.h>` can update vertex colours in
place. For two-bone seams use `<ksma_seam.h>` or `<ksma_seam_pair.h>`.
Nonempty seam and light passes overwrite XMTRX. Reload the draw matrix
before submitting a mesh. These helpers are opt-in. Compact keeps its
existing clipping and submission paths.

Use `<ksma_twiddle.h>` to prepare a 4-bit paletted texture in RAM before
upload. `<ksma_strips.h>` provides short-strip projection and clipping
handoff; use `ksma_strips_capture` for RAM output. Its vertex helpers are
available in `<ksma_vertex.h>`. Direct store-queue senders require an
appropriate submission context. KOS retains scene, list and DMA ownership;
the addon does not link SH4DER's standalone PVR transfer queue or scene hooks.

Rebuild the addon and consumers of its inline headers after updating the pins.
The upstream weather effects and device backend are not enabled by this update.

When upgrading a built checkout from `32912914`, clean this addon before
rebuilding: old dependency files name sources under `sh4dow-dc/src/` that
now live in `src/`. Recompile consumers of the inline headers as well.

This addon supplies effect computations to the existing KOS Experimental
renderer. It does not install a renderer, acquire PVR ownership, begin scenes,
allocate VRAM, sample the scanout buffer, change fog or manage render targets.
Applications explicitly link `-lsh4der`; KOS already supplies SH4ZAM.
There is no new global fast-math policy.

### Compact cache and textures

Use `sh4der_kos_chunk_cull` to reject batches of world-space spheres before
capture. The view looks along positive Z. For large projected faces,
`sh4der_kos_chunk_split` emits independent triangles into caller storage.
Split after clipping and account for strip parity. Each division factor n
costs 3n² vertices. Measure the tradeoff on the actual scene.
The lower-level transform and upright cylinder helpers are available as
`<ksma_xform.h>` and `<ksma_ray_cylinder.h>`. The cylinder helper tests
the closest horizontal approach, so its distance describes that point.

Include `<sh4der_kos_chunk.h>`. After `pvr_chunk_model_cache_draw_prepare`,
pass view positions indexed by source vertex to `sh4der_kos_chunk_capture`.
Reuse one scratch area across strips. For a positive count, bind the
strip's cached material and pass the vertices to `pvr_geometry_sink_emit`
on the same sink. Skip zero; handle errors before submitting a header.
This path handles positive view Z, near-plane clipping, up to 32 corners
and constant offset color. Keep the existing draw path for other cases.

Use `sh4der_kos_chunk_pal4` only for newly generated linear indices.
Keep the palette separate. Upload the returned image with
`pvr_chunk_texture_image_upload` or use a matching KOS asynchronous
surface request. Keep RAM until transfer retirement and the surface
through the last render ticket. Do not twiddle cooked PTX1 data again.
The [test](../../utils/sh4der-compact-test/chunk-test.c) shows both
adapters and a Dreamcast-only DMA upload and readback.

The standalone SH4DER queue uses Holly PVR-DMA, not KOS's channel-2
upload path. It depends on its own scene hooks. A failed queue job can
still have an active transfer; do not treat its callback as permission
to reuse either buffer. The adapter does not install those hooks.

### Scheduling transfers

Use `sh4der_kos_batch_budget` once per gap to limit new transfers in bytes.
Refill with enough space for the next whole surface. Pause before a disc read,
poll until idle or retired, then resume the live batch after the read. Each
pause needs a matching resume. Keep job storage alive while jobs remain.
For glow, draw from a separate ready pair while the next pair loads. Switch
only after success and respect the previous pair's last render ticket.

The optional `dma-bench.elf` target in `utils/sh4der-glow-test` compares
8 and 32 KiB uploads with a byte check on a standalone Dreamcast. It assumes
exclusive channel 3 ownership and idle rendering and storage. The production
batch continues to use the KOS texture and readback APIs.

Use [sh4der_kos_transfer.h](../include/sh4der_kos_transfer.h) for a FIFO
of whole textures. The addon borrows your job array. KOS submits checked
channel-2 uploads and [Holly readbacks](../../doc/pvr-readback.md) one at
a time. Example for a completed render target and a prepared focus image:

```c
sh4der_kos_batch_t batch = {0};
sh4der_kos_transfer_t jobs[] = {
    {.kind=SH4DER_KOS_CAPTURE, .ticket=writer, .surface=&target,
     .dst=copy, .bytes=target.byte_size, .frame=&binding, .snapshot=&id},
    {.kind=SH4DER_KOS_UPLOAD, .ticket=last_reader, .surface=image.surface,
     .src=blur, .bytes=sizeof(blur)}
};
int rc = sh4der_kos_batch_begin(&batch, jobs, 2);
if(rc == 0) {
    do {
        rc = sh4der_kos_batch_poll(&batch);
        if(batch.jobs)
            thd_pass(); /* or do independent CPU work */
    } while(batch.jobs);
    /* rc == 1: both outputs valid. Otherwise check errno and batch.completed. */
}
```

Keep the jobs, bindings, IDs and aligned payloads alive until `batch.jobs`
is NULL. The render ticket for a capture identifies its writer; the ticket
for an upload covers the destination's **last reader or writer**. Submit
glow as one `SH4DER_KOS_GLOW_PAIR` job; neither map is published alone.
Sample an existing snapshot with `sh4der_kos_frame_sample_ram`. If only
the sparse grid is needed, keep using `sh4der_kos_frame_read` directly.

Poll on the scene owner thread. Starts wait for the entire scene, not
just a TMMP pass. Retire list flush tickets yourself. Do not begin another
scene during a transfer. On a deadline call `sh4der_kos_batch_cancel`
and keep polling: cancellation skips unstarted work, never aborts DMA.
Use heap jobs for movable textures. `sh4der_kos_batch_compact` updates
queued handles; the caller still updates its own handles and headers.
Run `make transfers` in [sh4der_scene](../../examples/dreamcast/pvr/sh4der_scene)
for the two-pass atlas check and `make readback` in
[sh4der_world](../../examples/dreamcast/pvr/sh4der_world) for RTT sampling.

### Material lighting and effects

For independently lit Compact material volumes, include
`<sh4der_kos_routed_lighting.h>` and link `-lsh4der`. Prepare a caller-owned
plan when the light set or material routing changes. Each mask bit selects
one of up to three directional lights. For textured packets, each volume
has a base and an additive offset mask. Color-only packets accept base masks.
Pass `sh4der_kos_routed_lighting_vertex` and the plan to the admitted
two-volume draw. Directions and normals must be unit length in the same
coordinate space. The callback replaces the selected RGB fields and preserves
their alpha bytes. A zero mask gives black unless the caller supplies ambient.
The optional ambient pair can be inherited or explicitly overridden inside.

The reusable `<sh4der_kos.h>` adapter binds model-indexed sidecars once and
composes blade/holo, AO and posed limb shadows through Compact's existing
callback. See [coverage and contracts](COVERAGE.md) for exact available features
and validation limits. For a prepared UV warp, use
`<sh4der_kos_uvwarp.h>` directly as the Compact vertex callback or chain it
before an existing color effect. Install it only after prepare succeeds.
For reflections, water, transmission, heightfield shadows, light pools and
sparks use `<sh4der_kos_world.h>`. The [Compact world example](../../examples/dreamcast/pvr/sh4der_world/)
shows the KOS passes and their resource lifetimes. With the fork environment
sourced, build `addons/libsh4der` and then the example with make.
For a projected water grid, `<sh4der_kos_geometry.h>` provides
`sh4der_kos_water_strip()` to split strips around near-zero-area triangles.
Supply clipped/projected rows and scratch,
and submit the returned packets with culling disabled. The world example
uses it on displaced Compact vertices before a KOS-owned render.
The upstream planar, spark, bolt, mote and PVRX submission or device backends
are not linked. Use the fork's PVR interfaces for scene and device ownership.

The accepted build profile is the fork's ordinary `-O2` without fast-math.
Inline helpers also inherit their application's flags. The bundled foot-shadow
host test fails its exact fade-height endpoint under upstream-style fast-math;
that profile is not validated here. Do not interpret a successful compile as
numerical parity at those boundaries.

## Included computations

The archive builds upstream `sh4der_core`, `sh4der_blade`, `sh4der_holo`,
`sh4der_bloom`, the CPU mesh portion of `sh4der_torch`, and the bundled `sh4dow_dc` and `sh4dow_foot` CPU sources.
Use headers such as `<sh4der/sh4der_blade.h>` and `<sh4dow_dc.h>`.

- Blade/beam energy and hologram vertex colors: prepare once per instance/frame,
  then feed colors through Compact's existing `prepare_vertex` callback.
- Geometric bloom: caller-owned positions, intensities and triangle indices;
  route through KOS geometry projection, clipping and submission.
- Limb self-shadow and foot-cone geometry: caller supplies posed limbs, collision
  plane, buffers and draw policy. SH4DOW's XMTRX batch helpers replace matrix
  state; finish that batch and restore the renderer's matrix before drawing.
- Header-only calculations (grading/exposure, AO preparation and effect mesh
  helpers) are available without enabling their upstream GPU backends.

Static bind-pose hologram weights and applicable static AO should be prepared
on the host or at asset load, not rebuilt for every frame. Timed effects use
their documented tick/time units, not an assumed display frame rate.

## Native effect integration

The upstream native framebuffer, glow, warp, trail, lens, focus, visor, torch GPU,
chromatic-aberration and shafts source files are **not** in this archive.
Headers can declare their GPU functions, but those functions are not provided
by this adapter. Do not separately link the upstream all-in-one archive to
fill them in: it would reintroduce competing state and resource ownership.

Use the `sh4der_kos_*` headers for retained-frame sampling, glow, warp, trail/TAA,
lens, focus, visor, torch, chromatic aberration, shafts, exposure and screen
cavity. They prepare caller storage and complete packets/meshes for existing KOS
sinks. Images/history are explicitly borrowed; producer completion does not
retire later readers. Bind/rebind at resource boundaries and reset history on
cuts, resize and PVR restart. Fog and global texture stride remain caller-owned.

Host-bake static weights, crease AO, masks, LUTs and fixed geometry. Native
checks under `utils/sh4der-*-test` cover original retained RTT fixtures and
Compact poses; normal/sanitizer host checks, SH-4 links and emulator readback
are separate from physical-hardware visibility and performance qualification.
Glow feedback is an estimate after bilinear filtering/quantization/clipping;
use pre-effect capture for exact source data. See COVERAGE.md for contracts.

## Licensing and attribution

Read [SH4DER-PVR's license](upstream/LICENSE) and the bundled
[original SH4DOW-DC notice](LICENSE.SH4DOW-DC). These are custom licenses,
**not MIT**. Both require attribution/notice preservation and restrict sale
of the original or substantially similar derivatives as standalone libraries,
plugins or software packages. Their stated permission for incorporation in
larger personal/commercial products does not remove those conditions.

Preserve credits for Jilted Valkyrie (SH4DER-PVR and SH4DOW-DC),
Falco Girgis and contributors (SH4ZAM, MIT), and Jilted Valkyrie
([KOSMOS Maths, MIT](upstream/third_party/kosmaths/LICENSE)). This
adapter does not relicense any dependency under KOS's license.

## Cone spotlight for an ordinary Compact cache

Include `<sh4der_kos_spotlight.h>` and link the optional addon with `-lsh4der`.
Prepare the lamp when its pose, color, cone or attenuation changes. Supply the
plan and `sh4der_kos_spotlight_vertex` to `pvr_chunk_model_cache_draw_emit`.
Distance and angular falloff modulate authored base RGB. The callback uses the
resolved position and normal in the light's space, and preserves all other
packet fields. See the [moving room example](../../examples/dreamcast/pvr/chunk_spotlight/).

## Shadowed Compact receivers and impact particles

Use `<sh4der_kos_scene.h>` for palette-lit receivers, impact particles and camera shake.
Prepare receiver RGB once per changed light, pose or shadow map using world-space positions.
Bake fixed colours, bounds and the impact atlas on the host when the asset is static.
The Compact vertex callback replaces base RGB and preserves authored alpha, offset colour and UVs.
Build the culling planes from the same camera used for the draw. Apply impact shake to a fresh
camera copy each frame so translation and roll do not accumulate.

The [scene example](../../examples/dreamcast/pvr/sh4der_scene/) compares a shadowed receiver,
impact particles and shake in a render target before displaying the live scene. A triggers a
bullet impact, B triggers a rocket impact and Start exits. The atlas occupies a movable texture
slot. The renderer pins it for each sampled scene, caches the three blend headers by generation,
and retires the matching ticket before relocation. SQ-format particle records go through the
selected KOS geometry sink. The application owns list ordering, submission and presentation.
