# Direct GD-ROM to AICA wave RAM

This retail Dreamcast probe uses the public `gdrom_direct_load_aica` constructor with
seventeen sectors from a low-density data track, verifies its allocated offset,
adjacent guards and bytes, then frees the unplayed allocation. It repeats
the check with `gdrom_direct_load_aica_async` and a direct READ2 session.
The session fills one reservation in three requests of 8, 8 and 1 sectors.
Each waits for callback retirement before reusing the request context. Only
a complete reservation is adopted. The probe also tests the private transport's
sound offset and uncached wave RAM image address in separate reads. It
compares the readback
with the same sector in main RAM and checks both adjacent guards. It also
checks ordinary API rejection, an out-of-bounds AICA span and a firmware
offset. Use a test disc and keep the allocation unplayed throughout.

Build in the configured KOS environment with `make`. The program prints
`GD-AICA PASS` only after matching the transport byte count, payload and guards.
An `EBUSY` result means DMA, an active watchdog or buffered writes prevented
the exclusive window.
The test uses normal SPU reads after the window ends.

The transport accepts a 32-byte-aligned offset in the retail 2 MiB wave RAM
window. The read uses commands of at most sixteen sectors and a whole-read
deadline of at most 500 ms. The CPU polls during each transfer and keeps
interrupt dispatch masked through the final drain. Command recovery can add
time. Hardware that fails to stop or drain takes the direct driver's existing
retained halt policy before any client regains access.

This probe provides a byte-integrity check. Maple, networking and audio
latency during direct AICA transfers require physical measurements before
using the transport for live streaming.

## Looping playback

Run `make playback` to build `playback.elf` and generate `tones.afs`. Include
the archive at the root of the data track, for example with
`mkdcdisc -N -m -e playback.elf -f tones.afs -o playback.cdi`.
The probe plays stereo PCM16, mono PCM8 and mono AICA ADPCM in order.
`GDAUDIO PASS` requires advancing playheads, repeated source wraps and no
recovery. Listen for dropouts and check the stereo placement on a console.

Initialize `snd_stream` before opening a player. Use `snd_gdstream_open_fad`,
`snd_gdstream_open` or `kosdec_afs_gdstream_open`. Store whole banks with
left-channel sectors followed by right-channel sectors for stereo. A loop
must join cleanly at its endpoints. ADPCM carries its decoder state across
the wrap. The worker starts asynchronously and loops until close. On a
missed deadline it stops and re-primes from the beginning, which can cause a
gap. The worker holds the sound stream lock during a refill. Measure the
impact on other streams and peripherals before relying on it in a game.
