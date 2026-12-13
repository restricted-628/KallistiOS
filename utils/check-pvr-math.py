#!/usr/bin/env python3
"""Check direct libm dependencies in built Dreamcast graphics archives."""

from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
ARCH = ROOT / "kernel/arch/dreamcast"
# See doc/sh4zam-consumer-audit.md for the precision boundaries.
ROTATION = {"_sinf", "_cosf", "_sincosf"}
ALLOWED = {
    "animation.o": {"_floor", "_fmod", "_fmodf"},
    "pvr_cell.o": ROTATION | {"_floor", "_fmod"},
    "pvr_deform.o": {"_sqrt"},
    "pvr_particle.o": ROTATION,
    "pvr_sprite_geometry.o": ROTATION,
    "pvr_tilemap.o": ROTATION | {"_ceil", "_floor"},
}


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def audit(archive, expected, math_symbols):
    members = set(output("sh-elf-ar", "t", archive).splitlines())
    missing = expected - members
    if missing:
        raise SystemExit(f"{archive.name}: missing {sorted(missing)}")
    errors = []
    for line in output("sh-elf-nm", "-A", "-u", archive).splitlines():
        prefix, kind, symbol = line.rsplit(None, 2)
        member = prefix.rstrip(":").rsplit(":", 1)[-1]
        if member not in expected or kind != "U" or symbol not in math_symbols:
            continue
        if symbol not in ALLOWED.get(member, set()):
            errors.append(f"{member}: unexpected {symbol}")
    if errors:
        raise SystemExit("\n".join(errors))
    print(f"{archive.name}: {len(expected)} graphics objects checked")


def main():
    libm = output("sh-elf-gcc", "-ml", "-m4-single", "-print-file-name=libm.a")
    symbols = {row.split()[-1] for row in
               output("sh-elf-nm", "-g", "--defined-only", libm).splitlines()
               if len(row.split()) == 3}
    if not {"_sqrt", "_sinf", "_fminf"} <= symbols:
        raise SystemExit("Cannot identify SH-4 libm exports")
    pvr = ARCH / "hardware/pvr"
    objects = {src.stem + ".o" for src in pvr.glob("*.c")}
    objects.update({"pvr_send_to_ta.o", "animation.o", "collision.o",
                    "matrix_camera.o", "matrix_compose.o", "matrix_stack.o"})
    audit(ROOT / "lib/dreamcast/libkallisti.a", objects, symbols)
    adapters = ROOT / "addons/libsh4der/kos"
    audit(ROOT / "addons/lib/dreamcast/libsh4der.a",
          {src.stem + ".o" for src in adapters.glob("*.c")}, symbols)


if __name__ == "__main__":
    main()
