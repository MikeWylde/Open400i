#!/usr/bin/env python3
"""Builds GnuCOBOL for Open400i with occ, Open400i's own C compiler.

usage: build_cobol.py OCC_HOST BUILD_DIR [--tarballs DIR]

GnuCOBOL 3.2 and the GMP 6.3.0 library it needs are not part of this
repository. The script fetches them from ftp.gnu.org (or takes them from
--tarballs DIR), checks their SHA-256, and builds them in BUILD_DIR/cobol:

1. Configure and build both with the powerpc64-linux-gnu cross compiler.
   That build is only a means: it runs the configure checks and generates
   GMP's tables, and its make log lists every compile command.
2. Replay each compile command with occ instead, using a config.h edited for
   Open400i (config-open400i.py), which leaves out what Open400i lacks.
3. Make occ libraries and link cobc. COBOL programs need libcob and the part
   of GMP libcob uses; that part is found by linking with occ -t.

The result, in BUILD_DIR/cobol/out, is what the Open400i disk needs:
COBC.PGM, cobol/libcob.a, cobol/libgmp.a, cobol/cobol.lst,
cobol/include/... and cobol/config/default.conf (see files.txt there).
"""
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from config_open400i import patch_gmp_config, patch_cobol_config  # noqa: E402

PACKAGES = {
    "gmp": ("gmp-6.3.0.tar.xz", "https://ftp.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz",
            "a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898"),
    "gnucobol": ("gnucobol-3.2.tar.xz", "https://ftp.gnu.org/gnu/gnucobol/gnucobol-3.2.tar.xz",
                 "3bb48af46ced4779facf41fdc2ee60e4ccb86eaa99d010b36685315df39c2ee2"),
}
CROSS = "powerpc64-linux-gnu"
CROSS_CC = f"{CROSS}-gcc -std=gnu11"


# Tools the cross build needs, with the Ubuntu/Debian package of each. GMP's
# configure stops without m4.
NEEDED_TOOLS = [(f"{CROSS}-gcc", "gcc-powerpc64-linux-gnu"),
                (f"{CROSS}-ar", "binutils-powerpc64-linux-gnu"),
                ("m4", "m4"), ("make", "make")]


def check_tools():
    missing = [package for tool, package in NEEDED_TOOLS if shutil.which(tool) is None]
    if missing:
        sys.exit("build_cobol: missing tools for the COBOL build. On Ubuntu or Debian:\n"
                 f"  sudo apt install {' '.join(missing)}\nthen run make cobol again.")


def run(command, cwd, log):
    print(f"  {os.path.basename(log)}: {command if isinstance(command, str) else ' '.join(command)}")
    with open(log, "w") as out:
        r = subprocess.run(command, cwd=cwd, stdout=out, stderr=subprocess.STDOUT,
                           shell=isinstance(command, str))
    if r.returncode != 0:
        # The end of the log usually names the cause (configure: error: ...).
        tail = open(log, errors="replace").read().splitlines()[-12:]
        print("\n".join("    " + line for line in tail), file=sys.stderr)
        sys.exit(f"build_cobol: failed, see {log}")


def fetch(work, tarballs):
    os.makedirs(os.path.join(work, "dl"), exist_ok=True)
    sources = {}
    for name, (file, url, digest) in PACKAGES.items():
        path = os.path.join(work, "dl", file)
        if not os.path.exists(path):
            local = os.path.join(tarballs, file) if tarballs else None
            if local and os.path.exists(local):
                shutil.copyfile(local, path)
            else:
                print(f"  downloading {url}")
                with urllib.request.urlopen(url) as response, open(path + ".part", "wb") as out:
                    shutil.copyfileobj(response, out)
                os.replace(path + ".part", path)
        actual = hashlib.sha256(open(path, "rb").read()).hexdigest()
        if actual != digest:
            sys.exit(f"build_cobol: {file} has SHA-256 {actual}, expected {digest}")
        source = os.path.join(work, "src", file[:-len(".tar.xz")])
        if not os.path.isdir(source):
            os.makedirs(os.path.join(work, "src"), exist_ok=True)
            with tarfile.open(path) as archive:
                archive.extractall(os.path.join(work, "src"), filter="data")
        sources[name] = source
    return sources


