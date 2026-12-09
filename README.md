# Open400i

Open400i is an original, open-source learning operating system inspired by
the AS/400 and IBM i: objects and libraries, user profiles, jobs, record
files and SQL, 5250 screens, and C, COBOL and RPG compilers that run inside
it. It runs on QEMU's PowerPC `pseries` machine. It is an independent
project, not IBM software, and makes no claim of compatibility.

**All other information, including the documentation, is on the website:
<https://open400i.github.io/>.**

Source: <https://github.com/MikeWylde/Open400i>

## Install

Open400i needs QEMU's PowerPC system emulator. On Ubuntu or Debian:

```bash
sudo apt update
sudo apt install qemu-system-ppc
```

**From a release archive** (`open400i-VERSION.tar.gz`, made by
`make release`): check it and unpack it.

```bash
sha256sum open400i-0.8.0.tar.gz   # compare with the published checksum
tar xzf open400i-0.8.0.tar.gz
cd open400i-0.8.0
sha256sum -c SHA256SUMS
```

**From source**, which also needs GNU Make and the PPC64 cross compiler:

```bash
sudo apt install build-essential make m4 gcc-powerpc64-linux-gnu \
  binutils-powerpc64-linux-gnu qemu-system-ppc
git clone https://github.com/MikeWylde/Open400i.git
cd Open400i
make check-toolchain
make
```

## Getting started

1. Start Open400i: `./run.sh` in a release folder, or `make run` in a
   source tree. QEMU starts in the terminal with a text console; the
   firmware and the kernel's checks take a little while.
2. Sign on: type a profile name, `STUDENT`, `GUEST` or `SECADM` (the
   security administrator) on a new disk, or its number from the list, and
   press Enter. The first time, choose a password for that profile; later
   you sign in with it.
3. Type commands at the `Open400i>` prompt. `HELP` lists them, and `MENU`
   opens the main menu (programs, objects, jobs, messages, About, Support).
   A few to try:

```text
CRTLIB DEMO
CRTPF DEMO/STOCK FIELDS(ITEM:A6 QTY:S4) KEYFLD(ITEM)
WRKOBJ
DSPSYSSTS
SIGNOFF
```

4. To try the compilers (C, COBOL, RPG and embedded SQL) in a source
   tree, run `make cobol rpg sql` once (it downloads GnuCOBOL and GMP and
   needs the source-install packages above, including `m4`),
   then `make run-languages`. That disk has the compilers and examples;
   sign on and type `DSPSTMF try.txt` for what to type next.
5. For a 5250 terminal, start the release's `run.sh` (it forwards port
   5250) and connect an emulator such as tn5250 to `127.0.0.1:5250`. In a
   source tree, see the website for the QEMU network options.
6. To leave QEMU, press **Ctrl-A**, release the keys, then press **X**. Your
   objects, files and programs stay on the disk image for the next start.

Building, the automated checks and how Open400i is put together are in the
[developer guide](docs/developer-guide.md).

## Uninstall

Open400i installs nothing outside its own folder. Its data, including your
objects, files and programs, is in the disk image (`open400i-disk.img` in a
release folder, `build/open400i-data.img` in a source tree), so keep a copy
of that file if you want your work.

1. Stop QEMU (**Ctrl-A**, then **X**).
2. Delete the folder: the unpacked release folder, or the cloned `Open400i`
   folder (or only its build output, with `make clean`).
3. If nothing else needs them, remove the packages installed above:

```bash
sudo apt remove qemu-system-ppc
sudo apt remove gcc-powerpc64-linux-gnu binutils-powerpc64-linux-gnu   # source installs only
```

## License

Open400i's own code is under the [MIT License](LICENSE), copyright (c) 2026
Mihai-Nicolae Popescu. Third-party tools and the GnuCOBOL and GMP builds
that `make cobol` downloads keep their own licenses; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
