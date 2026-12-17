#!/usr/bin/env python3
"""Verify the unmodified SH4DER-PVR dependency and direct header links."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
SUBMODULE = "addons/libsh4der/upstream"
PIN = "b61c48de803e9363640b2225232017ecaa885443"
MATHS_PATH = "third_party/kosmaths"
MATHS_PIN = "026cad788a378c08b7676016acad064367c46367"
URL = "https://github.com/JiltedValkyrie/SH4DER-PVR.git"


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], text=True).strip()


def verify():
    vendor = ROOT / SUBMODULE
    if not (vendor / ".git").exists():
        raise ValueError("initialize the pinned submodule first")
    if git(ROOT, "ls-files", "--stage", SUBMODULE).split() != ["160000", PIN, "0", SUBMODULE]:
        raise ValueError("SH4DER-PVR index pin differs from the reviewed revision")
    if git(ROOT, "config", "--file", ".gitmodules", "--get", f"submodule.{SUBMODULE}.url") != URL:
        raise ValueError("unexpected SH4DER-PVR repository")
    if Path(git(vendor, "rev-parse", "--show-toplevel")).resolve() != vendor.resolve():
        raise ValueError("vendor path is not its own repository")
    if git(vendor, "rev-parse", "HEAD") != PIN or git(vendor, "status", "--porcelain", "--untracked-files=all"):
        raise ValueError("vendor checkout is not the clean reviewed pin")
    maths = vendor / MATHS_PATH
    if not (maths / ".git").exists():
        raise ValueError("initialize SH4DER's third_party/kosmaths submodule")
    if git(vendor, "ls-tree", "HEAD", MATHS_PATH).split() != ["160000", "commit", MATHS_PIN, MATHS_PATH]:
        raise ValueError("unexpected KOSMOS Maths gitlink")
    if git(maths, "rev-parse", "HEAD") != MATHS_PIN or git(maths, "status", "--porcelain", "--untracked-files=all"):
        raise ValueError("KOSMOS Maths checkout is not the clean reviewed pin")
    links = [("sh4der", "include"), ("sh4dow_dc.h", "include/sh4dow_dc.h")]
    for header in ("ksma_cdefs.h", "ksma_colour.h", "ksma_exp.h",
                   "ksma_fill.h", "ksma_light2_pass.h", "ksma_mesh.h",
                   "ksma_mesh_lit.h", "ksma_mesh_lit2.h", "ksma_planes.h",
                   "ksma_project.h", "ksma_ray_cylinder.h", "ksma_seam.h",
                   "ksma_seam_pair.h", "ksma_shadow.h", "ksma_skin.h",
                   "ksma_sqsend.h", "ksma_strips.h",
                   "ksma_tri_row.h", "ksma_twiddle.h", "ksma_vertex.h",
                   "ksma_xform.h"):
        links.append((header, f"{MATHS_PATH}/include/{header}"))
        links.append((f"kosmaths/{header}", f"{MATHS_PATH}/include/{header}"))
    for name, target in links:
        link = ROOT / "addons/include" / name
        if not link.is_symlink() or link.resolve(strict=True) != vendor / target:
            raise ValueError(f"unexpected public header link: {name}")
    for license_path in (vendor / "LICENSE", maths / "LICENSE", ROOT / "addons/libsh4der/LICENSE.SH4DOW-DC"):
        if not license_path.is_file():
            raise ValueError(f"missing dependency license: {license_path}")


if __name__ == "__main__":
    try:
        verify()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"SH4DER-PVR verification failed: {error}") from error
    print(f"SH4DER-PVR: clean pinned dependency {PIN}")