CALL_MARK = "/* Open400i: CALL of other programs */"
CALL_HOOK = CALL_MARK + """
#ifdef __OPEN400I__
	if (module_type == COB_MODULE_TYPE_PROGRAM) {
		extern void *cob_open400i_program (const char *);
		func = cob_open400i_program (name);
		if (func != NULL) {
			insert (name, func, NULL, NULL, NULL, 1);
			resolve_error = NULL;
			return func;
		}
	}
#endif
"""
CALL_ANCHOR = """#endif
	snprintf (resolve_error_buff, (size_t)CALL_BUFF_MAX,
		  "module '%s' not found", name);
	set_resolve_error (module_type);
	return NULL;
}"""


FILEIO_MARK = "/* Open400i: record files */"
FILEIO_ANCHOR = """static const struct cob_fileio_funcs	*fileio_funcs[COB_ORG_MAX] = {
	&sequential_funcs,
	&lineseq_funcs,
	&relative_funcs,
	&indexed_funcs,
	NULL
};"""
FILEIO_HOOK = FILEIO_MARK + """
#ifdef __OPEN400I__
extern int cob_open400i_is_record_file (const char *);
extern int cob_open400i_open (cob_file *, char *, const enum cob_open_mode, const int);
extern int cob_open400i_close (cob_file *, const int);
extern int cob_open400i_start (cob_file *, const int, cob_field *);
extern int cob_open400i_read (cob_file *, cob_field *, const int);
extern int cob_open400i_read_next (cob_file *, const int);
extern int cob_open400i_write (cob_file *, const int);
extern int cob_open400i_rewrite (cob_file *, const int);
extern int cob_open400i_delete (cob_file *);

static const struct cob_fileio_funcs open400i_funcs = {
	cob_open400i_open,
	cob_open400i_close,
	cob_open400i_start,
	cob_open400i_read,
	cob_open400i_read_next,
	cob_open400i_write,
	cob_open400i_rewrite,
	cob_open400i_delete
};

/* SEQUENTIAL: a record file when the name is one, else a stream file. */
static int
open400i_seq_open (cob_file *f, char *filename, const enum cob_open_mode mode, const int sharing)
{
	if (cob_open400i_is_record_file (filename)) {
		return cob_open400i_open (f, filename, mode, sharing);
	}
	return cob_file_open (f, filename, mode, sharing);
}
static int
open400i_seq_close (cob_file *f, const int opt)
{
	return f->extfh_ptr ? cob_open400i_close (f, opt) : cob_file_close (f, opt);
}
static int
open400i_seq_read (cob_file *f, const int opt)
{
	return f->extfh_ptr ? cob_open400i_read_next (f, opt) : sequential_read (f, opt);
}
static int
open400i_seq_write (cob_file *f, const int opt)
{
	return f->extfh_ptr ? cob_open400i_write (f, opt) : sequential_write (f, opt);
}
static int
open400i_seq_rewrite (cob_file *f, const int opt)
{
	return f->extfh_ptr ? cob_open400i_rewrite (f, opt) : sequential_rewrite (f, opt);
}

static const struct cob_fileio_funcs open400i_sequential_funcs = {
	open400i_seq_open,
	open400i_seq_close,
	dummy_start,
	dummy_read,
	open400i_seq_read,
	open400i_seq_write,
	open400i_seq_rewrite,
	dummy_delete
};

static const struct cob_fileio_funcs	*fileio_funcs[COB_ORG_MAX] = {
	&open400i_sequential_funcs,
	&lineseq_funcs,
	&open400i_funcs,
	&open400i_funcs,
	NULL
};
#else
"""


