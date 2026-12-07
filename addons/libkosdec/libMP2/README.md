# libMP2

Standalone MPEG-1 Audio Layer II decoder for KOSdec. It decodes
elementary MP2 frames to interleaved PCM16 at 32, 44.1 and 48 kHz.
The decoder handles mono, stereo, joint stereo, dual channel and
optional frame CRC. Each frame produces 1,152 samples per channel.

`<kosdec/mp2.h>` takes a complete input frame and reports its exact size.
`<kosdec/mp2_stream.h>` accepts fragmented input with one frame of
caller-owned staging. The caller owns the input, output and workspace,
and decides when to service or submit decoded PCM. Reset the decoder
on a seek or a change in source sample rate or channel count.

- `make sh4` builds the archive.
- `make install PREFIX=/path/to/addons` stages both headers and the archive.
- `make test` and `make sanitize` exercise the host decoder and stream.

Link with `-lMP2`. SH-4 builds use the pinned SH4ZAM dot product for
the synthesis filter bank and restore the caller's FPSCR. The codec
and stream do not depend on the other KOSdec archives or an audio device.

The public stream accepts complete standard frames and exact EOF.
Strip any known wrapper, application metadata or trailing footer at
the source boundary. Free format, MPEG-2 LSF, Layer I/III, encoding,
and application/device playback are outside this implementation.
The tables can be reproduced with `python3 tools/generate_tables.py`.

## Try it

`gmake example` runs [a two-fragment decode](examples/decode-fragments.c)
from a synthetic frame. It prints 1,152 silent stereo frames at 44.1 kHz
and checks explicit EOF. `gmake example-sh4` builds the same example as
`.build/sh4/decode-fragments.elf`. It does not start the sound device.
