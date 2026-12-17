"""Build an AFS containing three raw loops. Each has four planar banks."""
import math
import struct
from pathlib import Path


def tone(bits, cycles):
    def sample(i):
        return math.sin(2 * math.pi * cycles * i / 16384)

    if bits == 16:
        return b''.join(struct.pack('<h', round(4000 * sample(i))) for i in range(16384))
    if bits == 8:
        return bytes(round(16 * sample(i)) & 255 for i in range(16384))
    # AICA ADPCM low nibble first. Magnitude 2 keeps the minimum step
    # constant. Equal runs of opposite sign close the predictor each cycle.
    return (b'\x22' * 32 + b'\xaa' * 32) * 128


members = []
for bits in (16, 8, 4):
    data = bytearray()
    for n in (120, 144, 180, 144):
        data.extend(tone(bits, n))
        if bits == 16:
            data.extend(tone(bits, n * 2))
    members.append(data)

output = bytearray(2048)
struct.pack_into('<4sI', output, 0, b'AFS\0', len(members))
for i, data in enumerate(members):
    struct.pack_into('<II', output, 8 + i * 8, len(output), len(data))
    output.extend(data)
Path('tones.afs').write_bytes(output)
