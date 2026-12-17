"""Synthetic video, independent YA4S encoder, checksums and rejection."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

build = Path(sys.argv[1]).resolve()


def run(tool, *args, fail=False):
    result = subprocess.run([build / tool, *args], cwd=work, capture_output=True)
    if result.returncode != int(fail) or b"runtime error:" in result.stderr:
        raise RuntimeError((args, result.returncode, result.stderr))


def yamaha(values):
    step, sample = 127, 0
    for x in values:
        mag = min(7, abs(x - sample) * 4 // step)
        sign = -1 if x < sample else 1
        diff = min(32767, step * (2 * mag + 1) // 8)
        sample = max(-32768, min(32767, sample + sign * diff))
        step = min(24576, max(127, step * [230,230,230,230,307,409,512,614][mag] // 256))
        yield mag + (8 if sign < 0 else 0)


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    path = work / "movie.kvx"
    ticks = 21
    frames = 1600 * ticks
    left = [(i * 389) % 65536 - 32768 for i in range(frames)]
    right = [(i * 313 + 32768) % 65536 - 32768 for i in range(frames)]
    data = b"".join(struct.pack("<hh", l, r) for l, r in zip(left, right))
    (work / "sound.pcm").write_bytes(data)
    with (work / "sequence.yuv").open("wb") as f:
        for i in range(ticks):
            f.write(bytes([30 + 5 * (i // 7)]) * (640 * 448))
            f.write(bytes([128]) * (640 * 224))
    run("kvxenc", "sequence.yuv", "sound.pcm", path)
    run("kvxcheck", path, "decoded.yuv")
    assert (work / "decoded.yuv").read_bytes() == (work / "sequence.yuv").read_bytes()
    blob = path.read_bytes()
    run("kvxenc", "sequence.yuv", "sound.pcm", path, fail=True)
    assert path.read_bytes() == blob
    lead = 32 + 16 * 1600
    audio = bytearray(blob[32:lead])
    assert zlib.crc32(blob[:28] + audio) == struct.unpack_from("<I", blob, 28)[0]
    at = lead
    for i in range(ticks):
        code, rows, crc = struct.unpack_from("<III", blob, at)
        count = 1600 if i + 16 < ticks else 0
        end = at + 12 + count + (code & 0xffffff)
        audio.extend(blob[at+12:at+12+count])
        assert zlib.crc32(blob[at:at+8] + blob[at+12:end]) == crc
        at = end
    assert at == len(blob)
    assert audio == bytes(l * 16 + r for l, r in zip(yamaha(left), yamaha(right)))
    assert blob[:4] == b"KVX2"
    bad = work / "bad.kvx"
    for position in (0, 4, 8, 12, 16, 20, 24, 28, 32, lead, lead+4, lead+11, lead+12, -1):
        damaged = bytearray(blob)
        damaged[position] ^= 1
        bad.write_bytes(damaged)
        run("kvxcheck", bad, fail=True)
    for sample in (b"KVX1"+blob[4:], blob[:31], blob[:-1], blob + b"\0"):
        bad.write_bytes(sample)
        run("kvxcheck", bad, fail=True)
    # Distinct texels in each quadrant across both twiddle squares.
    # Vary chroma too, so a transposed U/V or Morton walk is detectable.
    yuv = bytearray(640 * 448 * 3 // 2)
    for y in range(448):
        for x in range(640):
            group = (x // 64 + 3 * (y // 64)) % 4
            yuv[y*640+x] = 16 + group*40 + (x%4)*6 + (y%4)
            if not (x%2 or y%2):
                pos = 640*448 + (y//2)*320 + x//2
                yuv[pos] = 95 + group*8 + x%4
                yuv[pos+640*112] = 169 - group*7 - y%4
    (work / "tiles.yuv").write_bytes(yuv)
    (work / "one.pcm").write_bytes(data[:6400])
    run("kvxenc", "tiles.yuv", "one.pcm", "tiles.kvx")
    run("kvxcheck", "tiles.kvx", "tiles-out.yuv")
    assert (work / "tiles-out.yuv").read_bytes() == yuv
    run("kvxenc", "tiles.yuv", "one.pcm", "color.kvx", "21800", "--color")
    run("kvxcheck", "color.kvx", "color.yuv")
    assert (work / "color.yuv").read_bytes() == yuv
    (work / "sound.pcm").write_bytes(data[6400:])
    run("kvxenc", "sequence.yuv", "sound.pcm", "short.kvx", fail=True)
    assert not (work / "short.kvx").exists()
print("KVX: continuous stereo, repeated frames, CRC, corrupt/mismatched inputs passed")
