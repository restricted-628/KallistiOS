# libSFD

The opt-in `libSFD.a` provides movie input, native MPEG-1 video decoding and
presentation, and optional synchronized ADX playback. Video-only consumers
do not need libADX. The managed paths have host and SH-4 build coverage;
the combined A/V profiles still need end-to-end runtime qualification.

## Current profile

- Resident MPEG-1 program-stream extraction with the SFD marker, E0 video,
  optional C0 audio packets (counted and skipped), and sector-padded program end.
- MPEG-1 video: 320×240, 30 fps, default quantization matrices, I/P/B pictures,
  at most 4 MiB and 360 pictures. The caller supplies the expected picture count.
  The resident example requires exactly 360 pictures.
- Bounded integer inverse quantization and half-pixel interpolation, with
  float32 coefficients and SH4ZAM IDCT. Reconstruction uses signed 16-bit
  residuals after the same half-biased truncation. RGB565 conversion
  shares one SH4ZAM chroma transform across each 2×2 cell, including when
  applying a display luma curve.
- The resident picture decoder uses synchronous callbacks. The incremental
  decoder keeps separate state and accepts bounded compressed input with
  explicit frame loans. The standalone resident path does not play audio;
  see the managed A/V path below for synchronized audio. Normal KOS FPU
  mode is required. IDCT and color
  conversion preserve caller XMTRX.

The decoder uses the hybrid SH4ZAM IDCT in [idct.c](src/idct.c) for dense
blocks and shortcuts for zero and DC-only blocks. The `idct-compare`
fixture target runs the same decoder with the default and alternate dense
kernels, including the two-matrix variant in [idct_dual.c](src/idct_dual.c).
With the prepared movie fixture, `make idct-visual-example` builds a
Dreamcast test that displays the clip once per kernel and labels each run.

## Build and use

The host tests include all 8,388,608 level/scale/weight/mode combinations,
all 24-bit YCbCr inputs and filtered 640×480 output with padded stride.
No movie is required for these checks.

Initialize this fork's pinned SH4ZAM dependency, then source this isolated
checkout's KOS environment. From this directory:

```sh
make sh4
make test
make sanitize
make install PREFIX=/path/to/isolated/addons
```

For a smaller decoder, use `make sh4 BUILD=.build/o2 SH_CFLAGS=-O2`.
With SH GCC 16.2 this saves about 5 KiB in the decoder object compared to
the default `-O3`. Both builds retain strict floating-point settings.

Installed headers are `<kosdec/sfd.h>` (container extraction and packet input),
`<kosdec/sfd_mpeg.h>` (bounded video decoding), `<kosdec/sfd_player.h>`
(owner-serviced playback), and `<kosdec/sfd_video.h>`
(RGB565 conversion and diagnostic overlay). Link `-lSFD -lsh4zam -lm`.
No ADX archive is required. These APIs are experimental and namespaced
`kosdec_sfd_*`; bundled decoder symbols have a private KOSdec prefix.
The archive does not initialize sound, video, cache modes or the MMU.

Keep input immutable through return. Callbacks borrow a frame only until they
return; copy it to retain it. Input, output, statistics, workspace and callback
storage must obey the disjointness/alignment requirements in the headers.
Serialize all decoder calls across threads: a BUSY return detects reentry but
is not a concurrency lock. Callbacks may not escape with a foreign longjmp.
The normal decode return releases all decoder borrows, including errors.

## Incremental packet input

Initialize a caller-owned `kosdec_sfd_demux` and feed an MPEG-1 program
starting at its first pack. `kosdec_sfd_demux_feed` returns at most one E0
video or C0 audio span per call. It carries the stream ID, payload offset
and length, pack SCR, and any PTS and DTS as raw 33-bit 90 kHz values.
A packet can yield several spans. A header-only packet yields one event.

The event points into the supplied buffer. Process it before reusing that
storage. If the consumer is full, hold the event and input, then resume with
the unconsumed suffix. Follow the result even when zero bytes were consumed.
Reassert `final_input` for each suffix of the final buffer. `DONE` confirms
program end and the exact `0xff` padding through the sector boundary.
Packets can arrive before that final validation.

The parser takes plain program spans, allows private metadata and padding
packets, and forwards C0 payload bytes intact. The caller selects the first
pack when a file has an outer header. The parser handles one program with
E0 and C0, and does not interpret ADX records inside C0. Use caller-selected
input spans to bound work. No allocation or global parser state is required.

The player accepts memory, caller-pushed bytes or a regular file through
`kosdec_sfd_player_start_file`. Named-file playback uses the configured
input queue for synchronous VFS reads of up to 2048 bytes per service
call. The player owns the descriptor through playback and closes it on
completion, successful stop or source replacement. Release any
outstanding frame or packet loan before replacing the source.

Program-backed video frames carry their raw PTS/DTS in display order.
The time belongs to the first picture whose start code begins inside
that packet, even when a later span completes the start code. Presence
flags distinguish a missing timestamp from a timestamp of zero.
The player reports its configured source dimensions with
`kosdec_sfd_player_get_image_size` from initialization onward.

## Incremental picture decode

Use `kosdec_sfd_mpeg_stream_init` with an aligned decoder workspace and
a separate compressed-byte buffer. The size and alignment queries cover
decoder state and its three reference/output pictures. The caller chooses
the compressed buffer size. It must accommodate the initial headers, one
complete picture and the beginning of the next picture.

Write E0 bytes with `kosdec_sfd_mpeg_stream_write`. On `FULL`, retain the
unconsumed suffix and pull frames to free room. The decoder waits for the
next picture boundary or a validated elementary-stream end before
decoding the pending picture. On `FRAME`, the caller borrows separate Y,
Cb and Cr planes and a display-order index. Input writes and other
decoder instances can continue while that frame is held. Release the
borrow before pulling again. Use `finish` once all E0 bytes have arrived,
then pull through the delayed reference frame to `DONE`.

The default streaming profile matches the resident decoder. An explicit
`KOSDEC_SFD_PICTURE_FULL_ALPHA` streaming profile accepts 256×512
MPEG-1 at 29.97 or 30 fps with the default quantization matrices.
It publishes top-half 256×256 YUV420 and a separate 256×256 opacity
plane from the lower luma.

Select the coded picture size for incremental decoding, named-file playback
and managed title presentation. The output window does not change which
sequence headers the decoder admits.

