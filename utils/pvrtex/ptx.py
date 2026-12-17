#!/usr/bin/env python3
"""Pack pvrtex or pvrtex-libvq DcTx files as a standalone PTX1 archive."""
import argparse
from pathlib import Path
from struct import pack, pack_into, unpack_from
from zlib import crc32


def pad(data):
    return data + bytes(-len(data) % 32)


def dimension(n):
    return 8 <= n <= 1024 and not (n & (n - 1))


def texture(path, bank):
    raw = path.read_bytes()
    if len(raw) < 32 or raw[:4] != b'DcTx':
        raise ValueError(f'{path}: expected a DcTx texture')
    size, version, extra, cb, pal, w, h, mode = unpack_from('<IBBBBHHI', raw, 4)
    fmt = (mode >> 27) & 7
    mips, vq, linear, stride = (bool(mode & (1 << b)) for b in (31, 30, 26, 25))
    if (size != len(raw) or version or extra or any(raw[20:32]) or
            mode & 0x01fff800 or fmt == 7 or not dimension(h) or
            not (32 <= w <= 992 and w % 32 == 0 if stride else dimension(w)) or
            (stride and (not linear or (mode >> 6) & 31 != w // 32)) or
            (linear and (vq or mips or fmt >= 5)) or (mips and w != h) or
            (not vq and cb)):
        raise ValueError(f'{path}: unsupported or inconsistent DcTx layout')

    layout = 3 if vq else 2 if stride else 1 if linear else 0
    entries = cb + 1 if vq else 0
    bits = {5: 4, 6: 8}.get(fmt, 16)
    length = w * h * bits // 8
    if mips:
        # PTX1 uses the PVR's padded mip offsets, in encoded bytes.
        offset = (2 * w * w + 16) // 3
        length += offset // (16 // bits)
    if vq:
        length = entries * 8 + (length + 7) // 8
    if size != 32 + ((length + 31) & ~31) or any(raw[32 + length:]):
        raise ValueError(f'{path}: unexpected encoded size or padding')

    if (vq and mips and fmt >= 5 and entries < 256 and
            min(raw[32 + entries * 8:32 + length]) < 256 - entries):
        raise ValueError(f'{path}: index outside compact codebook')

    colors = b''
    if fmt >= 5:
        limit = 1 << bits
        if bank is None or not 0 <= bank < 1024 // limit or pal >= limit:
            raise ValueError(f'{path}: specify a valid PAL{bits} bank')
        dpal = Path(str(path) + '.pal').read_bytes()
        if dpal[:8] != pack('<4sI', b'DPAL', pal + 1) or len(dpal) != 8 + 4 * (pal + 1):
            raise ValueError(f'{path}: invalid or mismatched DPAL')
        colors = dpal[8:]
    elif bank is not None or pal:
        raise ValueError(f'{path}: non-indexed textures cannot use a palette')
    return (fmt, layout, w, h, mips, entries), raw[32:32 + length], colors


def archive(specs):
    inputs = {}
    for spec in specs:
        key, sep, path = spec.partition('=')
        number, colon, bank = key.partition(':')
        ident = int(number, 0)
        if not sep or not path or not 0 <= ident <= 8191 or ident in inputs:
            raise ValueError(f'invalid or duplicate texture ID in {spec}')
        inputs[ident] = (Path(path), int(bank, 0) if colon else None)

    count = len(inputs)
    descriptors = bytearray(8 * count)
    palettes, payload = bytearray(), bytearray()
    rows = []
    for i, (ident, (path, bank)) in enumerate(sorted(inputs.items())):
        fields, image, colors = texture(path, bank)
        if colors:
            offset = 8 + len(descriptors) + len(palettes)
            pack_into('<IHBx', descriptors, i * 8, offset, len(colors) // 4, bank)
            palettes.extend(colors)
        rows.append((ident, *fields, len(payload), len(image), crc32(image)))
        payload.extend(pad(image))

    block = b''
    if palettes:
        body = pad(bytes(8) + descriptors + palettes)[8:]
        block = pack('<4sI', b'PAL1', crc32(body)) + body
    start = 64 + count * 32 + len(block)
    total = start + len(payload)
    if total > 0xffffffff:
        raise ValueError('archive exceeds PTX1 size limit')
    table = b''.join(pack('<HBBHHHHIII8x', *fields, start + pos, size, checksum)
                     for *fields, pos, size, checksum in rows)
    header = pack('<4sHHIIHHIII28x', b'PTX1', 1, 64, total, count, 32, 0, start,
                  crc32(table), crc32(payload))
    return header + pack('<I', crc32(header)) + table + block + payload


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('textures', nargs='+', metavar='ID[:BANK]=FILE.dt')
    args = parser.parse_args()
    try:
        data = archive(args.textures)
        with args.output.open('xb') as output:
            output.write(data)
    except (ValueError, OSError) as error:
        parser.error(str(error))
