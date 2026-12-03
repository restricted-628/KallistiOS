#!/usr/bin/env python3
"""Emit the MPEG-1 Audio synthesis tables used by libMP2."""
import math
from pathlib import Path
import runpy

# These standard coefficients already have a verified in-tree generator.
source = Path(__file__).resolve().parents[2] / "libAHX" / "tools" / "generate_tables.py"
common = runpy.run_path(str(source))
window = common["WINDOW_NANO"]
mirror = tuple(-window[i] if i % 64 else window[i] for i in range(255, 0, -1))
window = window + mirror
floats = common["floats"]


def emit(name, rows):
    print(f"static const float {name}[{len(rows)}][{len(rows[0])}] = {{")
    for row in rows:
        print("    {")
        print("\n".join(floats(row, "        ")))
        print("    },")
    print("};")


print("/* Generated from the MPEG-1 Audio synthesis equations and Annex B. */")
print("#ifndef KOSDEC_MP2_TABLES_H")
print("#define KOSDEC_MP2_TABLES_H")
rows = list(range(16)) + list(range(33, 49))
emit("mp2_cosine", [[math.cos(math.pi * ((16 + row) * (2 * k + 1) % 128) / 64)
                    for k in range(32)] for row in rows])
emit("mp2_window", [[window[32 * tap + sample] / 1e9 * 32768
                    for tap in range(16)] for sample in range(32)])
scale = [2 ** (1 - i / 3) for i in range(63)]
print("static const float mp2_scale[63] = {")
print("\n".join(floats(scale)))
print("};")
print("#endif")