| Profile | Coded and visible picture | Frame rates |
| --- | --- | --- |
| `KOSDEC_SFD_PICTURE_160X128` | 160×128 | 23.976, 29.97, 30 |
| `KOSDEC_SFD_PICTURE_288X160` | 288×160 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_256X256` | 256×256 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_320X224` | 320×224 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_320X240` (default) | 320×240 | 30; 29.97 with the MPV timeline |
| `KOSDEC_SFD_PICTURE_352X240` | 352×240 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_480X336` | 480×336 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_320X448` | 320×448 | 23.976, 24, 29.97, 30 |
| `KOSDEC_SFD_PICTURE_640X448` | 640×448 | 23.976, 24, 29.97, 30 |
| `KOSDEC_SFD_PICTURE_320X480` | 320×480 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_352X480` | 352×480 | 29.97, 30 |
| `KOSDEC_SFD_PICTURE_640X480` | 640×480 | 29.97, 30 |

For example, set `config.profile = KOSDEC_SFD_PICTURE_320X224` before
measuring and allocating a title; no padding to 320×240 is needed.
The resident test API and fixed-size MPV playlist API remain 320×240.
23.976 and 29.97 denote 24000/1001 and 30000/1001 respectively.
Color profiles publish YUV420 without a separate opacity plane.
The streaming decoder accepts the default or explicit MPEG-1 intra
and non-intra quantization matrices in the sequence header.
The buffered renderer derives visible dimensions and texture coordinates
from the profile, including when an ordinary color picture supplies a
luminance-key opacity mask. Use
`kosdec_sfd_mpeg_stream_workspace_size_for_profile` and
`kosdec_sfd_mpeg_stream_init_profile` on a raw stream. The native
title APIs take the same profile in their configuration and size the
presenter and external decoder region accordingly. Reference-domain
Y16 adjustment is unavailable in the full-alpha profile because it
would change stored prediction samples used by the opacity plane.

Program-stream playback accepts uniform zero or `0xff` fill after
the sequence-end marker to the end of that video packet. Mixed or
other byte values and later nonempty video packets fail admission. Raw elementary input
continues to end at the sequence marker. Pause and resume follow the
caller's service cadence. Renderer ownership belongs to the player layer.

The incremental decoder and player expose optional picture controls.
Fast half-pixel mode uses two opposite corner samples for diagonal
prediction in bidirectional B macroblocks. The Y16 option shifts new
intra luma by 16 levels before clipping and reference storage. Use
ordinary luma with the standard limited-range RGB565 converter.
Changes take effect at the next picture decode. Existing loans and
reference pixels keep their original values. Both controls default off.
The player retains settings across stop and source replacement.

## Owner-serviced player

Call `kosdec_sfd_title_measure` to size a 320×240 title and presenter
from their buffer capacities. Allocate the reported bytes and alignment,
then pass the storage to `kosdec_sfd_title_init`. Set `external_decoder`
when the application supplies a separate mapped decoder region. Add
surface points in complete quads and provide a surface backend when
creating that title. For combined audio and video, use
`kosdec_sfd_playback_measure` and `kosdec_sfd_playback_workspace_init`
to include the C0 decoder, PCM FIFO and playback state. The application
supplies texture resources, initializes sound, and keeps any source or
DMA workspace through checked stop.

Use `kosdec_sfd_title_destroy` or `kosdec_sfd_playback_destroy` before
releasing a constructed title. Destroy closes admission and returns the
parts unchanged while retirement is pending. Return borrowed pictures
and input chunks and poll outstanding texture receipts before retrying.
Success clears the parts and closes any player-owned input joint.
Caller-owned textures, sound allocations and backing storage follow
their existing ownership rules.

Use `kosdec_sfd_player_init` with the title workspace and a separate picture
workspace and coded-byte buffer. A push title also needs a caller-backed
input queue. Start from a finite immutable program with
`kosdec_sfd_player_start_memory`, or call `start_stream` and copy input
with `write`. Keep a short write's suffix and retry after service frees
space. Call `finish_input` after the last byte of a push source.

For a caller-owned libADX memory, ring or JOIN/SEPARATE queue joint,
link libSFD with libADX and use `kosdec_sfd_player_start_joint`. This path
processes DATA in windows of up to 2048 bytes without an internal input
queue. A queue lends its entire head descriptor. Serialize producer
and player calls on the same owner. The producer can refill a ring while
the title is paused and must seal the joint explicitly with
`kosdec_adx_joint_finish`. Stop or replacement returns any unread suffix
to the same joint. Keep a spare queue node through retirement if stop or
replacement may split a borrowed head. A full pool can leave the title
STOPPING with its loan intact until the owner frees a node. The owner
may reset or close the joint after retirement. The core player and standalone video example link without libADX.

To let the player own the ring, configure an input queue and call
`kosdec_sfd_player_get_input_joint()`. Pass the returned joint to
`kosdec_sfd_player_start_joint()` and use libADX to publish data from FREE loans.
The getter keeps the same joint address across sessions. Stop, replacement
and completion reset a bound owned ring after all loans settle. Return an
outstanding producer loan before retrying a busy stop. When finished,
call `kosdec_sfd_player_close_input_joint()` to make the queue available
for push input again.

If you acquire the joint before starting a named file, the VFS and direct
ISO adapters publish into that same ring. The file adapter is the only
producer for that binding. Query the ring to observe buffered bytes.
Direct ISO reads stage validated bytes in the ring after the request is
destroyed. Checked stop retires the file binding before resetting the ring.
Use `make file-joint-test AV_FIXTURES=path/to/av-fixtures MPV_FIXTURE=path/to/clip.m1v`
to exercise these paths on the host.

`kosdec_sfd_player_service` reports input waits, progress, video frames,
optional C0 audio spans or terminal status. Release each video or C0 loan
before more service or checked stop. Paused titles leave decode and
display-order position unchanged while the owner can keep filling the
push queue. A natural end follows the last released frame and validated
program EOF. Keep a memory source immutable until successful stop or
replacement. The raw player can replace a memory source after all of its
loans are released. When an A/V playback owner is attached, first check
its stop and retire any renderer receipts, then start the new input
and bind fresh output state.

Use `kosdec_sfd_title_stop` with the matching presenter for video-only
playback. `kosdec_sfd_playback_stop` does the same for the combined
owner and also checks the sound stream. Stop closes picture admission.
Release any held picture and poll render and custom surface receipts
before retrying BUSY or EAGAIN. The title remains STOPPING until checked
stop succeeds. Retained sound allocations stay reserved.

Video frames expose YCbCr planes. Optional C0 loans include the packet's
timing and byte offsets.

### Clocked presentation

