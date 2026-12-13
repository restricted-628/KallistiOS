# libDuck — Duck DK3 and DK4 ADPCM

Decode extracted soundtracks or audio blocks from a demuxer without pulling
in the AVI reader, TrueMotion video, PVR, AICA, a scheduler or a file reader.
This is a PCM16 decoder, not a WAV parser or an AICA ADPCM passthrough.

```sh
make test sanitize
make sh4 example-sh4 install PREFIX=/path/to/addons
.build/host/decode dk3 2 2048 soundtrack.dk3 > soundtrack.pcm
```

Include `<kosdec/duck.h>` and link `-lDuck`. Supply complete blocks without
container padding. Get the channel count, block alignment and sample rate from
your source. The [example](examples/decode.c) accepts fixed-size blocks and
writes native-endian PCM16, interleaved for stereo.

| Tag | Channels | Function |
| --- | --- | --- |
| 0x62 | Stereo | `kosdec_dk3_decode` |
| 0x61 | Mono or stereo | `kosdec_dk4_decode` |

Use `kosdec_duck_frames(tag, channels, block_bytes)` for capacity **in sample
frames**; allocate that many times the channel count in `int16_t` elements.
Zero means unsupported format or size. Decode with distinct input and output
buffers. Only use the returned frames on `KOSDEC_DUCK_OK`. The codec has no
heap allocations or persistent state.

The decoder uses a 2,848-byte read-only table for the integer step and next
index. It applies the sign after truncating the step, then clips each predictor
to PCM16. GCC 16.2 used fewer simulated instructions for stereo DK4 at `-O2`
than at `-O3` with this table. The SH-4 decoder defaults to `-O2` and the
standalone example still builds at `-O3`. Set `SH_CFLAGS` to override both.