def patch_fileio(cob_src):
    """Sends INDEXED and RELATIVE files, and SEQUENTIAL files named like a
    record file (LIB/FILE), to open400i_fileio.c. Marked, so a second run
    leaves the file as it is."""
    path = os.path.join(cob_src, "libcob", "fileio.c")
    s = open(path).read()
    if FILEIO_MARK in s:
        return
    if s.count(FILEIO_ANCHOR) != 1:
        sys.exit("build_cobol: libcob/fileio.c is not the expected GnuCOBOL 3.2 file")
    s = s.replace(FILEIO_ANCHOR, FILEIO_HOOK + FILEIO_ANCHOR + "\n#endif")
    open(path, "w").write(s)


TREE_MARK = "/* Open400i: INDEXED files are record files */"
TREE_ANCHOR = "#if\t!defined (WITH_INDEX_EXTFH) && \\\n"


def patch_tree(cob_src):
    """cobc refuses ORGANIZATION INDEXED when libcob has no ISAM library;
    on Open400i the record-file handler serves it. Marked like the others."""
    path = os.path.join(cob_src, "cobc", "tree.c")
    s = open(path).read()
    if TREE_MARK in s:
        return
    if s.count(TREE_ANCHOR) != 1:
        sys.exit("build_cobol: cobc/tree.c is not the expected GnuCOBOL 3.2 file")
    s = s.replace(TREE_ANCHOR, TREE_MARK + "\n#if\t!defined (__OPEN400I__) && !defined (WITH_INDEX_EXTFH) && \\\n")
    open(path, "w").write(s)


def patch_call(cob_src):
    """Lets libcob's CALL find an Open400i program (NAME.PGM) when no COBOL
    module of that name is linked in; open400i_call.c runs it. The edit is
    marked, so a second run leaves the file as it is."""
    path = os.path.join(cob_src, "libcob", "call.c")
    s = open(path).read()
    if CALL_MARK in s:
        return
    if s.count(CALL_ANCHOR) != 1:
        sys.exit("build_cobol: libcob/call.c is not the expected GnuCOBOL 3.2 file")
    s = s.replace(CALL_ANCHOR, CALL_ANCHOR.replace("#endif\n", "#endif\n" + CALL_HOOK, 1))
    open(path, "w").write(s)


def compile_commands(build):
    """(directory, arguments, source, object) for each compile in make.log."""
    jobs, seen, cwd = [], set(), build
    for line in open(os.path.join(build, "make.log")).read().splitlines():
        m = re.search(r"Entering directory '([^']+)'", line)
        if m:
            cwd = m.group(1)
            continue
        if line.startswith("libtool: compile:"):
            words = shlex.split(line.split(":", 2)[2])
        elif line.startswith(f"{CROSS}-gcc") and " -c " in line and "--mode" not in line:
            words = shlex.split(line)
        else:
            continue
        args, src, obj, i = [], None, None, 1
        while i < len(words):
            w = words[i]
            if w in ("-o", "-MT", "-MF"):
                if w == "-o":
                    obj = words[i + 1]
                i += 2
                continue
            if w.startswith(("-I", "-D")):
                if w.startswith("-I") and not os.path.isabs(w[2:]):
                    w = "-I" + os.path.normpath(os.path.join(cwd, w[2:]))
                args.append(w)
            elif not w.startswith("-"):
                src = w
            i += 1
        if (cwd, obj) not in seen:
            seen.add((cwd, obj))
            jobs.append((cwd, args, src, obj))
    return jobs


