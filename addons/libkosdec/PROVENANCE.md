# Copyright and licenses

Copyright (C) 2026 Joseph Black for original KOSdec code.
Kyle Mayer shares credit on libAHX and the marked libADX named-file sources.
The libSFD IDCT implementations credit Falco Girgis and Joseph Black.
See the individual source notices and the [KOS License](LICENSE).

SH4ZAM is an independent pinned dependency with its own license.
libSFD uses native MPEG-1 picture decoding and the format codewords from
ISO/IEC 11172-2, Annex B. libAHX and libMP2 use synthesis tables generated
from ISO/IEC 11172-3, Annex B.

libTM2X and libDuck are independent implementations. Format and test references:
[TrueMotion 2X notes](https://codecs.multimedia.cx/2019/04/),
[NihAV decoder and frame checksums](https://git.nihav.org/?p=nihav.git;a=blob;f=nihav-duck/src/codecs/truemotion2x.rs),
[AVI RIFF](https://learn.microsoft.com/en-us/windows/win32/directshow/avi-riff-file-reference),
[Duck DK3](https://wiki.multimedia.cx/index.php/Duck_DK3_IMA_ADPCM)
and [Duck DK4](https://wiki.multimedia.cx/index.php/Duck_DK4_IMA_ADPCM).
FFmpeg was used for independent DK3, DK4 and PCM16 comparisons. Only synthetic
fixtures are included; no third-party decoder or media is linked or shipped.

libKVX is an independent KOS Video implementation. Its host encoder uses
libVQ. The tools and player link LZ4 separately. The tests generate synthetic
inputs; no movie assets are included.
