# Compact-model texture and material binding

Compact polygon streams store small texture identifiers rather than VRAM
addresses. The resource-binding layer resolves those identifiers into existing
checked PVR texture surfaces while keeping the namespace, allocation, and
lifetime policy in application-owned memory.

## Texture tables

`pvr_chunk_texture_table_t` is a bounded array of identifier, palette, and
surface bindings. Identifiers must be strictly increasing, so an admitted
`pvr_chunk_texture_table_view_t` provides deterministic logarithmic lookup
without allocating an index.

Table admission checks:

- the complete array address range;
- the 13-bit identifier range and strict ordering;
- checked surface metadata and an allocated 64-bit VRAM binding;
- capacity against both the encoded surface size and remaining VRAM; and
- palette selection: zero for ordinary textures, 0-3 for 8-bit palettes, and
  0-63 for 4-bit palettes.

The view borrows both the entries and their surfaces. They must remain
immutable while a compact-model emission uses the view. Releasing or rebinding
a surface first invalidates the application contract; KOS does not retain the
surface or hide a reference-counted texture manager.

## PCM2 resource manifests

PCM2 assets may carry a pointer-free `PRT1` resource section. Its strictly
sorted entries contain only the same stable 13-bit texture identifiers used by
the polygon stream plus primary/secondary usage bits. It deliberately stores
no path, live pointer, VRAM address, palette policy, or allocator state.

`pvr_chunk_resource_section_open()` checks framing, reserved bytes, ordering,
identifier ranges, and both checksums. The indexed accessor and binary search
then allow loaders to enumerate requirements before model rendering.
`pvr_chunk_resource_section_validate_model()` proves that the manifest exactly
matches every texture record, while `validate_table()` proves that a caller's
already-admitted surface table covers the manifest.

Fixed-slot users can pass the same view to
`pvr_chunk_resource_section_prepare_residency()`. It pins each identifier
through the existing residency adapter and palette callback rather than
creating another cache. Successful pins remain caller-owned and are released
with `pvr_chunk_residency_binding_release()`. Applications which omit the
section continue to use model scanning and pay no manifest storage or work.

## Material resolution

`pvr_chunk_material_resolve()` copies an application-supplied polygon context,
applies the compact draw state, and publishes an ordinary checked
`pvr_material_t`. The base context continues to define policy that model data
does not own, including the target list, depth comparison and writes, clipping,
fog, texture environment, and color clamping.

The resolved compact state supplies:

- source and destination blending;
- primary and secondary texture identifiers;
- surface format, dimensions, address, and mipmap presence;
- filter, mip bias, UV flip and clamp, and supersampling;
- alpha use, flat or Gouraud shading, double-sided culling; and
- specular-header enablement.

Missing identifiers report `ENOENT`. Invalid model state, mutated surface
metadata, incompatible one/two-volume contexts, and invalid palette or mip
state leave the destination material unchanged.

## Resolved contexts and material roles

`pvr_chunk_material_resolve_context()` exposes the same checked result before
header submission: a copied polygon context plus its compile flags. It shares
the regular resolver's mapping and checked compiler, including two-volume
validation. Failure leaves the destination unchanged. The ordinary material
resolver still compiles only once and does not copy an extra output context.
Resolve during preparation and reuse the result while draw policy and resource
bindings remain unchanged; there is no need to repeat that validation for each
recipe step.

This connects resource identifiers to the existing compound-material APIs:

- Resolve a mipmapped surface, then pass its context and flags to
  `pvr_material_compile_trilinear()`.
- Resolve color and bump inputs separately from a texture table, then pass
  their contexts to `pvr_material_compile_bump()`. The recipe uses one shared
  compile mask: require equal flags or deliberately choose a common sampling
  policy, rather than silently merging different supersampling requirements.
- Resolve surface and lightmap/emissive inputs separately, then pass their
  contexts and individual flags to `pvr_material_compile_lightmap()` or
  `pvr_material_compile_emissive()`. Replay the prepared geometry with layer UVs
  and unlit tint; lightmap alpha must be 255 and emissive alpha zero.

The recipe compilers retain their narrower profile checks; successful context
resolution alone does not guarantee recipe admission. Callers retain scene,
list, clipping, UV generation and matching-coverage responsibilities. The
[material recipe example](../examples/dreamcast/pvr/material_recipes/) resolves
two distinct texture identifiers and checks its resulting TA packets against
independently configured contexts before rendering.

Resolved contexts borrow VRAM addresses. They neither pin resources nor retain
a table: keep allocations valid through render completion and resolve again
after rebinding. Residency users must explicitly pin every recipe input,
including auxiliary textures absent from the model's own resource manifest.

Texture identity is not a shading role. One resource may serve different roles
in different draws. Unlit and environment-map vertex policies already exist;
this API does not introduce per-material authored role metadata, automatic
shader selection, another material manager, or a model-format revision.
The layer recipes provide explicit lightmap/emissive composition. Authored
unlit base-color import is supported; importing auxiliary roles and selecting
their recipes from serialized assets remain separate work.

