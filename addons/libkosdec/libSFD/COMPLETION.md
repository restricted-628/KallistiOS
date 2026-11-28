# libSFD function coverage

[BASELINE_API.csv](BASELINE_API.csv) tracks 88 native playback,
rendering and lifecycle capabilities. Where several capabilities share
one native entry point, the ID names the relevant setting or result.
Rows without a public entry use capability names. Count each implemented
capability by its documented behavior and acceptance coverage.

| Status | Rows | Meaning |
| --- | ---: | --- |
| Implemented | 72 | Full in-scope behavior with a named acceptance test. |
| Partial | 11 | A reusable native path covers part of the operation. |
| Example only | 0 | The standalone example or fixed profile demonstrates part of the behavior. |
| Open | 0 | A matching native player operation is absent. |
| Verified no-op | 1 | Native playback requires no separate operation. |
| Applicability open | 4 | The remaining native requirement needs a scope decision. |

## Reuse and restructuring

| Layer | Current evidence | Work to qualify |
| --- | --- | --- |
| Program stream | Owner-serviced title accepts finite memory, a bounded push queue, a regular file through synchronous VFS, a contiguous ISO9660 file through direct async requests, or caller-owned memory, ring and queue joints, or a player-owned ring. E0 and C0 survive fragmentation and queue wrap. Direct-file stop retains state until request destruction. The demux retains raw SCR/PTS/DTS. | Qualify direct async disc operation on the target. Handle outer legacy headers separately. |
| Linked video files | The 16-file MPV FIFO accepts ordinary files and archive members through VFS or direct ISO9660. Both providers share an ordered timeline with independent repeat and release and checked single-file replacement. | Qualify mounted on-screen continuity. |
| Linked joint input | The MPV joint drains complete clips across sequence ends and optional metadata on one 90 kHz timeline. It can end on producer seal or on requested release at an empty, complete clip boundary; an incomplete sequence or footer still waits for data. | Qualify linked program streams with audio. |
| Linked archive members | Optional libAFS registration attaches exact MPV ranges from resident sparse partitions. The playlist owns the resolved descriptor through retirement. Host tests cover archive fences and a canceled partial-tail request. | Observe mounted member transitions on target. |
| MPEG picture decoder | Caller-owned instances decode fragmented E0 in either the ordinary 320×240 profile or the 256×512 coded full-alpha profile and preserve display order through waits and EOF. Both ordinary interleaved streams match the resident 360-frame hash on the host. Picture PTS/DTS follows the first picture start in a packet through fragmentation and reordering. Native picture controls select diagonal B prediction and pre-clipping intra luma adjustment. | Qualify more geometries, format profiles and visual output paths. |
| Workspace and frame lifetime | Caller-backed workspaces and explicit video and C0 loans. The title freezes service on pause, distinguishes logical end from stop, and permits restart after checked stop. The separate example selects OIX and an AMX-appropriate CPU workspace view. | Size workspace from admitted geometry and integrate with the application's MMU, cache and renderer owners. Keep AMX2/4 untranslated A25 and AMX3 translated virtual A25 within the supported board profiles. |
| Movie audio and timing | Optional C0 adapter feeds finite ADX through the existing joint reader, preserving ordered interleaved PCM, first C0 PTS and the exact record boundary. The C0 switch supports field-clocked video-only playback. Volume and pan expose requested values and a distinct sink-confirmed tuple. Video-only consumers link without libADX. The retained PCM path uses a bounded C0 decode FIFO and observes a lease-qualified source clock. Tested with controlled transport and linked on SH-4. The combined owner switches picture deadlines to display fields after qualified audio drain and completes with checked audio stop and released pictures. | Verify the visible A/V build on the target, qualify device volume/pan and general clock transitions. Handle late-length SFA separately if an applicable stream requires it. |
| Presentation and controls | A synchronous SH4ZAM RGB565 converter and a separate texture upload/draw/retire queue exist. The title reports configured image dimensions. The renderer supports simple quads and caller-owned per-point geometry and color for multiple quads over a single movie texture. | Qualify visual output, viewport defaults, effect composition and texture movie ownership. Complete global service routing and renderer/drop semantics. |

