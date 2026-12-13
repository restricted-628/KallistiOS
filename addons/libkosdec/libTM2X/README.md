# libTM2X — Duck TrueMotion 2X

Decode classic TM2X AVI to UYVY and DK3 stereo, DK4 mono/stereo or PCM16
mono/stereo to native PCM16. The optional Dreamcast player uses the fork's
checked stream, texture and render APIs. The decoder, AVI reader and audio
decoder are independently linkable without the player.

For offline movie creation, see [TM2X and DK4 host tools](../tools/README.md).

## Build and try

From this directory with the KOS environment loaded:

```sh
make -C .. tm2x-install PREFIX=/path/to/addons
make test sanitize example-sh4
.build/host/decode movie.avi
.build/host/decode movie.avi uyvy > frames.uyvy
.build/host/decode movie.avi pcm > sound.pcm
```

Link with `-lTM2X` for video and AVI reading. Add `-lDuck` after it for
the player or audio example. [decode.c](examples/decode.c) is an offline example
with a 4 MiB compressed packet limit. [play.c](examples/play.c) plays
`/cd/MOVIE.AVI` or a path argument and accepts Start to skip. It uses a
1 MiB video packet limit, 640×480 output and the application's PVR scene.

For archive playback, link `-lTM2X -lDuck -lAFS`. The `play-afs.elf` example
opens member 0 of `/cd/MOVIES.AFS` without extracting it. Pass any resolved
libAFS member (including a resident partition result) to
`kosdec_tm2x_open_afs` from `<kosdec/tm2x_afs.h>`. Retain its descriptor,
archive and reader through close. A short member is not extended into padding.

Both playback examples use asynchronous direct ISO9660 DMA for `/cd/` playback. Other paths
use stdio; pass `--vfs` before a path to explicitly use stdio even on disc.
There is no fallback after a direct error. For your own open file:

```c
#include <kosdec/tm2x_disc.h>
static _Alignas(32) uint8_t cache[384 * 1024];
static kosdec_tm2x_disc_t disc;
kosdec_tm2x_avi_t movie;
if(kosdec_tm2x_disc_init(&disc, fd, cache, sizeof(cache)) ||
   kosdec_tm2x_open_disc_async(&movie, &disc, 0, disc.bytes, 4000))
    return -1;
```

The rolling cache keeps the span between the audio and video cursors.
Size it for the file's interleave and prefill distance. Smaller caches
(down to 2 KiB) still work but may cause repeated seeks. The open call
reads metadata synchronously. Playback issues one direct request at a time,
up to 32 KiB, with sequential read-ahead when a free batch fits behind
both cursors. Caches of 32 KiB or less read on demand.
During reconstruction the player also services the outstanding request
and can queue the next read at decoder checkpoints. This uses the same
cache and descriptor; it does not require a second reader thread.
A miss suspends packet assembly, not sound output. Continue polling.
The example uses a 4000 ms command timeout; playback can underrun well
before a timeout. For a blocking reader use `kosdec_tm2x_open_disc` instead.

For AFS, open the archive with `kosdec_tm2x_disc_read_at, &disc, disc.bytes`
and retrieve the member before starting playback. Replace `0, disc.bytes`
above with `member.offset, member.bytes`. No sector padding enters the AVI.
Do not read another member through that descriptor while the loan is live.
After player close, including on skip or failure, poll
`kosdec_tm2x_disc_close(&disc)` until zero **before** closing the descriptor
or recycling the cache. The core decoder and libDuck do not link the disc driver.

The decoder groups previous-picture copies within each tile row. It also
groups plain subsampled blocks on repeated rows when they share the same
reference surface, displacement and vertical period. Contoured blocks stay
separate. On SH-4, single blocks use a fixed 16-byte copy and longer aligned
runs use the pinned SH4ZAM copy API. Unaligned pictures and odd pitches
remain supported. The decoder does not borrow XMTRX. The SH-4 build uses
`-O3` for `tm2x.o` and `-O2` for the remaining units unless you set `SH_CFLAGS`.

