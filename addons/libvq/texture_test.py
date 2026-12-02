"""Check actual compact RGB565 bytes against source pixels (no tool decoder)."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data
            + struct.pack(">I", zlib.crc32(tag + data)))


def red(x, y):
    return ((x//2 + y//4 + (x % 2) * (y % 2)) % 2) == 0


def spread(n):
    return sum(((n >> i) & 1) << (2*i) for i in range(8))


with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    src = tmp / "fixture.png"
    raw = b"".join(b"\0" + b"".join(b"\xff\0\0" if red(x,y) else b"\0\xff\0"
                                     for x in range(16)) for y in range(16))
    src.write_bytes(b"\x89PNG\r\n\x1a\n" +
                    chunk(b"IHDR", struct.pack(">IIBBBBB",16,16,8,2,0,0,0)) +
                    chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
    dst = tmp / "out.dt"
    subprocess.run([sys.argv[1], "-i", src, "-o", dst, "-f", "rgb565",
                    "-c", "4"], check=True)
    data = dst.read_bytes()
    assert data[:4] == b"DcTx" and data[10] == 3 and len(data) == 128
    for y in range(16):
        for x in range(16):
            address = (spread(x//2) << 1) | spread(y//2)
            entry = data[64 + address] - 252
            assert 0 <= entry < 4
            pos = 32 + 8*entry + 2*(2*(x%2) + y%2)
            color, = struct.unpack_from("<H", data, pos)
            assert color == (0xf800 if red(x,y) else 0x07e0), (x,y,color)
    print("compact RGB565: all 256 source texels matched")

    # True palettized VQ: a stored vector contains multiple palette indices.
    for bits in (4, 8):
        subprocess.run([sys.argv[1], "-i", src, "-o", dst, "-c", "4",
                        "-C", "2", "-f", f"pal{bits}bpp"], check=True)
        data = dst.read_bytes()
        pal = pathlib.Path(str(dst) + ".pal").read_bytes()
        assert pal[:4] == b"DPAL" and struct.unpack_from("<I", pal, 4)[0] == 2
        assert data[10:12] == bytes((3, 1))
        colors = struct.unpack_from("<2I", pal, 8)
        per_entry = 64 // bits
        for y in range(16):
            for x in range(16):
                address = (spread(x) << 1) | spread(y)
                block, slot = divmod(address, per_entry)
                entry = data[64 + block] - 252
                assert 0 <= entry < 4
                packed, = struct.unpack_from("<Q", data, 32 + entry * 8)
                index = (packed >> (bits * slot)) & ((1 << bits)-1)
                assert colors[index] == (0xffff0000 if red(x,y) else 0xff00ff00)
        print(f"compact PAL{bits}: all 256 palette lookups matched")
