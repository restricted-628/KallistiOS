# Bundled MPEG code notice

`pl_mpeg.h` is an adapted MIT-licensed snapshot of PL_MPEG by Dominic
Szablewski, pinned to
[c871f2be](https://github.com/phoboslab/pl_mpeg/tree/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023).
The original header blob is `b42f53f89f868a697435ab1e15742f370819ffbc`.
The bundled snapshot retains the upstream author and license notices.

libSFD compiles the adapted bitstream and picture decoder. The adaptation
changes input ownership, streaming, reconstruction, work limits, and private
symbol names. It calls the separate KOSdec IDCT in `../idct.c`. The
IDCT implementations in `../idct.c` and `../idct_dual.c` are credited in
those files, not derived from the bundled transform.

The libAHX table generator uses the synthesis window from this snapshot.
That data dependency does not extend to libAHX's parser or stream service.
