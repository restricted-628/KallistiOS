"""Cook a synthetic texture archive and embed it between two AFS members."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

encoder = Path('../pvrtex/pvrtex-libvq').resolve()
packer = Path('../pvrtex/ptx.py').resolve()
afs = Path('../../addons/libkosdec/libAFS/.build/host/afs').resolve()

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    header = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, 32, 32, 24, 32)
    pixels = bytes.fromhex('00ff00 0000ff ff0000 00ffff') * 256
    (root / 'grid.tga').write_bytes(header + pixels)
    specs = []
    for key, options in [('45:3', 'pal8bpp'), ('7', 'rgb565 -c 64'),
                         ('20:5', 'pal4bpp -c 16 -m'), ('46:2', 'pal8bpp -c 256 -m'),
                         ('19:4', 'pal4bpp'), ('2', 'rgb565'), ('72', 'rgb565 -c 256 -m')]:
        name = key.split(':')[0] + '.dt'
        subprocess.run([encoder, '-i', 'grid.tga', '-o', name, '-f', *options.split()],
                       cwd=root, check=True)
        specs.append(f'{key}={name}')
    subprocess.run([sys.executable, packer, 'all.ptx', *specs], cwd=root, check=True)
    # Compare raw encoder output independently of the runtime PTX1 reader.
    blob = (root / 'all.ptx').read_bytes()
    palette_base = 64 + 32 * len(specs)
    for i, key in enumerate((2, 7, 19, 20, 45, 46, 72)):
        row = 64 + 32 * i
        assert struct.unpack_from('<H', blob, row)[0] == key
        start, size = struct.unpack_from('<II', blob, row + 12)
        encoded = (root / f'{key}.dt').read_bytes()
        assert blob[start:start + size] == encoded[32:32 + size]
        if key in (20, 46):
            # The PAL4 chain ends with four bytes of a shared vector.
            assert size == (16 * 8 + 86 if key == 20 else 256 * 8 + 171)
        if key in (19, 20, 45, 46):
            offset, count = struct.unpack_from('<IH', blob, palette_base + 8 + 8 * i)
            colors = (root / f'{key}.dt.pal').read_bytes()[8:]
            begin = palette_base + offset
            assert blob[begin:begin + count * 4] == colors
    subprocess.run([afs, 'pack', 'test.afs', 'grid.tga', 'all.ptx', '7.dt'],
                   cwd=root, check=True)
    data = (root / 'test.afs').read_bytes()
    with Path(sys.argv[1]).open('w') as out:
        print('static uint8_t disc[] = {', file=out)
        for i in range(0, len(data), 24):
            print(','.join(map(str, data[i:i + 24])) + ',', file=out)
        print('};', file=out)