System initialization, finalization and error registration are implemented
for owner-managed service. First init attaches one KOS field hook per
owner. The owner samples that counter outside IRQ context through the
native field pass. Final finish checks removal before clearing the owner.
Managed presentation reports errors by phase and slot in service order.
Video and combined A/V service report their native errors with a diagnostic.
Host controls cover failed admission, nested init/finish, independent owners,
registration replacement and callback reentry.

SfdFx initialization, finalization and fiber-level configuration are
implemented for the qualified application-owned OIX profile.
`kosdec_sfd_fx_init` acquires the decoder workspace scope, installs the
field hook and creates one cooperative worker on the application's KOS
thread. The configured level selects the permitted dispatch point. A
suspended invocation retains its callback and context until a matching
resume. Checked finish keeps ownership across worker, VBlank and scope
failures and only returns the scope after those first two retire.
The mixed A/V example supplies its startup-established AMX-aware OIX
workspace and retires the title and mappings before late KOS cache restore.
Host tests exercise the cooperative continuation and failure retry.
The example links on SH-4. Console startup, video and sound remain to
be qualified for this path.

KOS owns interrupt initialization. The application supplies any early
OIX workspace setup required by its machine and cache policy.

The ten surface-control rows are implemented for the explicit single-texture
surface backend. `tests/render.c` checks workspace sizing and replacement,
screen and source coordinates, both quantized per-point colors, and the
geometry and colors received by the draw callback. Point storage remains
owned through replacement or checked stop.

Eleven window controls are implemented for the single-texture window
and automatic draw paths. `tests/render.c` covers pre-bind settings,
draw-time position, size, depth and packed colors, point/bilinear filter
selection, and checked retirement for a hidden frame. Draw-mode selection
is implemented. The same window path covers both historical window modes;
AUTO exposes the geometry table and SURFACES preserves the attached
points. The scene test selects a new mode after checked stop and verifies
the restarted title's quad and sampling at a different viewport height.
The ordinary title continues to admit 320×240. The stacked-alpha title
uses a separate coded geometry and display shape. Visible device output
and other composition sources have separate qualification.

The display-wait and renderer-held queries are implemented for the
checked native renderer queue. `tests/render.c` covers retries, drops,
ordered retention, pause, checked stop and a fresh title in the same
workspace. The load getter counts each distinct picture at acquisition,
before attempting the transfer. It holds through STOP and resets on
restart. The successful-upload counter still measures confirmed copies.

The borrowed decoder lookup exposes the native picture decoder to
read-only codec queries. It identifies the same workspace before start,
during a picture loan and after checked stop. New starts reset the
decoder in that workspace. Player destruction revokes access.

The decoder-pool query reports pending pictures and natural drain for
the native decoder. The fixture tests cover a held reference and video
loan, paused readback, a temporarily empty linked clip, and drain with
source retirement still pending.

The texture service now walks an owner-supplied title collection.
The draw pass visits a separate renderer collection and handles ordered
receipts and ready draws. An opt-in renderer retains the current
texture for redraw between pictures. `tests/render.c` checks slot
ordering, failure isolation and redraw ownership. The combined playback
test checks logical completion with the final image still held.
The buffered PVR adapter submits opaque, translucent, additive and luma
titles in one framebuffer scene and gives each texture slot a copy of
that scene's receipt. `tests/pvr_scene.c` verifies order, blend state,
independent texture leases, incomplete geometry and finish retry under
host controls. The adapter links against KOS on SH-4. Draw service remains partial pending visible target confirmation.

The checked vertex-buffer setter binds caller-owned opaque and translucent
RAM staging. The PVR kernel selects the bank for each scene. The host
renderer test checks packet writes for opaque and masked draws in both
banks, rejects replacement while a scene or vertex transfer is pending,
and uses a replacement buffer while the old texture receipt still awaits
display. The target link uses the fork's checked setter.