def replay(occ, build, out, config_dir):
    """Compiles every file of a gcc build again with occ; returns the objects by directory."""
    objects = {}
    for cwd, args, src, obj in compile_commands(build):
        rel = os.path.relpath(cwd, build)
        target = os.path.normpath(os.path.join(out, rel, obj))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        r = subprocess.run([occ, "-c", "-o", target, "-I" + config_dir] + args + [src],
                           cwd=cwd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"build_cobol: occ failed on {rel}/{src}:\n{r.stderr or r.stdout}")
        objects.setdefault(rel, []).append(target)
    return objects


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    occ = os.path.abspath(sys.argv[1])
    work = os.path.join(os.path.abspath(sys.argv[2]), "cobol")
    tarballs = None
    if "--tarballs" in sys.argv:
        tarballs = os.path.abspath(sys.argv[sys.argv.index("--tarballs") + 1])
    check_tools()
    sources = fetch(work, tarballs)
    gmp_src, cob_src = sources["gmp"], sources["gnucobol"]
    patch_call(cob_src)
    patch_fileio(cob_src)
    patch_tree(cob_src)

    # 1. The cross build (configure checks, generated GMP tables, the commands).
    gmp_gcc = os.path.join(work, "gmp-gcc")
    if not os.path.exists(os.path.join(gmp_gcc, ".libs", "libgmp.a")):
        os.makedirs(gmp_gcc, exist_ok=True)
        run([os.path.join(gmp_src, "configure"), f"--host={CROSS}", f"CC={CROSS_CC}",
             "--disable-assembly", "--enable-alloca=malloc-notreentrant", "ABI=mode64",
             "--disable-shared"], gmp_gcc, os.path.join(gmp_gcc, "configure.log"))
        run(["make", "-j8", "V=1"], gmp_gcc, os.path.join(gmp_gcc, "make.log"))
    cob_gcc = os.path.join(work, "gnucobol-gcc")
    if not os.path.exists(os.path.join(cob_gcc, "cobc", "cobc")):
        os.makedirs(cob_gcc, exist_ok=True)
        run([os.path.join(cob_src, "configure"), f"--host={CROSS}", "--build=x86_64-linux-gnu",
             f"CC={CROSS_CC}", f"CPPFLAGS=-I{gmp_gcc}", f"LDFLAGS=-L{gmp_gcc}/.libs",
             "--disable-nls", "--without-db", "--without-curses", "--without-xml2",
             "--without-json", "--with-dl", "--disable-shared", "--enable-static"],
            cob_gcc, os.path.join(cob_gcc, "configure.log"))
        run("make -j8 V=1 -C lib && make -j8 V=1 -C libcob && make -j8 V=1 -C cobc",
            cob_gcc, os.path.join(cob_gcc, "make.log"))

    # 2. The same files compiled by occ, with config.h edited for Open400i.
    gmp_occ, cob_occ = os.path.join(work, "gmp-occ"), os.path.join(work, "gnucobol-occ")
    for d in (gmp_occ, cob_occ):
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(os.path.join(d, "config"))
    patch_gmp_config(os.path.join(gmp_gcc, "config.h"), os.path.join(gmp_occ, "config", "config.h"))
    patch_cobol_config(os.path.join(cob_gcc, "config.h"), os.path.join(cob_occ, "config", "config.h"))
    print("  occ: compiling GMP")
    gmp_objects = replay(occ, gmp_gcc, gmp_occ, os.path.join(gmp_occ, "config"))
    print("  occ: compiling GnuCOBOL")
    cob_objects = replay(occ, cob_gcc, cob_occ, os.path.join(cob_occ, "config"))

    # 3. Libraries and cobc.
    out = os.path.join(work, "out")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "cobol"))
    all_gmp = os.path.join(gmp_occ, "libgmp-all.a")
    subprocess.run([occ, "-a", "-o", all_gmp] + sorted(o for v in gmp_objects.values() for o in v), check=True)
    # Open400i's additions to libcob (CALL of programs, record files),
    # compiled like call.c.
    call_job = [j for j in compile_commands(cob_gcc) if j[2].endswith("call.c")][0]
    for source in ("open400i_call.c", "open400i_fileio.c", "open400i_sql.c", "open400i_screen.c"):
        bridge = os.path.join(cob_occ, source[:-2] + ".o")
        r = subprocess.run([occ, "-c", "-o", bridge, "-I" + os.path.join(cob_occ, "config")] + call_job[1]
                           + ["-I" + cob_src, "-I" + os.path.join(cob_src, "libcob"), os.path.join(HERE, source)],
                           cwd=call_job[0], capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"build_cobol: occ failed on {source}:\n{r.stderr or r.stdout}")
        cob_objects["libcob"].append(bridge)
    libcob_objects = sorted(cob_objects["libcob"])
    libcob = os.path.join(out, "cobol", "libcob.a")
    subprocess.run([occ, "-a", "-o", libcob] + libcob_objects, check=True)
    support = os.path.join(cob_occ, "libsupport.a")
    subprocess.run([occ, "-a", "-o", support] + sorted(cob_objects.get("lib", [])), check=True)
    cobc = os.path.join(out, "COBC.PGM")
    subprocess.run([occ, "-o", cobc] + sorted(cob_objects["cobc"]) + [libcob, support, all_gmp], check=True)
    # The GMP members that libcob (all of it) needs: occ -t lists them.
    probe = os.path.join(cob_occ, "probe.c")
    open(probe, "w").write("int main(void) { return 0; }\n")
    trace = subprocess.run([occ, "-t", "-o", os.path.join(cob_occ, "probe.elf"), probe]
                           + libcob_objects + [all_gmp], check=True, capture_output=True, text=True).stdout
    needed = re.findall(r"^occ: member .*?\((.*)\)$", trace, re.M)
    subprocess.run([occ, "-a", "-o", os.path.join(out, "cobol", "libgmp.a")] + needed, check=True)

    # Headers, the default configuration and the list file for occ.
    files = {"COBC.PGM": cobc, "cobol/libcob.a": libcob,
             "cobol/libgmp.a": os.path.join(out, "cobol", "libgmp.a")}
    headers = {"gmp.h": os.path.join(gmp_gcc, "gmp.h"), "libcob.h": os.path.join(cob_src, "libcob.h")}
    for name in ("common.h", "version.h", "exception.def", "exception-io.def",
                 "statement.def", "system.def"):
        headers["libcob/" + name] = os.path.join(cob_src, "libcob", name)
    for name, path in headers.items():
        target = os.path.join(out, "cobol", "include", name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(path, target)
        files["cobol/include/" + name] = target
    os.makedirs(os.path.join(out, "cobol", "config"))
    conf = os.path.join(out, "cobol", "config", "default.conf")
    shutil.copyfile(os.path.join(cob_src, "config", "default.conf"), conf)
    files["cobol/config/default.conf"] = conf
    # The license texts of GnuCOBOL and GMP go with the build (see
    # THIRD_PARTY_NOTICES.md); they are not copied to the disk.
    licenses = os.path.join(out, "cobol", "licenses")
    os.makedirs(licenses, exist_ok=True)
    for package, names in (("gnucobol-3.2", ("COPYING", "COPYING.LESSER", "COPYING.DOC")),
                           ("gmp-6.3.0", ("COPYING", "COPYING.LESSERv3", "COPYINGv2", "COPYINGv3"))):
        for name in names:
            shutil.copyfile(os.path.join(work, "src", package, name),
                            os.path.join(licenses, f"{package}-{name}"))
    lst = os.path.join(out, "cobol", "cobol.lst")
    open(lst, "w").write("-Icobol/include\ncobol/libcob.a cobol/libgmp.a\n")
    files["cobol/cobol.lst"] = lst
    with open(os.path.join(out, "files.txt"), "w") as listing:
        for name, path in files.items():
            listing.write(f"{name}={path}\n")
    print(f"  GnuCOBOL for Open400i: {len(files)} stream files in {out} "
          f"(cobc {os.path.getsize(cobc)} bytes, {len(needed)} GMP members for libcob)")


if __name__ == "__main__":
    main()
