"""config.h edits for building GMP and GnuCOBOL with occ for Open400i.

configure ran against the powerpc64-linux-gnu cross compiler and glibc, so
its config.h promises things Open400i does not have (alloca, mmap, signals,
processes, locales, computed goto). These functions turn those off and point
GnuCOBOL at occ and at stream-file paths (cobol/config, cobol/copy).
"""
import re

GMP_OFF = """ALARM ALLOCA ALLOCA_H CLOCK CLOCK_GETTIME DLFCN_H FCNTL_H GETPAGESIZE
GETRUSAGE GETTIMEOFDAY HIDDEN_ALIAS LANGINFO_H LOCALECONV LOCALE_H MEMORY_H
MMAP MPROTECT NL_LANGINFO NL_TYPES_H OBSTACK_VPRINTF POPEN QUAD_T RAISE
SIGACTION SIGALTSTACK SIGSTACK STACK_T STRINGS_H SYSCONF TIMES UNISTD_H
ATTRIBUTE_MODE""".split()

COBOL_OFF = """COB_COMPUTED_GOTO HAVE_CANONICALIZE_FILE_NAME HAVE_FDATASYNC
HAVE_DECL_FDATASYNC HAVE_FLOCKFILE HAVE_FMEMOPEN HAVE_DECL_FMEMOPEN
HAVE_LANGINFO_CODESET HAVE_NANO_SLEEP HAVE_POPEN HAVE_READLINK HAVE_REALPATH
HAVE_SIGACTION HAVE_TIMEZONE HAVE_ATTRIBUTE_CONSTRUCTOR HAVE_FCNTL
HAVE_ATTRIBUTE_PURE HAVE_MEMORY_H""".split()

COBOL_VALUES = {
    "COB_CC": '"occ"', "COB_CFLAGS": '""', "COB_LDFLAGS": '""',
    "COB_LIBS": '"cobol/libcob.a cobol/libgmp.a"',
    "COB_CONFIG_DIR": '"cobol/config"', "COB_COPY_DIR": '"cobol/copy"',
    "COB_LIBRARY_PATH": '"."', "COB_DEBUG_FLAGS": '""', "COB_EXPORT_DYN": '""',
    "COB_PIC_FLAGS": '""', "COB_SHARED_OPT": '""', "COB_STRIP_CMD": '""',
    "COB_BLD_CC": '"occ"', "COB_BLD_CFLAGS": '""', "COB_BLD_CPPFLAGS": '""',
    "COB_BLD_LD": '"occ"', "COB_BLD_LDFLAGS": '""', "COB_KEYWORD_INLINE": "",
}


def _off(text, name):
    text, count = re.subn(rf"^#define {name} .*$", f"/* #undef {name} (Open400i) */", text, flags=re.M)
    return text, count


def patch_gmp_config(source, target):
    text = open(source).read()
    for name in GMP_OFF:
        text, _ = _off(text, "HAVE_" + name)
    text = re.sub(r"^#define (HAVE_SYS_\w+) 1$", r"/* #undef \1 (Open400i) */", text, flags=re.M)
    text = text.replace("#define TIME_WITH_SYS_TIME 1", "/* TIME_WITH_SYS_TIME (Open400i) */")
    open(target, "w").write(text)


def patch_cobol_config(source, target):
    text = open(source).read()
    for name in COBOL_OFF:
        text, count = _off(text, name)
        if count != 1:
            raise SystemExit(f"config_open400i: {name} not found in {source}")
    for name, value in COBOL_VALUES.items():
        text, count = re.subn(rf"^#define {name} .*$", f"#define {name} {value}", text, flags=re.M)
        if count != 1:
            raise SystemExit(f"config_open400i: {name} not found in {source}")
    open(target, "w").write(text)