## Picture size is not screen size

Both coded axes must be multiples of eight. The decoder accepts up to
2048×2048 given enough caller memory. The player uses one linear YUV422
texture, so its limit is 1024 per axis. Set the output rectangle separately:
`kosdec_tm2x_view_t view = {0, 0, 640, 480, 1024*1024};` stretches a
320×480 source across a 640×480 display. Supply a smaller centered rectangle
for letterboxing. The library does not change display modes.

| Coded picture | Two pitched CPU pictures | VRAM texture |
| --- | ---: | ---: |
| 320×240 | 480 KiB | 256 KiB |
| 384×224 | 448 KiB | 256 KiB |
| 320×480 | 960 KiB | 512 KiB |
| 640×480 or 720×480 | 1,920 KiB | 1,024 KiB |
| 720×576 | 2,304 KiB | 2,048 KiB |

The player rounds texture width and height up to powers of two, but only
decodes and transfers the coded rows. Add packet storage, decoder/player
state, sound buffers (a 128 KiB queue, one decoded batch and a separate
input block or 4 KiB for PCM),
stack and the application's driver and display allocations. These sizes
describe storage, **not** guaranteed real-time rates.

## Playback

1. Initialize PVR and, for sound, `snd_stream_init_ex(2, 32768)`. Call
   `kosdec_tm2x_open` with a seekable, bounded read-at callback. The player
   uses two cursors; cache small reads on slow storage. It does not own the
   file. No file access occurs inside the sound callback.
2. Pass the fresh AVI and view to `kosdec_tm2x_create`. From one thread call
   `kosdec_tm2x_poll` frequently until it returns 1 (done) or -1 (error).
   Service it even while waiting for DMA or display. Audio consumption clocks
   video; silent movies use a timer. Timing uses AVI scale/rate, including
   repeat chunks. The next texture can upload after the prior display
   retires, but submission waits for its timestamp. There is no frame
   dropping or audio resampling. The standalone example yields between
   polls instead of sleeping for a timer tick per transfer. This favors
   latency over idle time. In a game, do other bounded work between polls
   and budget for the busiest frames, not just the average decode time.
3. Call `kosdec_tm2x_close(&player)` on completion, error or skip. On
   failure retain the owner and retry close. Never free an in-flight DMA
   source or recycle a sampled texture. A failed submission with no known
   ticket requires device recovery; do not continue rendering.

The player checks for sound work between tile rows during long decodes.
During other waits the same owner can call `kosdec_tm2x_service_audio`
without advancing video. Neither call belongs in an interrupt or reader
callback. A blocking read can still delay sound; buffer slow inputs.
No particular thread or fiber layout is required.

## Decoder only

- Iterate payload ranges with `kosdec_tm2x_next`. Supply two disjoint
  surfaces of `kosdec_tm2x_bytes(width, height)` bytes each to
  `kosdec_tm2x_init`, or specify a byte pitch with `kosdec_tm2x_init_pitched`.
  Rows hold U, Y0, V, Y1 per pixel pair; padding is untouched.
- Pass complete unpadded video chunks to `kosdec_tm2x_decode` in order.
  A repeat holds the last picture. Finish reading the borrowed result before
  decoding again. A failed packet preserves the last good reference; retry or
  reinitialize at a key frame. Never skip prediction dependencies.
- For [libDuck](../libDuck/README.md), include `<kosdec/duck.h>`.
  Split audio at the AVI block alignment, carrying incomplete blocks across
  chunks. Decode tags 0x62 and 0x61 with `kosdec_dk3_decode` and
  `kosdec_dk4_decode` respectively. Capacity and output counts are sample
  frames. The player and example also accept signed little-endian PCM16.

Scope: first TM2X and first audio stream in single-RIFF AVI with flat or
`rec `-grouped chunks. Picture header 0x15, 8×8 blocks, multi-row tiles,
intra and prior-frame prediction with pair-aligned horizontal displacement.
No OpenDML continuation, indexed seeking, TM20, TM2A, TrueMotion 1 or encoder.