For a timed program stream, the title owner can call
`kosdec_sfd_player_set_skip_before_pts` with a 33-bit, 90 kHz cutoff
in the movie's PTS domain. The decoder skips only B pictures strictly
older than the cutoff. Equal, missing and half-cycle-ambiguous
timestamps take the normal path. Existing loans remain usable.
The title owner can also call `kosdec_sfd_player_set_skip_empty_b` to skip
the recognized full-frame, zero-motion B slice without reconstructing it.
This check works independently of timestamps. Both policies take effect on
future pictures and contribute to `kosdec_sfd_player_skipped_pictures` when
a coded picture is consumed. With `kosdec_sfd_player_set_adaptive_skip`
an owner can also supply a qualified 33-bit cutoff and bound consecutive
timed skips. After an I or P discard, the decoder waits for a fresh I and
holds dependent pictures out of reconstruction. A closed recovery group
can resume with that I. An open group needs a second reference before
decoding B again. Recovery continues if the cutoff is suspended.
A fresh start clears the count and the decoder's per-source skip state.

For managed A/V, enable `kosdec_sfd_playback_set_adaptive_sync` with
the display lead in 90 kHz ticks. It uses the selected VSync or audio
clock and limits clock-driven discards to one between decoded pictures
at normal speed. B uses its own timestamp, while I and P use the
predicted next I from the observed I intervals. Immediate mode and an
unqualified clock suspend timed discards. Reference recovery continues
and already queued pictures remain available. For a program-stream picture
with no PES PTS, this mode uses a valid MPEG-1 GOP time code and temporal
reference in the most recently established video PTS epoch. The first usable
time code starts at zero when no PES PTS is available. Checked restart
carries the owner's configuration into the fresh decoder. A low-level owner can
instead call `kosdec_sfd_title_observe_decode_clock` after updating its
presenter and before servicing the decoder.

Use `kosdec_sfd_present` to copy decoded pictures into caller-provided slots.
Release the decoder loan once staging succeeds so the title can keep
servicing C0 while a staged picture waits. Size the queue and PCM buffers
for the supported interleave. A full picture queue applies backpressure
and preserves the incoming picture for retry.

Bind the audio anchor from the first C0 PTS and the nominal audio source
rate. Feed fresh, qualified source-frame observations from the matching
audio session. Decoded or submitted samples and output silence do not
qualify. The queue delivers due pictures in order and reports missing or
ambiguous timestamps explicitly. `get_time` reports the qualified source
count and rate and holds the last known time during a logical pause.
Resume requires a fresh observation. The application owns audio service,
renderer retirement, and policy for untimed or late frames. Release a
staged frame after the renderer has finished reading it.

For caller-presented video on a held VSync clock, use
`kosdec_sfd_present_step` to borrow one staged, timed picture and advance
the held clock by its duration in display fields. For example, 29.97 fps
video at 59.94 Hz uses two fields per picture. Ordinary pull stays paused
between steps. Release each picture after rendering and observe a fresh
VSync baseline on resume. The caller supplies and presents the staged
pictures.

For a renderer-bound video queue, `kosdec_sfd_present_request_step`
reserves one picture while paused. Service it through the usual upload,
draw and retirement passes. The held clock advances after the new
picture's display receipt. An upload or receipt retry keeps the same
step pending. Wait for retirement before resuming an admitted draw.

For a video-only or initially VSync-timed title,
bind the origin PTS and the display's field count and cadence with
`kosdec_sfd_present_bind_vsync`. The owner can poll
`pvr_get_vbl_count` and pass the absolute counter to
`kosdec_sfd_present_observe_vsync`. Pass the actual field cadence, even
when the renderer updates its image only every other field. NTSC uses
60000/1001 field events/s, PAL 50 and VGA 60. Take a final observation
before holding the clock. The first valid reading on resume establishes
a new raw counter baseline and skips fields that elapsed during the hold.
For a collection sharing one display counter, sample it once and call
`kosdec_sfd_present_vsync_pass` on that owner's presenter slots.
The pass advances each eligible field-clocked title, including a video
tail after audio ends. The owner can pass qualified source counts for
audio-led slots or leave them to their audio service. Clock mode,
qualification and holds remain per title.

For a live change, call `kosdec_sfd_present_set_sync_mode` with a
qualified observation from the new clock in the same title epoch.
A mode change updates the deadlines of queued pictures and preserves
outstanding frame and draw receipts. A video-only owner can request
audio sync with zero audio Hz to select qualified VSync instead.
For managed A/V, use `kosdec_sfd_playback_request_sync` or
`kosdec_sfd_playback_set_synchronized`. The owner applies the most
recent request when its clock qualifies. Immediate and VSync
presentation can begin before sound opens. For VSync, the first qualified
field establishes the baseline once a timed picture or prepared C0
provides the presentation timestamp. PCM startup keeps that field origin
intact. PCM decoding and transport continue across live presentation
changes.
For untimed playback, `kosdec_sfd_present_set_immediate` makes queued
pictures available as soon as the owner pulls them.

Use `kosdec_sfd_title_get_time` to read a title's last qualified
count and units per second with its presenter. The combined A/V owner
provides `kosdec_sfd_playback_get_time`. Title queries report `0/1`
before time is available, on checked stop, or in immediate mode. A pending
checked stop holds the last value. When C0 drains, the audio count
stays at the final source frame while field timing can still advance queued
video. The presenter-level getter remains available for code that needs
to know whether the scheduling clock is currently qualified.

Read title status with `kosdec_sfd_title_get_status` for video-only
playback or `kosdec_sfd_playback_get_status` for combined A/V. PLAYEND
requires natural input completion and accounted pictures. Combined
playback also requires qualified audio output end and checked audio
stop. A failed draw that owns a receipt reports FAILED. Cancelling
unpresented pictures or a pending explicit stop reports STOPPING until
the title is stopped. After PLAYEND, end the renderer epoch before
reusing its textures or storage.

### Texture upload and draw

Use `kosdec_sfd_present_service_pass` to run texture service then render
service for a caller-owned collection. Stage decoded pictures before
the pass and open any scene the backend requires. The pass reports
upload, retire and draw results by slot. The split passes are available
when the renderer needs a scene boundary between upload and draw.

Bind a `kosdec_sfd_render_backend` to let the presenter feed caller-owned
texture slots. Stage each decoded picture and release the title's loan.
Call `upload` to copy one staged picture to its texture even while its
presentation deadline is in the future. Call `draw` to submit one due
texture and `retire` to observe its matching completion. Upload completes
synchronously. A submitted texture stays reserved through its receipt, and
a draw with uncertain ownership closes admission until its texture retires.
Keep polling retirement while paused or stopping. End the renderer epoch
with `stop_render` before reusing the storage.