The image and mask renderer queries expose typed views of the bound
native PVR planes. Both identify their renderer before first output and
through a checked render stop/restart. The optional mask renderer
exists only when the title reserved mask storage. A layout query
gives the active dimensions, backing extent, texture format and slot
count. Sampling either view uses the same scene loan and checked
retirement as a direct surface borrow. Managed destruction closes
view access while existing scene loans continue to retire normally.

Per-frame effect registration invokes the callback on the owner at
the first upload acquisition, using a zero-based load ordinal and the
staged picture time. PVR keeps the chosen blend, window brightness and
offset on that picture through retries, queued draws and redraws.
Host controls qualify a packed-alpha upload retry, an additive next
picture with different brightness, wrapped time, reentry and
checked restart. Managed A/V tests exercise the same hook with
decoded pictures and verify that service and destruction reject reentry.

The managed video constructor adds aligned conversion storage and one
linear RGB565 allocation per picture slot. It shares the title workspace
and optional external decoder region with the caller-owned path. The
PVR host test checks partial allocation rollback, row stride, transfer
retry and independent draw and custom-reader retirement before release.
Combined A/V creates the same managed texture set alongside the C0
playback owner. The host A/V test holds those textures through an audio
stop timeout, then through a still-pending picture receipt. Masked
titles allocate and retire their own square PAL8 surfaces. Full-alpha
measures double-height decoder reference pictures and compact
display-size color and opacity slots. An opt-in matte reserves a separate
32-byte-aligned authored mask in the measured title workspace.

The current movie surface getter is implemented in the PVR adapter.
It exposes the selected picture's RGB565 texture and image dimensions
even when the built-in quad is hidden. A custom scene holds the texture
until that scene completes, independently of the built-in draw's
display receipt. The regression submits custom geometry and checks
stop, replacement and restart. The native mask getter borrows the
matching PAL8 surface and optionally its color companion. One receipt
covers both views. The luma producer applies its title's alpha table at
upload, preserving previously uploaded masks through redraw. The
tests cover missing masks, all default luma alpha values, custom
conversion, atomic mask/color submission and checked mask borrowing.
Packed three- and five-level video remap display luminance and mask from
the original decoded samples. The three-level controls convert each of
the three authored opacity banks independently. Tests exercise bank
boundaries and reset, the two packed curves, mode changes with queued
textures, and redraw after a mode change. Stacked full-alpha uses
the lower luma as unchanged PAL8 mask samples and displays the upper
color region. One render receipt holds both square textures.

The authored matte size and copy controls are implemented. The managed
workspace includes the aligned PAL8 staging image when requested. Both the
ordinary and full-alpha display geometries accept matching authored masks.
Input memory can be reused after the copy. Uploaded pictures keep their
mask and color together through mode changes and retirement. The host
tests check exact texture bytes, mask upload retry, and checked audio
and draw teardown. The managed composition setter also selects held-mask
blending. It uses the last successfully uploaded opacity or a transparent
mask after an explicit switch to an unmasked mode. This path needs an
opt-in workspace reservation and an initialized mask. Tests check that
color advances while opacity holds, clearing applies to future uploads,
and already queued pairs keep their own masks. Cold constructor geometry
and visible target confirmation remain separate.

The decoder skip total is implemented. A native player can advance over
late, timestamped B pictures without reconstructing them. The caller supplies
a cutoff in the program stream's 90 kHz PTS domain. The decoder records the
skip when it consumes that coded picture. Reference rotation, timestamps and
render delivery counts remain distinct. Host regressions compare surviving
pictures byte for byte with normal decoding and check fragmented PES, wrapped
deadlines, pause, malformed motion headers and restart. The title owner can
also opt into skipping a recognized full-frame zero-motion B slice. A host
regression uses both prediction directions and retains an ordinary B at the
same timestamp. A separate adaptive cutoff accepts a qualified PTS from
the owner and bounds consecutive timed skips. A skipped I or P invalidates
the predictive chain until an independent reference is reconstructed.
An open recovery group suppresses B until the next good reference. A
closed group may resume with its new I. Host tests verify both groups,
the skip limit and reference recovery while the clock is suspended.

