"""Independent KVX interleaved-to-banked picture, audio, padding and directory check."""
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import sys
import tempfile
from zlib import crc32


def word(b, at):
    return unpack_from('<I', b, at)[0]


def checked(header, data):
    return header + pack('<I', crc32(header + data)) + data


def verify(src, dst):
    assert src[:4] == b'KVX2' and dst[:4] == b'KVX3'
    assert src[4:20] == dst[4:20] and src[24:28] == dst[24:28] == b'YA4S'
    assert word(src, 20) == len(src) and word(dst, 20) == len(dst)
    ticks = word(src, 16)
    groups = (ticks * 1600 + 16383) // 16384
    end = 36 + 8 * groups
    assert dst[:end] == checked(dst[:28], dst[32:end])
    pos = (end + 2047) & ~2047
    assert not any(dst[end:pos])
    old = 32 + min(16, ticks) * 1600
    audio = bytearray(src[32:old])
    assert src[:old] == checked(src[:28], audio)
    planar = bytearray()
    frame = 0
    for group in range(groups):
        start = pos
        while frame < ticks and frame * 1600 < (group + 1) * 16384:
            n = word(src, old) & 0xffffff
            extra = 1600 if frame + 16 < ticks else 0
            data = src[old+12:old+12+extra+n]
            assert src[old:old+12+len(data)] == checked(src[old:old+8], data)
            assert dst[pos:pos+12+n] == checked(src[old:old+8], data[extra:])
            audio.extend(data[:extra])
            pos += 12 + n
            old += 12 + extra + n
            frame += 1
        assert pos - start == word(dst, 32 + 4 * group)
        last = (pos + 2047) & ~2047
        assert not any(dst[pos:last])
        pos = last
        for bank in ([0, 1] if not group else [group + 1]):
            b = dst[pos:pos+16384]
            assert len(b) == 16384 and crc32(b) == word(dst, 32 + 4*(groups+bank))
            for left, right in zip(b[:8192], b[8192:]):
                planar.append(((left & 15) << 4) | (right & 15))
                planar.append((left & 240) | (right >> 4))
            pos += 16384
    assert old == len(src) and pos == len(dst) and frame == ticks
    assert len(audio) == ticks*1600 and planar[:len(audio)] == audio
    assert all((x & 0x77) == 0 for x in planar[-8192:])
    return ticks


def fixture(ticks):
    audio = bytes(range(256)) * ((ticks * 1600 + 255) // 256)
    audio = audio[:ticks*1600]
    lead = audio[:min(16, ticks)*1600]
    body = bytearray(checked(pack('<II', 20992, 20992), audio[25600:27200] + bytes(20992)))
    for i in range(1, ticks):
        pos = (i+16)*1600
        body += checked(pack('<II', 2 << 24, 0), audio[pos:pos+1600])
    header = pack('<4sHHIIII4s', b'KVX2', 640, 448, 30, 48000, ticks,
                  32+len(lead)+len(body), b'YA4S')
    return checked(header, lead) + body


def test(tool):
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = Path(tmp)/'old', Path(tmp)/'new'
        def run():
            return subprocess.run([tool, src, dst], capture_output=True).returncode
        for ticks in (1, 10, 11, 16, 17, 21, 256, 2600):
            src.write_bytes(fixture(ticks))
            assert not run()
            assert verify(src.read_bytes(), dst.read_bytes()) == ticks
            assert run() and dst.exists()
            dst.unlink()
        for n in (0, 28, 33, -1):
            bad = bytearray(fixture(17))
            bad[n] ^= 1
            src.write_bytes(bad)
            assert run() and not dst.exists()
    print('KVX (banked): short/straddling/exact/multi-sector clips and rejection checks passed')


if __name__ == '__main__':
    if len(sys.argv) == 2:
        test(sys.argv[1])
    else:
        print(verify(*(Path(p).read_bytes() for p in sys.argv[1:])), 'ticks verified')