For several titles, call `kosdec_sfd_present_upload_pass` before scene
submission and `kosdec_sfd_present_draw_pass` in the scene's draw phase.
Provide the title array in ascending upload-slot order and a separate
renderer array numbered by draw slot. The draw pass visits the highest slot first.
Both arrays allow empty slots and return a result for each slot. The draw
pass checks one outstanding receipt before attempting one new draw per
renderer. A failed receipt holds that texture and defers that renderer's
draw for the pass. Other slots continue. The application owns scene setup
and submission, and must use callbacks appropriate for that phase.

On Dreamcast, `sfd_pvr_scene.h` supplies a renderer for buffered OP and TR
polygon lists. After initializing PVR with vertex DMA, use
`kosdec_sfd_pvr_set_vertex_buffer` for each list the movie uses. Each
32-byte-aligned allocation is split between two RAM banks. Allow room in
each bank for movie packets, application geometry and the list terminator.
Keep each allocation alive until a checked replacement or PVR shutdown.

The PVR adapter submits reciprocal depth (`1.0f / depth`). Its default
movie depth of `65536` produces `0x1p-16f`, behind KOS's initial PVR
clip plane at `0.0001f`. For a dedicated movie scene, call
`pvr_set_zclip(0x1p-17f)` between scenes to admit the full movie depth
range. In a shared scene, keep the application's clip plane and set the
movie depth with `kosdec_sfd_present_set_display` so its reciprocal
is greater than that plane and places it correctly among the other
geometry. The application owns any clip restoration after playback.

For a managed video title, call
`kosdec_sfd_pvr_movie_measure` before allocating the aligned CPU workspace.
After PVR initialization, call `kosdec_sfd_pvr_movie_create` to allocate one
512×256 linear RGB565 texture per picture slot and bind the renderer. Use
`kosdec_sfd_pvr_movie_parts` for source and draw service. The managed upload
converts the picture with SH4ZAM and uses blocking PVR DMA. Service uploads
before starting the framebuffer scene. `kosdec_sfd_pvr_movie_destroy` frees
the textures after checked title stop and receipt retirement. Keep the
workspace, scene and PVR alive throughout that interval.

For managed A/V, `sfd_pvr_playback.h` provides the corresponding
measure, create, parts and destroy calls. Use the returned playback
parts for combined source and clock service. Sound initialization still
belongs to the application. The destroy call holds the textures until
the audio stop and picture receipts both settle.

Managed PVR titles can place RGB565 and opacity upload staging in a
caller-owned buffer. Set `external_composition` before measuring and
provide `composition_memory` and `composition_bytes` at creation.
Use the reported size and alignment. Keep the DMA-readable backing
disjoint from the other workspaces and live through checked destroy.

For caller-owned textures, use `kosdec_sfd_pvr_title_init` with distinct
texture slots and a synchronous upload. Share one zero-initialized `kosdec_sfd_pvr_scene` across the titles. Begin
a normal PVR framebuffer scene, call `kosdec_sfd_pvr_scene_open`, and use
the draw pass before `kosdec_sfd_pvr_scene_finish`. The scene may also
contain application geometry. Leave room for the PVR list terminators.
Select opaque, translucent or additive blending per title before drawing.
Translucent and additive surfaces use their vertex alpha. Each submitted
slot keeps the exact scene ticket until display, including slots owned by
different titles. An accepted partial draw retains its slot until that
ticket retires and receives no display credit. Keep a failed finish bound
to the same PVR scene and retry only if the scene can still be finished.

For one-picture-per-pair NTSC interlace, read a title's sampled
decoder-starvation count with `kosdec_sfd_present_get_starvation_count`.
For the shared buffered renderer's repeat count, call
`kosdec_sfd_pvr_scene_get_repeat_count`. It increments on consecutive
selections of the same nonzero picture index, including redraw of the
held picture. Picture zero resets it. The count follows the scene
across submissions and covers every title bound to that scene.
Managed playback samples opportunities after its producer turn.
Applications that service the decoder and presenter separately call
`kosdec_sfd_present_note_display_opportunity` when expecting more video.
The count advances on a qualified empty opportunity at most once per
field pair. Queued pictures, pause and unfinished renderer work do not
advance the count.

For luminance-key composition, initialize PVR with a presorted
translucent list, select ARGB8888 palette format, and reserve one
unused PAL8 bank for the scene. Call `kosdec_sfd_pvr_scene_enable_luma`
before creating a managed video or A/V title. Each picture then has a
512×512 twiddled PAL8 mask beside its RGB565 texture. Keep the palette
format and bank stable until the scenes that sample them complete.
Select `KOSDEC_SFD_BLEND_LUMA` to draw the mask and additive color as an
ordered pair. Reserve list space for both quads per surface. Set a
table with `kosdec_sfd_pvr_movie_set_luma_table` or its A/V counterpart.
Custom tables apply to future uploads. An uploaded picture retains
its mask when redrawn.

Select `KOSDEC_SFD_BLEND_ALPHA3` or `KOSDEC_SFD_BLEND_ALPHA5`
for a stream authored with packed alpha. The renderer uses the same
decoded luminance sample to produce both the mask and the remapped
display color. Transitions into or out of these modes take effect on a
new upload. Queued or redrawn pictures keep their original color and
mask pairing. For ALPHA3, `kosdec_sfd_pvr_movie_set_alpha3_table` and its
A/V counterpart set one of three independent opacity banks. Passing
NULL restores the selected bank's default.

For stacked full-alpha movies, set the title profile to
`KOSDEC_SFD_PICTURE_FULL_ALPHA` before measurement. Enable the same
presorted PAL8 scene before creating the managed title. Its initial
blend is `KOSDEC_SFD_BLEND_ALPHA256`, and both textures are 256×256.
The mask uses the decoded opacity bytes directly. The color view
keeps only the top-half video planes.

For an authored matte, set `reserve_matte` in the title configuration
before measuring and creating a managed video or A/V owner. Enable the
same PAL8 scene. Use `kosdec_sfd_pvr_matte_bytes(width, height)` with
the display dimensions to size the already twiddled PAL8 bytes. A
320×240 movie uses a 512×512 matte. A 256×256 display uses a 256×256
matte. The managed workspace includes its own aligned copy.
Call `kosdec_sfd_pvr_movie_set_matte` or
`kosdec_sfd_pvr_playback_set_matte` with the exact bytes, then select
`KOSDEC_SFD_BLEND_MATTE`. The caller can reuse the input immediately.
Replacement and mode changes apply to subsequent uploads. Queued
pictures and pending scene receipts retain their mask.

