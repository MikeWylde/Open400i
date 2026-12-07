"""Builds the Open400i SQL precompiler for an Open400i disk: sqlpre
(SQLPRE.PGM), compiled by occ.

    python3 languages/sql/build_sql.py OCC_HOST BUILD_DIR

Writes BUILD_DIR/sql/out with SQLPRE.PGM and files.txt, one NAME=PATH line
per stream file (for seed_qemu_disk.py --file). The SQL run-time
(o4sql.h) is compiled into librpg.a and libcob.a by their own builds.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_sql.py OCC_HOST BUILD_DIR")
    occ, build = sys.argv[1], sys.argv[2]
    out = os.path.join(build, "sql", "out")
    os.makedirs(out, exist_ok=True)
    program = os.path.join(out, "SQLPRE.PGM")
    result = subprocess.run([occ, "-o", program, os.path.join(HERE, "sqlpre.c")],
                            capture_output=True, text=True)
    if result.returncode != 0:
        sys.stdout.write(result.stdout + result.stderr)
        raise SystemExit("build_sql: occ failed on sqlpre.c")
    with open(os.path.join(out, "files.txt"), "w") as f:
        f.write(f"SQLPRE.PGM={os.path.abspath(program)}\n")
    print(f"build_sql: SQLPRE.PGM in {out}")


if __name__ == "__main__":
    main()
