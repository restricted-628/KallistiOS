"""Exercise the legacy VQF writer via the normal pvrtex front end."""

import math
import pathlib
import re
import struct
import subprocess
import sys
import tempfile


def check(tool, root):
    source = root / "red.ppm"
    source.write_bytes(b"P6\n8 8\n255\n" + bytes((253, 0, 0)) * 64)
    output = root / "sample.vqf"

    def encode(*args):
        return subprocess.run(
            [tool, "-i", str(source), "-o", str(output), *args],
            capture_output=True, text=True,
        )

    result = encode("-f", "rgb565", "-c", "5", "--vq-rms")
    assert result.returncode == 0, result.stderr
    blob = output.read_bytes()
    assert blob[:12] == b"PV\x07\x04" + bytes(8)
    assert len(blob) == 12 + 64 + 16
    for value in blob[76:]:
        assert 248 <= value <= 255
        record = 12 + (value - 248) * 8
        assert blob[record:record + 8] == b"\x00\xf8" * 4
    rms = re.search(r"VQ RMS: ([\d.]+)", result.stderr)
    assert rms and abs(float(rms[1]) - math.sqrt(4 / 3)) < 1e-6

    result = encode("-f", "yuv", "-c", "5", "-m", "box2")
    assert result.returncode == 0, result.stderr
    blob = output.read_bytes()
    assert blob[:12] == b"PV\x4a\x04" + bytes(8)
    assert len(blob) == 12 + 64 + 22
    assert blob[76] == 255
    assert blob[68:76] == b"\x00\xf8" * 4

    for args in [("-f", "pal4bpp"), ("-c", "small"), ("-s",)]:
        result = encode(*args)
        assert result.returncode != 0 and output.read_bytes() == blob, result.stderr


    for fmt, code in (("rgb565", 3), ("argb4444", 4), ("argb1555", 5)):
        for mips in (False, True):
            args = ["-f", fmt] + (["-m", "box2"] if mips else [])
            output = root / "sample.rawvq"
            result = encode(*args)
            assert result.returncode == 0, result.stderr
            payload = output.read_bytes()
            assert len(payload) == 2048 + (22 if mips else 16)
            output = root / "sample.kmg"
            result = encode(*args)
            assert result.returncode == 0, result.stderr
            header = struct.pack("<7I36x", 0x474D4B, 1, 1,
                                 code | 0x300 | (0x400 if mips else 0),
                                 8, 8, len(payload))
            assert output.read_bytes() == header + payload
    for args in [("-f", "pal4bpp"), ("-c", "small"), ("-s",)]:
        assert encode(*args).returncode != 0
        assert output.read_bytes() == header + payload


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(directory))
    print(f"{sys.argv[1]}: raw VQ, KMG, VQF headers, decoded RGB565, YUV tail and RMS passed")