For a movie that advances behind a fixed mask, set `reserve_held_mask`
before measuring and creating the managed owner. Select
`KOSDEC_SFD_BLEND_HELD_MASK` after a successful masked upload. New color
pictures reuse that mask's opacity. An explicit opaque, translucent or
additive selection clears the held opacity to zero. The held mask is
independent of the authored matte and uses one extra CPU mask allocation
inside the owner's measured workspace.

KOS startup initializes interrupts and the scheduler. A native port
can start from its normal KOS entry point. The optional libSFD field
hook is the first movie-system setup call.

Applications can use `<kosdec/sfd_system.h>` for caller-owned system
service. Zero-initialize the system before the first
`kosdec_sfd_system_init` and pair each successful init with
`kosdec_sfd_system_finish` before KOS VBlank shutdown. The IRQ hook counts
fields. On the owner thread, `kosdec_sfd_system_vsync_pass` feeds that
counter to the title clocks and `kosdec_sfd_system_present_pass` services
the upload and draw arrays. For combined A/V, use
`kosdec_sfd_system_service_playback` to give playback the same field source.
The scene, cadence and title lifetime remain application-owned.

During a long picture, playback checks for audio work every 16 macroblocks.
While waiting for a render ticket, call `kosdec_sfd_system_service_audio`
from the same owner between short waits, as in `examples/video/av.c`.
It services buffered ADX on a new field or after a quarter ring (capped
at 512 source frames), whichever comes first. The timer also covers
playback without a live field hook. No audio work runs in the interrupt.

This is cooperative: a blocked owner cannot refill. Audio-only service
does not read the disc, advance video, or start or stop the stream.
Keep running full playback turns to supply compressed data and drain
the title. Retire submitted tickets and complete checked STOP before
reusing storage. Remeasure opaque workspaces when rebuilding callers.

After setting the display through KOS, pass its properties to
`kosdec_sfd_present_set_display_mode`. This optional profile supplies
the window/auto viewport and paces new pictures from qualified display
fields. An interlaced update count of one spans two fields. The system
VSync pass and combined playback service feed the profile automatically.
When driving the presenter directly, feed the physical display counter
with `kosdec_sfd_present_observe_display_field`.

For a renderer, latency 2 limits texture admission to two reserved slots.
Latencies 1 and 3 admit three. Size the renderer reservation before
binding it. A live change that cannot preserve an upload or draw receipt
can be retried after retirement. If the application switches scanout
cadence, supply a fresh field observation and bind or explicitly re-anchor
any active field-driven media clock. Audio sample time keeps its own units.

Register a diagnostic function and context with
`kosdec_sfd_system_set_error_handler`. The managed calls report decoder,
playback and render failures with the native result and a message. Each
callback runs synchronously on the owner thread. A NULL function removes
the registration. Final finish detaches the hook and clears the callback.

For the cooperative FX lifecycle, use `<kosdec/sfd_fx.h>` on one
thread's main fiber. Provide an aligned worker stack and a qualified
OIX workspace provider. The provider acquires the appropriate decoder
view and keeps it live until all titles and device operations have retired.
The Dreamcast A/V example uses the startup-owned cache mode and selects the
physical or translated A25 workspace from the memory controller.

Select the logical fiber level with `kosdec_sfd_fx_set_fiber_level`. At
that dispatch point, call `kosdec_sfd_fx_dispatch` with a bounded slice of
decode work. If a slice suspends, resume the same callback and context.
`kosdec_sfd_fx_finish` can be retried if the worker, field hook or provider
release is still owned. Keep all live storage until final finish succeeds.
For an application that already owns buffered PVR, use
`<kosdec/sfd_pvr_fx.h>` to acquire FX and bind an application-owned
vertex allocation together. Finish through `kosdec_sfd_pvr_fx_finish`
after submitting the scene and retiring its title draws. Keep the
allocation live through checked replacement or PVR shutdown.

Use `kosdec_sfd_pvr_set_frame_effect` to choose blend and window
brightness for individual pictures. The callback runs on the presenter
owner at the first upload attempt and receives the load ordinal, decoder
index and picture time. Choose blend using the PVR title or managed owner
and brightness using the presenter's display settings. Upload retries and
redraws reuse the picture's initial effect settings. The callback context
belongs to the caller through unregister or destruction. Pass a null
callback to clear it.

Call `kosdec_sfd_pvr_borrow_mask` to use the mask on your own geometry.
It can supply the color view in the same call. Both views expire
together at `kosdec_sfd_pvr_retire_surface`.

Use `kosdec_sfd_pvr_get_renderer` with `KOSDEC_SFD_PVR_IMAGE` or
`KOSDEC_SFD_PVR_MASK` to identify an allocated renderer before any
picture is ready. `kosdec_sfd_pvr_renderer_get_info` gives the slot count,
active image size, backing size and texture format. Render stop and
restart preserve the view while the same title owns the renderer.
`kosdec_sfd_pvr_renderer_borrow` acquires the current surface under
the same checked scene loan used below.

To use a movie as a texture on your own geometry, run the draw pass and
then call `kosdec_sfd_pvr_borrow_surface` within the same open scene. You
can hide the built-in quad and still select the movie texture. Use the
returned active image dimensions and backing size to compute UVs, and
submit any geometry that samples the view before finishing that scene.
Poll `kosdec_sfd_pvr_retire_surface` before borrowing again or freeing
resources. Each presenter admits one such borrow. Keep the same PVR
runtime alive through the pending receipt. Render completion of that
exact scene releases the borrow. A visible built-in quad has its
own display receipt. Enable redraw to keep the last selected texture
available between pictures.

Call `kosdec_sfd_present_enable_redraw` on an empty bound renderer to
reuse the current texture between new pictures. With this option, leave
each uploaded slot's contents resident until a subsequent upload to that
slot or checked stop. A draw receipt allows the slot to be submitted again.
The current texture redraws when the queue is empty, the next picture is
early, or playback waits on pause or clock qualification. Display and
surface settings are sampled on every submission.

After a successful stop, prepare the existing backend's slots for reuse
and call `kosdec_sfd_present_restart_render` to begin a new title in the
same workspace. Restart clears the queue, counts, pause and clock while
preserving the backend and display settings. Bind the new title's clock
and attach surface storage again if needed.

`kosdec_sfd_player_pending_pictures` measures decoded pictures still in the
title. `kosdec_sfd_player_get_decode_pool` also reports natural decoder
drain, so an empty pool during input wait differs from an empty pool at
the end. Pending pictures include an outstanding video loan and any
decoded reference awaiting display order. The drained flag describes
the decoder and can become true while source retirement is pending.

