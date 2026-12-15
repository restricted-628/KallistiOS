"""Host archive checks with generated chunks. No source SDK files needed."""
import json
from pathlib import Path
from struct import pack
import subprocess
import sys
import tempfile


def chunk(tag, data):
    return tag + pack("<I", len(data)) + data


def header(flags, count, rows):
    return chunk(b"PVMH", pack("<HH", flags, count) + rows)


def check(exe, root):
    src = root / "test.pvm"
    dst = root / "out"

    def run(*args, valid=True):
        p = subprocess.run([exe, *args], capture_output=True)
        assert p.returncode == (0 if valid else 1), (args, p.stderr)
        return p.stdout

    def reject(data):
        src.write_bytes(data)
        run("--pvm-extract", src, dst, valid=False)
        assert not dst.exists()

    image = chunk(b"PVRT", pack("<IHH", 0x101, 8, 8) + bytes(range(128)) + bytes(16))
    vq = chunk(b"PVRT", pack("<IHH", 0x301, 8, 8) + bytes(2048) + bytes(range(16)))
    palette = chunk(b"PVPL", pack("<4H", 1, 17, 0, 16) + bytes(32))
    name = b'../same"\\\x82\xa0'
    rows = b"".join(pack("<H28sHHI", i, name, fmt, 0x11, (17 << 26) | (123 + i))
                    for i, fmt in [(1, 0x301), (0, 0x101)])
    table = header(0x1f0f, 2, rows)
    meta = chunk(b"COMM", b"log\0")
    prefix = meta + table + chunk(b"TEST", b"PVRT") + chunk(b"PVPN", b"pal\0")
    archive = prefix + palette + image + meta + vq
    for invalid in (b"", meta, table, table + table, table + image, archive[:-1],
                    archive + image, archive + b"?", b"PVMH" + pack("<I", 0xffffffff),
                    header(15, 2, rows[:-1]), header(0, 2, bytes(4)),
                    header(0, 1, pack("<H", 1)), header(0x100, 1, bytes(2)) + chunk(b"PVRT", bytes(8)),
                    prefix + image + vq, prefix + palette[:-1],
                    prefix + chunk(b"PVPL", pack("<4H", 6, 0, 0, 16) + bytes(32)) + image + vq):
        reject(invalid)

    src.write_bytes(header(0x400, 1, pack("<HI", 0, 48 << 26)))
    assert json.loads(run("--pvm-list", src))["textures"] == [{"slot": 0, "id": 0, "bank": 48}]
    run("--pvm-extract", src, dst, valid=False)
    assert not dst.exists()

    src.write_bytes(header(0x108, 1, pack("<HI", 0, 0xffffffff)) + image)
    assert json.loads(run("--pvm-list", src))["textures"][0]["global_index"] == 0xffffffff
    src.write_bytes(archive)
    info = json.loads(run("--pvm-list", src))
    run("--pvm-extract", src, dst)
    run("--pvm-extract", src, dst, valid=False)
    assert json.loads((dst / "manifest.json").read_bytes()) == info
    assert [(t["slot"], t["id"], t["global_index"]) for t in info["textures"]] == [
        (0, 1, 124), (1, 0, 123)]
    for t, raw in zip(info["textures"], (vq, image)):
        assert t["name"].encode("latin1") == name and t["bank"] == 17
        assert (dst / t["file"]).read_bytes() == raw
    pal, = info["palettes"]
    assert pal["name"] == "pal" and pal["count"] == 16
    assert (dst / pal["file"]).read_bytes() == palette


for tool in sys.argv[1:]:
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tool).resolve(), Path(tmp))
    print(tool, "PVM import passed")
