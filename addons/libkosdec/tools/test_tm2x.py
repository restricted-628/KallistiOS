"""Exercise host encoders through the libTM2X and libDuck playback decoders."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
dk4 = build / "dk4enc"
tm = build / "tm2xenc"
decode = build / "reader/host/decode"


def run(*args, fail=False):
    result = subprocess.run(list(map(str, args)), cwd=work, capture_output=True, timeout=30)
    if result.returncode != int(fail) or b"runtime error:" in result.stderr:
        raise RuntimeError((args, result.returncode, result.stderr))
    return result.stdout


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    audio = work / "stereo.raw"
    video = work / "sequence.yuv"
    movie = work / "test.avi"
    sound = work / "test.dk4"
    signal = [0] * 1600 + [((i % 160) - 80) * 250 for i in range(4800)]
    audio.write_bytes(b"".join(struct.pack("<hh", s, -s) for s in signal))
    run(dk4, audio, sound)
    assert sound.stat().st_size == 4 * 1607
    run(dk4, audio, sound, fail=True)
    for w, h in [(8, 8), (40, 24), (1024, 8), (1024, 1024)]:
        # Repeated neutrals exercise both intra and previous-picture blocks.
        size = w * h
        grey = bytes([128]) * (size * 3 // 2)
        ramp = bytes(range(256)) * (size // 256 + 1)
        video.write_bytes(grey * 2 + ramp[:size] + grey[:size // 2] + grey)
        run(tm, w, h, video, sound, movie, 4096)
        run(tm, w, h, video, sound, movie, fail=True)
        assert movie.read_bytes()[:4] == b"RIFF"
        pixels = run(decode, movie, "uyvy")
        assert len(pixels) == 4 * 2 * size
        assert pixels[:4 * size] == bytes([128]) * (4 * size)
        assert pixels[4 * size:6 * size] != pixels[:2 * size]
        pcm = run(decode, movie, "pcm")
        assert len(pcm) == len(signal) * 4
        samples = list(struct.iter_unpack("=hh", pcm))
        assert samples[:1600] == [(0, 0)] * 1600
        error = sum(abs(l - s) + abs(r + s) for (l, r), s in zip(samples, signal))
        assert error < len(signal) * 2 * 1000
        movie.unlink()

    audio.write_bytes(audio.read_bytes()[:-1])
    run(dk4, audio, "short.dk4", fail=True)
    assert not (work / "short.dk4").exists()
    video.write_bytes(bytes(4 * 96))
    for w in (0, 9, 1032, "8x"):
        run(tm, w, 8, video, sound, movie, fail=True)
    run(tm, 8, 8, video, sound, movie, 0, fail=True)
    run(tm, 8, 8, video, sound, movie, 4194305, fail=True)
    good = sound.read_bytes()
    for bad in (good[:-1607], good[:-1], good[:-1604] + b"\1" + good[-1603:]):
        sound.write_bytes(bad)
        run(tm, 8, 8, video, sound, movie, fail=True)
        assert not movie.exists()
    sound.write_bytes(good)
    video.write_bytes(bytes(383))
    run(tm, 8, 8, video, sound, movie, fail=True)
    assert not movie.exists()

print("TM2X/DK4 host authoring: A/V round trip and invalid inputs passed")