`kosdec_sfd_present_get_render_counts` reports pictures waiting
for upload, textures waiting for draw, and draw decisions awaiting
ordered retirement. The last count includes hidden draws until their
queue entries can retire, plus a retained current picture when enabled.
Upload and display totals count confirmed copies and distinct displayed
pictures. `kosdec_sfd_present_get_load_count` separately counts each
picture at its first upload attempt, including failed transfers and
without double-counting retries. These totals remain readable through
stop and reset on a new epoch. Use `kosdec_sfd_present_drained` for logical completion even when
the final image is still available for redraw. Checked stop also waits
for any outstanding redraw receipt before releasing renderer storage.

For a renderer that draws the movie quad, bind a `submit_picture` callback.
Read the defaults with `kosdec_sfd_present_get_display` and update the
snapshot with `kosdec_sfd_present_set_display`. At each draw the callback
receives pixel position and size, depth, brightness and offset, visibility,
and filtering. A size of -1 delegates that axis to the renderer's default.
An invisible quad still advances through decode, upload and the presentation
clock. If the callback skips device work and reports DROPPED, ordered
retirement releases the queue slot without counting a display.

For custom quadrilaterals, bind `submit_surfaces` instead. Size and attach
caller-owned memory for groups of four points, then set destination
position, source pixel coordinates, depth, modulation and additive
color per point. Use the packed fields for ARGB8 or the surface color
accessors for normalized components. The normalized setters multiply by
255 and truncate. Getters return the stored byte values divided by 255.
The callback receives all quads for one texture slot
and normalizes source coordinates by the backing texture dimensions.
It may use the display snapshot for visibility and filtering. Copy any
point data needed by asynchronous work before the callback returns.
Keep the point buffer alive through successful replacement or checked stop.

The same backend can draw a single quad with
`kosdec_sfd_present_set_draw_mode`. WINDOW uses the requested origin and
size. Each axis set to `-1` uses the corresponding viewport extent. AUTO
centers the 320×240 decoder output with sharp 2× sampling. It derives the
destination size and uses the default placement when the requested origin
is zero. `kosdec_sfd_layout_auto` exposes the same placement and sampling
rules for compositors that already have pictures at other sizes.
Renderers receive point coordinates and colors, along with visibility
and filtering in the display snapshot. Switching back to SURFACES uses
the attached custom points again.

After checked stop, select the mode and viewport for the next title,
then restart the presenter. The existing live selection takes effect
on the next draw and leaves earlier scene receipts valid. Window
position and size can also be configured before renderer binding.

`make present-test` checks deadlines, clock modes, renderer counts and
ownership on the host, including settings changes between upload and
draw, window/automatic/surface selection, and point-storage replacement
with submitted work outstanding.
`tests/av_fixture.py` accepts a synthetic six-picture, 320×240 MPEG-1
elementary stream with I/P/B coding order and 30 fps, and writes
`av.sfd` and the reference `av.adx`. Run `make av-test AV_FIXTURES=path`
to exercise the title, C0 decoder and presentation queue with a controlled
played-source cursor.

## Retained Dreamcast PCM output

Use `<kosdec/sfd_audio_stream.h>` on the experimental fork to feed decoded
C0 to an owned retained PCM lease. Initialize KOS stream output, supply
a PCM FIFO of at least the device ring size, and run one serialized owner
for demux, decode and output. Write C0 packet loans to the audio decoder
and call the stream's decode operation while room and input are available.
Start when one ring is queued, or when the decoder has completed a shorter
record. With a presenter attached, reserve enough video slots to retain
pictures staged before the initial C0 prefill and provide the first C0 PTS.

During playback interleave decoding and polling at sub-ring cadence.
On retained output a cursor check or refill can span several polls.
On `EAGAIN`, keep servicing the same stream promptly. Decode can append
to the FIFO, but a staged half stays queued until the write is confirmed.
The output callback only copies from the FIFO. It tags starvation and
terminal padding separately and excludes both from played-source time.
Release title packet loans after their bytes have been accepted. At
program EOF finish compressed input and continue service until the
decoded source is sealed and the output cursor crosses its end on every
channel. Finish presentation releases and retry a failed sound stop
before freeing the stream context or its buffers. The backend retains a
played device reservation. The stream uses default device volume and pan.

`make audio-stream-test AV_FIXTURES=path` compares the committed PCM to
standalone ADX decode and checks picture deadlines, underrun tagging,
failed start, stale clock identity and checked stop retry on the host.
The same mixed-program test also links against the SH-4 backend.

### Direct ISO9660 movie input

Use `<kosdec/sfd_disc_file.h>` for a contiguous regular file on the
fork's direct `/cd` mount. Initialize the usual player input queue and
a separate 32-byte-aligned DMA staging span of 2 to 32 KiB. File open
and metadata lookup happen at start. Subsequent payload requests are
asynchronous. The owner services a single request and the bounded
demux work. Only exact file bytes enter the input queue after request
retirement, including a short final sector.

A stop or source replacement may return BUSY while cancellation or
request retirement is pending. The player reports STOPPING. Keep the
staging span and file state alive and retry retirement before reuse.
The direct entry rejects a BIOS mount. The existing VFS file entry
remains available to callers choosing synchronous reads.

Use `make disc-file-test AV_FIXTURES=path` to check ordered C0 and E0,
a short physical tail and cancellation during pending request service.

### Vertical display filter

Applications that own PVR rendering can include
`<kosdec/sfd_display_filter.h>` to select OFF, NORMAL or SQUARE_PIXEL.
The mode selector supports native 320×240 progressive, 640×480 VGA or
analog interlace, and 768×576 PAL interlace. NORMAL restores the native
PVR initialization scale. SQUARE_PIXEL changes 640×480 NTSC interlace
and preserves the current scale in the other supported modes. The mode
setter keeps the existing dithering and antialiasing bits.

`kosdec_sfd_display_set_filter_weights()` programs the render-output taps
from brightness and strength. The hardware applies the taps on vertical
reduction as it writes the framebuffer. Use NORMAL on 640×480 NTSC
interlace for the near-unity filtered mode. The application can leave
both controls alone to use its existing KOS video settings.

With full framebuffer emulation enabled, the tested Flycast build
shows the NTSC square-pixel geometry change and renders OFF and NORMAL
identically. The packed tap writes were verified by register readback.
Their effect on physical framebuffer pixels is pending a hardware run.

Set these controls between scenes when the PVR pipeline is idle and no
frame is awaiting display. The application owns the settings and restores
them before switching to content that requires a different display setup.

