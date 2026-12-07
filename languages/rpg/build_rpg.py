"""Builds Open400i RPG for an Open400i disk: rpgc (RPGC.PGM) and the
run-time library, both compiled by occ.

    python3 languages/rpg/build_rpg.py OCC_HOST BUILD_DIR

Writes BUILD_DIR/rpg/out with files.txt, one NAME=PATH line per stream file
(for seed_qemu_disk.py --file): RPGC.PGM, rpg/librpg.a, rpg/include/rpgrt.h
and rpg/rpg.lst (occ's include path and library for CRTBNDRPG step 2).
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def run(*command):
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stdout.write(result.stdout + result.stderr)
        raise SystemExit(f"build_rpg: failed: {' '.join(command)}")


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_rpg.py OCC_HOST BUILD_DIR")
    occ, build = sys.argv[1], sys.argv[2]
    out = os.path.join(build, "rpg", "out")
    work = os.path.join(build, "rpg", "obj")
    for d in (os.path.join(out, "rpg", "include"), work):
        os.makedirs(d, exist_ok=True)
    run(occ, "-o", os.path.join(out, "RPGC.PGM"), os.path.join(HERE, "rpgc.c"))
    obj = os.path.join(work, "rpgrt.o")
    run(occ, "-I" + HERE, "-c", "-o", obj, os.path.join(HERE, "rpgrt.c"))
    run(occ, "-a", "-o", os.path.join(out, "rpg", "librpg.a"), obj)
    shutil.copyfile(os.path.join(HERE, "rpgrt.h"), os.path.join(out, "rpg", "include", "rpgrt.h"))
    with open(os.path.join(out, "rpg", "rpg.lst"), "w") as f:
        f.write("-Irpg/include\nrpg/librpg.a\n")
    names = ["RPGC.PGM", "rpg/librpg.a", "rpg/include/rpgrt.h", "rpg/rpg.lst"]
    with open(os.path.join(out, "files.txt"), "w") as f:
        for name in names:
            f.write(f"{name}={os.path.abspath(os.path.join(out, name))}\n")
    print(f"build_rpg: {len(names)} stream files in {out}")


if __name__ == "__main__":
    main()