The requested volume and pan getters are implemented. The decoder can
report an audio-free title as neutral. An attached playback owner reads the
requested settings during prepare and play and preserves the last values
through checked stop. The stopped owner accepts changes to the cache.
A subsequent binding carries volume and loads pan defaults when the
replacement's channels are known. Tests exercise
readback across sink retry and failure, checked stop and decoder reuse.
Device application of volume and pan remains a separate gate.

Title time readback is implemented for immediate, VSync and audio clocks.
It reports a count and units per second from the last qualified
observation and returns `0/1` when inactive or awaiting a clock.
The combined owner holds the last count during a checked stop retry.
Audio time ends with real source playback even when fields are still
pacing video. This coverage includes the clock's software hold state.
Active device pause is a separate operation.

Native synchronization can switch between immediate, a qualified field
clock and a qualified audio clock. A pending request keeps the previous
clock until a destination can be qualified. The next draw decision uses
the new source and its independent position. Prepared and queued pictures
retain their order and already admitted draws retain their receipts.
The combined owner can schedule pictures immediately or by VSync while
the audio lease is still preparing. Field timing starts at the first
qualified field after a timed picture or prepared C0 provides an origin.
That origin stays fixed when PCM starts. Normal synchronization can use
fields after the audio source drains. With adaptive scheduling enabled,
the selected clock automatically supplies the timed program-stream
decoder. B uses current PTS and I/P uses the next I estimate, with a
strict deadline and one timed skip between decoded pictures at normal
speed. A live A/V regression checks both clocks and open-GOP recovery
through an immediate-mode switch. The adaptive program-stream decoder
uses GOP time codes before reconstruction when PES timestamps are absent.
The managed case retains the same pictures and timestamps with sparse
PES timing. The raw MPV playlist and linked joint use valid GOP time
codes and temporal references before reconstruction on the same 90 kHz
timeline. The next clip starts at the prior coded end even if a picture
was discarded. The linked test checks a VGA field cutoff at equality
and one tick beyond it. The file playlist checks discards and coded
continuation across mixed rates. Raw clips without a usable initial GOP
time code present on nominal cadence. Midnight rollover is unqualified.

The linked file playlist stays open when the current queue empties.
Release allows natural end after the last picture and input retire.
Repeat remains adjustable through release. An entry received before
DONE is still eligible. The single-file repeat start replaces a
previous queue only after checked ownership retirement and begins a
fresh timeline. Host playlist tests cover these operations and the
linked archive regression checks exact member transfer boundaries.

Title status readback is implemented for the native video-only and
combined A/V paths. Preparation, playing, logical end and failures remain
observable while the corresponding owners service input and output. The
A/V path waits for checked audio stop after qualified source output end.
Both paths wait for the last picture's first presentation decision.
A retained redraw can outlive PLAYEND. An interrupted stop keeps the title
in STOPPING until checked stop succeeds. The host regressions exercise
faults and pending picture and audio work. Device retirement remains a
separate operation.

The per-field service pass is implemented for a caller-owned collection.
A single display-counter sample reaches each eligible presenter in slot
order. Source-clock observations are optional and separately qualified per
title. Immediate mode stays neutral and held and stopped slots skip
observations. Host tests cover sparse collections, independent display
domains, wrapped counters, pause/reanchor, invalid observations and
decoded picture deadlines.

The ordered main presentation pass is implemented. It preflights both
slot collections, services texture uploads in ascending title order,
then checks and submits draws in descending renderer order. Its test
covers independent faults and retries. The same entry drives a shared
PVR scene under host controls and a mixed title with decoded video
and an audio-paced tail. Input service and scene finish remain with
their existing owners.