### MPV playlist and repeat

Use `<kosdec/sfd_mpv_playlist.h>` for ordered video-only files on the
direct ISO9660 mount. Register up to 16 independently decodable 320×240
MPEG-1 files at 29.97 or 30 FPS. A stopped player, its ordinary input
queue, and two disjoint direct-file staging workspaces back the playlist.
New entries can be registered while it plays. Count includes the active
file until its final request is validated and retired. If repeat is then
enabled, the file goes to the back of the queue.

Prefetch of the following file can overlap processing of the current
file's staged tail. Output keeps one monotonically increasing picture
index and a continuous 90 kHz PTS timeline across files, so the
presenter can keep a single anchor and queue. When the linked queue
empties, it waits for another file or a release request. Release
allows natural end after the last admitted file. Turn repeat off
separately to stop requeuing. Entries may still be appended before the
playlist reports DONE. An early checked stop retires any prefetched
request before reclaiming its staging.
The video profile accepts a plain MPEG sequence end and the recognized
duplicated-end MPV metadata trailer. Program-stream and audio linkage
are separate.

Run `make mpv-playlist-test MPV_FIXTURE=path/to/six-picture.m1v` to
exercise late registration, release, looping, frame order, exact PTS and
stop. `kosdec_sfd_mpv_playlist_start_repeat()` replaces the queue with a
single repeating file. Return any picture loan and retry retirement
before the replacement opens. Its frame index and time restart at zero.

For resident AFS partitions, include `<kosdec/sfd_mpv_afs.h>` and link
`-lSFD -lAFS`. Register an ordinal from the partition registry after
its range table loads. Resolve non-default directory tokens with a
caller callback. The playlist owns the selected archive descriptor
after registration, so the registry and resolver state can be released.
The decoder receives only the member's exact bytes. The final partial sector uses
a byte-counted async request. `make mpv-afs-test MPV_FIXTURE=path/to/clip.m1v`
exercises sparse overlay selection, span bounds and checked cancellation.

### Linked MPV from a caller-owned joint

Use `kosdec_sfd_player_start_linked_mpv_joint()` from
`<kosdec/sfd_player.h>` and link `-lSFD -lADX`. The producer can append
complete 320×240 MPEG-1 clips to a ring joint as it plays. The decoder
accepts 30 and 30000/1001 FPS clips, with or without a recognized MPV
footer. Picture indices and 90 kHz PTS continue across the sequence end.
The linked joint and file playlist use a valid MPEG GOP clock before
reconstruction. An adaptive discard can leave a timestamp gap. The
next clip starts at the prior coded end even if pictures were skipped.
To use the active display clock, call
`kosdec_sfd_title_observe_decode_clock()` before servicing the player
or playlist. If no coded clock is available, the picture uses the
nominal display cadence and has no timed decode cutoff.
An empty unsealed joint waits for more data. Seal with
`kosdec_adx_joint_finish()` after publishing the final clip. A checked
stop returns unread DATA to the joint.

Run `make linked-mpv-test MPV_FIXTURE=path/to/six-picture-30fps.m1v`
to exercise that path.

### Visible A/V example

Build libADX for SH-4 first. Run `make av-example ADX_ARCHIVE=path/to/libADX.a`
and put a finite movie at `/movie.sfd` in the disc image. The sample uses
direct asynchronous ISO9660 input, the shared OIX/AMX workspace admission,
and a PVR RGB565 texture. It decodes and converts the next picture while
the previous ticket is outstanding. It waits for that ticket to reach
DISPLAYED before overwriting the single texture or retiring the last frame.
It reports decoded and presented frame rates. Press START to
stop or leave the final displayed image.

The `sfd_playback.h` owner services the title, audio FIFO and presenter.
It retains a short C0 packet or full-queue picture loan until release.
On a qualified all-channel source drain it freezes the audio count,
stops the lease, and paces later pictures from display fields at the
original PTS origin. This behavior is the native combined path's
explicit end-of-audio policy. A failed stop keeps the owner context live.
The combined path requires a bounded pre-audio picture prefix and a C0
PTS. Each playback owner controls one admitted source at a time.

Call `kosdec_sfd_playback_set_audio_enabled` before starting the player
to run a mixed source with video only. The owner consumes C0 packets,
uses qualified fields for nominal audio synchronization, and completes
after the pictures drain. After checked stop the request carries to the
next bind and can be changed before that bind.

For active A/V hold and resume in Flycast, build libSFD with
`SFD_FLYCAST_PAUSE=1` and build Audio with its Flycast pause capability.
Configure a 16384-frame device ring and use
`kosdec_sfd_audio_stream_enable_flycast_pause` with a disjoint scratch
area before starting a 44.1 kHz title. The stream preserves committed
but unread PCM. `kosdec_sfd_playback_set_paused` holds playback at the
checked common source boundary. A selected cut survives timeout. Use the
same hold call to retry. Wait for a qualified cut before requesting
resume. The title stays at the same source time through the hold and
silent restart preroll. At resume, the first real PCM frame is the next
unread source frame. Keep scratch live through checked stop.

To advance one picture while held, call `kosdec_sfd_playback_step`
with its duration in source PCM frames. Retry if the producer needs
another turn. A caller-rendered picture loan commits the advance as it
is granted. Managed rendering commits on successful draw retirement.
Dropped or cancelled draws leave the source position unchanged. A
successful step skips that exact number of real frames on every
channel. Resume begins at the new unread source position.

This profile uses the audio presentation clock and the default device
volume and pan. Video-only frame stepping uses the paused field-clock
presenter interface.

For 44.1 kHz audio, use `kosdec_sfd_audio_stream_enable_gain` before
starting the stream. Use a 20480-frame device ring for stereo or mono.
An 8192-frame ring also supports mono. The
checked Audio backend applies initial and live attenuation. Use
`kosdec_sfd_playback_request_volume` to set the request and
`kosdec_sfd_audio_stream_get_applied_volume` to read the last confirmed
setting. For stereo, both channels must acknowledge before the applied
setting advances. A pending live request may temporarily withhold audio
clock qualification while the device updates its play-position observations.
This profile requires raw total-level support in the sound firmware.

Use `kosdec_sfd_audio_stream_enable_pan` before starting the stream to
apply the per-channel pan requests on the checked backend. The setter
uses signed positions from −15 (left) through 15 (right). Use
`kosdec_sfd_audio_stream_get_applied_pan` to read the last confirmed
setting for an active channel. During a live change this readback
continues to report the preceding setting until both active slots have
acknowledged and the source clock is qualified. Pan and attenuation
share one device-control transaction at a time. A failed or inconsistent
receipt requires checked stop. Stereo pan has captured waveform coverage
on the 20480-frame Flycast profile in both BIOS CPU modes.

