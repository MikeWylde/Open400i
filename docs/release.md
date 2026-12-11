# Release process

The source of every release is in the project repository,
<https://github.com/MikeWylde/Open400i>.

A release of Open400i is one source version and one archive built from it:
`build/open400i-VERSION.tar.gz`. It holds:

| File | What it is |
|---|---|
| `open400i.elf` | The kernel. QEMU loads it with `-kernel`. |
| `open400i-disk.img` | A fresh 256 MiB data disk with the sample program catalog. It has no profiles or objects yet: on first boot `STUDENT`, `GUEST` and `SECADM` set their passwords. |
| `run.sh` | Starts QEMU with the [supported settings](qemu-settings.md). It forwards the remote console to 127.0.0.1:2323 and 5250 sessions to 127.0.0.1:5250. |
| `README.md`, `docs/` | The README (introduction, install, getting started, uninstall), the developer guide, the plan, this page, QEMU settings, differences from IBM i, the security review, the MI ABI, the script language and the storage formats. |
| `SHA256SUMS` | The SHA-256 of every other file. |

## Version numbers

`VERSION` holds the version, `MAJOR.MINOR.PATCH`. While the major number is
0, the minor number follows the plan's milestones: 0.6 is the first release
with the M5 database and networking work and the M6 5250 sessions; 0.8
adds the compilers inside Open400i (C, COBOL, RPG, embedded SQL), keyed
record files and the M6 usability work up to screens for programs (there
was no 0.7). The patch number counts fixes and smaller additions to that
state: 0.8.3 (2026-12-11) gathers the work after 0.8.0.

The kernel prints the version on its first line
(`Open400i 0.8.3 booted on QEMU pseries`). That text is in
`include/open400i.h` (`OPEN400I_VERSION`) and in the boot line in
`kernel/kernel.c`, written as packed words. `make release` refuses to run
when `VERSION` and `OPEN400I_VERSION` differ. `make check-boot` checks the
boot line against `VERSION`.

## Steps

1. Update `VERSION`, `OPEN400I_VERSION` and the boot-line words in
   `kernel/kernel.c`, then the version in the developer guide's expected boot lines.
2. Record what changed in the documentation on the website and in `docs/plan.md` (milestone
   progress). Record any new on-disk format in `docs/storage-formats.md`,
   and add migration notes if an older kernel can no longer read the disk.
3. Run the whole check list in the developer guide ("Build checks") and the host
   model tests. Every check must pass. Keep the logs.
4. Run `make check-reproducible`. It builds the release twice, from two
   copies of the source in directories with different names, and compares
   the archives byte for byte.
5. Run `make release`. It prints the archive's SHA-256. Write that hash
   next to the version wherever the archive is published.
6. Tag the source with the version (`git tag v0.8.3`) when it is kept in
   git.

The archive also holds `LICENSE` (MIT) and `THIRD_PARTY_NOTICES.md`. It
contains no third-party code; a disk made with `make cobol` does (GnuCOBOL
and GMP, under GNU licenses) and must be shared with their license texts
and sources, as the notices explain.

## Why the archive is reproducible

- The compiler is told not to record the source directory
  (`-ffile-prefix-map`), so the debug information is the same wherever the
  tree is built.
- The kernel has no build date or host name in it.
- `tools/seed_qemu_disk.py` writes the same disk bytes for the same
  programs. Salts and other random values are created by the guest when
  passwords are set, not when the disk is made.
- The archive's files are sorted by name, with fixed times (1970-01-01),
  owner 0, group 0 and modes, and gzip records no name or time.

The same cross-compiler and Python version are needed to get the same
bytes. The release was checked with the toolchain in
[QEMU settings](qemu-settings.md) ("Tested host").

## Upgrading a disk

A new kernel reads the disks of older kernels and upgrades their formats in
place on first use (the documentation on the website and `docs/storage-formats.md` list each
upgrade, for example "Profile table upgraded to format 4"). An upgraded disk
cannot go back to the older kernel. Before upgrading:

1. Save the objects with `tools/object_backup.py save DISK.img backup.json`
   (website documentation, "Backing up and restoring objects"), or copy the disk image
   while QEMU is stopped.
2. Boot the new kernel on the disk and sign on once.
3. If something is wrong, restore the copy of the image (or restore the
   backup into a fresh disk) and go back to the old kernel.