Both work-size entries have native equivalents for the supported
320×240 profile. Measurement and creation use the same aligned layout.
The owner specifies coded input and queued pictures, optional surface
points, and, for A/V, C0 and PCM capacities. Supply a separate decoder
region when the application owns its OIX mapping. The host fixtures
consume exact packed and split workspaces, reject malformed requests,
and decode through the resulting titles. The wider decode formats and
remaining renderer resource creation are tracked separately.

The separate display filter API sets PVR render-output scale and weights.
The mode path covers standard analog 640×480 interlace. The two filter rows
have host arithmetic and ownership coverage and SH-4 link evidence. Actual
display timing and the wider mode table need verification.

Resident-memory start is implemented for a finite program span. The
player test replaces an active paused memory source after releasing its
held picture, frees the old input, and checks a fresh first picture.
Encoded audio and decoded picture output, EOF and checked mixed playback
restart also have host coverage.

The player provides native software lifecycle behavior for memory and
push input. The caller-owned `kosdec_sfd_player_start_joint` path covers memory, ring and both
queue modes. It settles DATA loans and returns unread suffixes. The opt-in player-owned ring preserves its identity through
source changes and resets after checked retirement. Both named-file
providers feed the acquired ring, including the direct ISO path that keeps
its DMA staging separate. Acquire the joint before playback selects a
queue. The checked title stop closes picture admission and holds
STOPPING through an outstanding CPU picture, draw or custom texture
reader. Combined playback also joins source and sound owners before
reporting STOPPED. A caller can retry after retirement and bind the next
title. The retained sound allocation stays reserved by the backend.
Checked title destruction fences new source and restart admission,
waits for the remaining owner receipts, and closes the player-owned
input joint before clearing the published parts. The host fixtures
keep pictures, render receipts or a producer loan across failed
attempts. A fresh title can then use the same backing storage.
Active device pause remains partial. The native push input-room query is qualified.
The decoded-picture query counts completed decodes before display delivery.
It holds through stop and resets on successful replacement on the ordinary
memory and push profiles. Complete the remaining renderer and Audio
interactions. The presentation queue supports immediate, VSync and audio
scheduling. The clock getter measures the selected timebase. Complete
device qualification, general VSync title service, live mode transitions,
and the remaining missing-PTS and terminal output policies.

For the application-owned scanout profile, the presenter accepts the
selected cadence, framebuffer format, viewport, update count and texture
latency. Host tests cover interlaced field doubling across wrap, stale
field refusal, viewport changes on managed color and mask draws, and
latency changes that preserve outstanding uploads and render receipts.
The A/V example reads the existing KOS mode and uses its field cadence
for setup. In-place cross-standard A/V media-clock changes remain outside
that example; the lower-level presenter can accept a new owner-supplied
clock observation when the application changes its mode.

Combined playback selects audio before source admission. With output
disabled, the same owner drains a mixed stream and schedules pictures
from qualified display fields without opening an Audio lease. The
selection persists across checked stop and a fresh bind. The host test
exercises two silent epochs and then verifies PCM after re-enabling.
The opt-in mono retained PCM profile applies initial and live
attenuation through checked device receipts. The latest requested value
and the last qualified setting have separate queries. Stereo gain,
live device pan and active device pause remain open.

## SH4ZAM

The MPEG caller selects zero and DC shortcuts or the dense SH4ZAM FTRV path.
The fixture targets exercise alternate dense kernels through the decoder.
Both dense implementations restore XMTRX. Keep signed rounding, normalized
float coefficients and caller FPU state. MPEG syntax and final pixel
storage retain their integer representations.

A future 8×8 IDCT request should specify natural-order float input,
normalization, signed rounding, zero/DC handling, and a batch that amortizes
XMTRX loads over an MPEG 4:2:0 macroblock. Require unchanged coefficient and
frame-oracle results plus measured complete-caller SH-4 benefit. The old
approximately 17-fps Flycast checkpoint spent comparable time in decode and
combined conversion/VRAM stores. It supplies no evidence that a faster IDCT
alone will reach 30 fps.