Use the six-picture fixture generator with `--audio-frames 5003` to
exercise trailing video. Run `make playback-test AV_FIXTURES=path
AV_TAIL_FIXTURES=path/to/short-audio-fixture` for the combined host checks.

## Optional movie audio decoding

Link `libSFD.a` followed by `libADX.a` when calling the API in
`<kosdec/sfd_audio.h>`. Video-only consumers can link `libSFD.a` alone.

Initialize an adapter for each title with a workspace and compressed ring.
Enable `expose_audio` on the player and write each C0 loan to the adapter
before releasing it. A short write leaves the source suffix with the
caller. When write accepts zero bytes, read PCM to free ring space, then
retry with the remaining packet data, byte count and offset. Read with room
for 32 stereo frames until the header identifies the channel count. Feed
more input on `NEED_INPUT` or `NEED_END`. At program EOF, finish the
adapter and drain it to a terminal result. Close it before reusing either
backing buffer.

The adapter decodes one finite, loop-free ADX record and retains its first
C0 PTS when present. It excludes mux suffix bytes from the validated
record length and distinguishes a missing footer from completion. PCM
delivery and codec completion do not indicate the device has played the
samples. Use `make audio-test` for the synthetic host regression.

Use `kosdec_sfd_player_set_audio_enabled` to switch C0 admission off.
A C0 loan already held by the owner remains valid. Once a payload span
has been skipped, re-enable after stop or source replacement so the next
decoder can begin at a complete record. A video-only title can use a
qualified field clock instead of a played-source clock. The presentation
owner selects the clock and handles any already active sound device.

The audio adapter exposes title volume in tenths of a decibel and signed
pan per active channel. Setters store clamped requested values. Service
the output with one checked sink after the ADX header establishes channel
count. The sink receives the complete volume and pan tuple, so it can
stage the settings before starting the device or apply them during
playback. A no-write retry preserves the previous applied snapshot. An
uncertain or terminal failure invalidates that snapshot and requires
checked sink retirement. The adapter continues to report requested values.

`kosdec_sfd_audio_get_requested_output` reads the full request tuple.
Pass a null adapter for a neutral audio-free title. A newly attached
decoder reports zero channels until ADX format discovery.
`kosdec_sfd_playback_get_requested_output` supplies the title-facing
readback, with stereo pan defaults before the first header and cached
settings after checked stop. The playback request setters also update
the cache while stopped. `kosdec_sfd_playback_restart` binds
caller-prepared resources after that stop and carries the last volume
request. The new header sets the pan defaults for the admitted channel
count. The owner still supplies a fresh stream and presenter.
Output controls leave PCM and clock observations independent.

## Standalone video player

Supply your own permitted test movie; no media is downloaded or bundled:

```sh
python3 ../tools/prepare-sfd-test.py /path/to/test.sfd /path/to/fixtures
make fixture-test FIXTURES=/path/to/fixtures
make fixture-sanitize FIXTURES=/path/to/fixtures
make video-example FIXTURES=/path/to/fixtures
```

The preparation tool requires FFmpeg for independent reference decoding. It
expects exactly 360 frames and produces private fixtures plus `movie_data.h`.
The ELF and map appear under `.build/sh4/`. To make a bootable test disc with
an already installed mkdcdisc:

```sh
mkdcdisc -e .build/sh4/sfd-video.elf -o /path/to/sfd-video.cdi -n 'SFD Video Test' -N -m
```

The example owns startup/shutdown, video mode and workspace mapping. It enables
OIX before devices/threads start and retains it until late shutdown. MCR.AMX
selects untranslated A25 on AMX2/4 and translated virtual A25 with canonical
physical backing on AMX3. It validates 64-bit SDRAM, BCR1.DRAMTP and RAM profile;
AMX4 requires 16 MiB, AMX2/3 accept 16/32 MiB. Unsupported profiles or inherited
MMU/cache ownership refuse playback; there is no OIX-off fallback. No memory
controller registers are changed. These are implementation constraints, not an
SFD file-format requirement. Do not transplant the standalone startup hooks into
an application with existing cache/MMU ownership.

Only the selected CPU workspace view is used until retirement. The direct alias
is purged before freeing canonical backing; translated mappings/context are
retired before freeing backing. Never give either CPU alias to DMA/SQ/device
APIs as a physical address. Physical cache correctness on modified boards, upper
RAM backing and late shutdown remain hardware validation gates.

The HUD reports decoded frames, measured presentation FPS and measured
decode-only FPS. The 30 fps target is a separate label, not a measured result.
It retains the last image; START exits. Optional `CAPTURE_HOLD_MS` pauses selected
frames for diagnostics and invalidates normal timing measurements.

## Validation boundaries and next work

Host tests cover all 16,777,216 color inputs, XMTRX restoration and extracted AMX
selectors. Optional movie tests cover float helper arithmetic, packet boundaries,
full-frame reference comparison and workspace reuse/canaries. Host SH4ZAM is a
software model; a target link is not native numerical or playback validation.
The original checkpoint displayed 360 frames in BIOS Flycast; that historical
result does not qualify this migrated build, real hardware or phone performance.

Remaining work includes general format admission, bounded player scheduling,
audio/clock integration, malformed-stream hardening, application-safe
OIX/MMU integration, native performance and physical hardware qualification.
Stock KOS support is later work. No real-time throughput guarantee is made.

### Wide movies and audio tracks

The streaming player accepts the 480×336 and 640×480 picture profiles.
Pass the matching profile to the decoder and presenter workspace queries.
The managed PVR path uses 512×512 and 1024×512 color textures respectively.
Allow each title's measured decoder, composition, and render-slot memory
before opening the source. The resident 320×240 test API keeps its fixed
profile.

The presenter takes its own copy of the picture planes before releasing
decoder storage. On SH-4, aligned main-RAM planes use SH4ZAM; byte-aligned
inputs remain valid. This does not change texture uploads or their lifetime.
`make plane-copy-test-elf` builds the standalone alignment and guard check.

Set `audio_stream_id` in the player or title configuration before
initialization. A zero-initialized configuration selects C0. C1 through
DF are available for files that carry those audio streams. The player
exposes only the selected stream to the existing SFA decoder and retains
that selection across linked segments. A low-level demux caller sees
each audio stream ID and owns its own routing. Rebuild consumers against
the current headers when updating the library.
