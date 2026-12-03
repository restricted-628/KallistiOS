"""Exercise the legacy VQF writer via the normal pvrtex front end."""

import math
import pathlib
import re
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


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(directory))
    print(f"{sys.argv[1]}: VQF headers, decoded RGB565, YUV tail and RMS passed")
