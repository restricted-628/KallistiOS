"""Decode actual palette VQ entries; do not share the cooker's mip helpers."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def white(size, x, y):
    if size == 16:
        return x >= 14 and y >= 12  # Only the last partial PAL4 vector.
    return size in (1, 4)


def write_tga(path, size):
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0,
                         size, size, 24, 32)
    path.write_bytes(header + b"".join(
        bytes([255 if white(size, x, y) else 0]) * 3
        for y in range(size) for x in range(size)))


def morton(x, y):
    return sum((((x >> i & 1) << 1) | (y >> i & 1)) << (2*i)
               for i in range(4))


def check(exe, tmp, bits, slots, mipped, custom):
    sizes = (16, 8, 4, 2, 1) if custom else (16,)
    args = [str(exe)]
    for size in sizes:
        args.extend(("-i", str(tmp / f"{size}.tga")))
    dst = tmp / "out.dt"
    args.extend(("-o", str(dst), "-f", f"pal{bits}bpp", "-c", str(slots),
                 "--palette", str(tmp / "16.tga"), "-C", "2"))
    if mipped:
        args.extend(("-m", "-S"))
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL)
    data = dst.read_bytes()
    palette = pathlib.Path(str(dst) + ".pal").read_bytes()
    assert data[:4] == b"DcTx" and data[10:12] == bytes((slots-1, 1))
    assert palette[:8] == b"DPAL\x02\0\0\0"
    colors = struct.unpack_from("<2I", palette, 8)
    mismatches = []
    for size in sizes:
        # Three leading texels of padding, then levels in ascending size.
        start = 3 + sum(4**i for i in range(size.bit_length()-1)) if mipped else 0
        for y in range(size):
            for x in range(size):
                block, pos = divmod(start + morton(x, y), 64 // bits)
                code = data[32 + 8*slots + block] - (256-slots)
                assert 0 <= code < slots
                vector, = struct.unpack_from("<Q", data, 32 + code*8)
                color = colors[(vector >> (pos*bits)) & ((1<<bits)-1)]
                if color != (0xffffffff if white(size, x, y) else 0xff000000):
                    mismatches.append((size, x, y))
    assert not mismatches, (exe.name, bits, slots, mipped, custom, mismatches)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        for size in (1, 2, 4, 8, 16):
            write_tga(tmp / f"{size}.tga", size)
        for name in sys.argv[1:]:
            for bits in (4, 8):
                for slots in (16, 256):
                    for mipped, custom in ((False, False), (True, False), (True, True)):
                        check(pathlib.Path(name).resolve(), tmp, bits, slots, mipped, custom)
            print(f"{name}: PAL4/PAL8 compact and full mip regression passed")