## Auxiliary layer preparation

`pvr_chunk_material_layer_t` is optional caller-owned metadata for one textured
lightmap or emission input: role, existing texture/sampler state, RGB tint, and
two affine UV rows. It does not assign a global role to a texture identifier,
allocate storage on every strip, or change any serialized model/cache layout.
Applications associate the descriptor with their selected draw/material.

Pass an already-resolved surface plus the layer descriptor and existing texture
table to `pvr_chunk_material_resolve_layer()`. The helper resolves the auxiliary
surface, including palette and texture address conventions, and calls the
existing checked recipe compiler. Surface and layer sampling flags remain
independent; the surface's stream mip override cannot leak into the layer.
Unsupported trilinear/bump/two-volume/coverage combinations remain errors under
the recipe contract. Failure preserves the previous recipe. All input storage
must be disjoint from output and remain valid while used.

For the recipe's auxiliary step, supply canonical geometry and the chosen UV
set to `pvr_chunk_material_layer_prepare_vertex()`. It maps UVs, supplies the
unlit constant tint, sets role-specific neutral alpha, clears offset color, and
copies command, position and depth unchanged. It supports in-place use and
leaves output unchanged on invalid metadata, nonfinite UVs or mapped overflow.
The same helper works after raw or prepared geometry generation. It does not
select a UV attribute set, run lighting, clip geometry, or submit anything.
UV mapping must follow the same clipped geometry; never rerun surface lighting
on the layer or multiply the tint by the already-lit surface color.

Use identity rows `{{1,0,0},{0,1,0}}` when no UV transformation is needed, and
`0x00ffffff` for an untinted layer. Lightmap vertex alpha is 255, emission alpha
is zero, independent of the source surface opacity. Constant-color vertex
tests cover a nonidentity transform; the example checks headers against an
explicit-context reference and verifies position/depth preservation on target.

Preparation adds no allocation, worker, scene owner, resource pin or hidden
cache. Pin **both** resource inputs until rendering completes. The existing
PRT1 manifest still describes only texture usage in the polygon streams and
does not automatically pin a layer supplied out of band. The descriptor is
not a binary asset record: per-material association, independent UV-set data,
and importer/loader validation are required before auxiliary glTF materials
can be admitted. Those imports remain rejected until that path is implemented.

The [PML1 section codec](pvr-chunk-layers.md) now provides pointer-free
model/source-strip associations, explicit serialization, immutable lookup and
model-array bounds validation. It decodes into the same runtime layer type.
Required PCM2 layer sections are consumed by the explicit layer-aware scene
loader and rejected by geometry-only loaders. Table validation and auxiliary
pin preparation share the ordinary residency adapter. Independent UV-set import
and automatic recipe selection remain separate work.

## Renderer integration

`pvr_chunk_material_binding_t` copies the base context and admitted table view
into a small caller-owned callback adapter. Its begin-strip callback resolves,
compiles, and submits exactly one material header through either the current
PVR list or an explicit buffered list. It can be passed directly to
`pvr_chunk_model_emit()` and `pvr_chunk_model_emit_two_volume()`.

The adapter never begins or finishes a scene or list. It owns no texture,
model, namespace, material cache, allocator, thread, fiber, clock, or callback
dispatcher. Applications that need persistent material caching or a different
asset lookup policy can continue supplying their own begin-strip callback.

`pvr_chunk_environment_map_binding_t` composes with that boundary rather than
creating a second renderer. It forwards material setup, derives view-space
normals from a copied inverse-transpose matrix, generates UVs only for marked
environment strips, and then runs an optional application vertex callback.
Per-reference normals override indexed vertex normals so discontinuous hard
edges remain discontinuous. It allocates nothing and retains neither the
source matrix nor render storage.

## Fixed-slot residency integration

`pvr_chunk_residency_binding_t` connects the same material resolver to an
opt-in `pvr_txr_residency_t` without making the model renderer own texture
streaming. The caller provides parallel arrays for sorted texture bindings and
generation-checked residency handles.

Before opening the destination PVR list,
`pvr_chunk_residency_binding_prepare_model()` scans the admitted polygon stream
and pins every distinct texture identifier it references. Several models can
accumulate into one binding for a render. Missing, still-loading, or excess
textures therefore fail before geometry emission rather than from a later
strip callback after part of a list is already visible.

The matching begin-strip adapter resolves only from that pre-acquired set and
submits through the existing current-list or buffered-list material path. It
does not perform cache acquisition, eviction, upload, or waiting. After the PVR
render which can sample those materials is complete,
`pvr_chunk_residency_binding_release()` releases every held pin.

All slots in one residency cache have the same surface layout. An optional
preparation-time callback supplies the global palette-bank selector for each
identifier when that layout is 4-bit or 8-bit paletted, including PAL4 and
PAL8 VQ. VQ codebooks holding 16-bit texels need no global palette. The bridge
allocates no memory and creates no thread, transfer request, model copy, or
scene owner.
