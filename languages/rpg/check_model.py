"""Host check of Open400i RPG (make check-rpg-model).

    python3 languages/rpg/check_model.py RPGC_HOST WORK_DIR [CC]

Compiles every examples/*.rpgle with rpgc, then the C with the host C
compiler and rpgrt.c (record files become text files, see rpgrt.c), runs it
and compares the output with NAME.expected (NAME.input, if there, is
the console input). tests/*.rpgle must fail to
compile with the message on their `// expect:` line, except
runtime_error.rpgle, which must stop with status 2 and an RPG0103 message.
"""
import glob
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def run(command, env=None):
    return subprocess.run(command, capture_output=True, text=True, env=env)


def main():
    rpgc, work = sys.argv[1], sys.argv[2]
    cc = sys.argv[3] if len(sys.argv) > 3 else "cc"
    os.makedirs(work, exist_ok=True)
    runtime = os.path.join(work, "rpgrt.o")
    result = run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + HERE, "-c",
                  "-o", runtime, os.path.join(HERE, "rpgrt.c")])
    if result.returncode:
        raise SystemExit(result.stdout + result.stderr)
    failures = 0
    files = os.path.join(work, "files")
    shutil.rmtree(files, ignore_errors=True)
    os.makedirs(files)
    for pf in glob.glob(os.path.join(HERE, "examples", "*.pf")) + glob.glob(os.path.join(HERE, "examples", "*.dspf")):
        shutil.copy(pf, files)
    env = dict(os.environ, RPG_HOST_FILES=files)

    def build(source):
        name = os.path.splitext(os.path.basename(source))[0]
        c_file = os.path.join(work, name + ".c")
        exe = os.path.join(work, name)
        r = run([rpgc, "-o", c_file, source], env)
        if r.returncode:
            return None, r.stdout
        r = run([cc, "-std=gnu11", "-w", "-I" + HERE, "-o", exe, c_file, runtime])
        if r.returncode:
            return None, r.stdout + r.stderr
        return exe, ""

    # Build every example first: a program may call another (rpg_call
    # finds it in RPG_HOST_PROGRAMS).
    env["RPG_HOST_PROGRAMS"] = work
    built = {source: build(source) for source in sorted(glob.glob(os.path.join(HERE, "examples", "*.rpgle")))}
    for source in sorted(built):
        name = os.path.basename(source)
        exe, text = built[source]
        if not exe:
            print(f"FAIL {name}: did not compile\n{text}")
            failures += 1
            continue
        input_file = os.path.splitext(source)[0] + ".input"
        stdin_text = open(input_file).read() if os.path.exists(input_file) else ""
        r = subprocess.run([exe], capture_output=True, text=True, env=env, input=stdin_text)
        want = open(os.path.splitext(source)[0] + ".expected").read()
        if r.returncode or r.stdout != want:
            print(f"FAIL {name}: status {r.returncode}, output:\n{r.stdout}")
            failures += 1
        else:
            print(f"ok   {name} ({len(want.splitlines())} lines)")
    for source in sorted(glob.glob(os.path.join(HERE, "tests", "*.rpgle"))):
        name = os.path.basename(source)
        if name == "runtime_error.rpgle":
            exe, text = build(source)
            r = run([exe], env) if exe else None
            if not r or r.returncode != 2 or "RPG0103" not in r.stdout or "never" in r.stdout or "  SMALL          400" not in r.stdout:
                print(f"FAIL {name}: {text}{r.stdout if r else ''}")
                failures += 1
            else:
                print(f"ok   {name} (stopped with status 2)")
            continue
        expect = [l.split("// expect:", 1)[1].strip() for l in open(source) if "// expect:" in l][0]
        r = run([rpgc, "-o", os.path.join(work, "x.c"), source], env)
        if r.returncode == 0 or expect not in r.stdout:
            print(f"FAIL {name}: wanted '{expect}', got:\n{r.stdout}")
            failures += 1
        else:
            print(f"ok   {name} (refused: {expect.split('error: ', 1)[1]})")
    if failures:
        raise SystemExit(f"check_model: {failures} failure(s)")
    print("Open400i RPG model check passed")


if __name__ == "__main__":
    main()
