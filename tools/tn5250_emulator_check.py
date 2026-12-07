#!/usr/bin/env python3
"""Signs on to Open400i with a real 5250 emulator (the tn5250 program).

Starts QEMU (serial console on a pseudo-terminal, logged), then runs
`tn5250 127.0.0.1:PORT` on a second pseudo-terminal sized 80 x 26. Each
step is "text to wait for in the emulator's screen => keys to type"; the
emulator's screen output is reduced to plain text (escape sequences
removed) for the waiting. The run ends when "Boot halted by selection"
appears on the serial console.
"""
import argparse
import fcntl
import os
import pty
import re
import select
import shutil
import struct
import subprocess
import sys
import termios
import time
import tty
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--log", required=True, type=Path, help="the emulator's output")
parser.add_argument("--serial-log", required=True, type=Path)
parser.add_argument("--port", required=True, type=int)
parser.add_argument("--trace", default="", help="tn5250 trace file")
parser.add_argument("--timeout", type=float, default=150.0)
parser.add_argument("--steps", required=True,
                    help="'wait=>keys' pairs separated by |; \\r is Enter")
parser.add_argument("command", nargs=argparse.REMAINDER)
args = parser.parse_args()
command = args.command[1:] if args.command[:1] == ["--"] else args.command
steps = [step.split("=>", 1) for step in args.steps.split("|")]
emulator = shutil.which("tn5250")
if emulator is None:
    print("tn5250 is not installed; skipping the emulator check")
    raise SystemExit(0)


def spawn(argv, rows, cols, env=None):
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    tty.setraw(slave, when=termios.TCSANOW)
    proc = subprocess.Popen(argv, stdin=slave, stdout=slave, stderr=slave, close_fds=True,
                            env=env, start_new_session=True)
    os.close(slave)
    return proc, master


def plain(data: bytes) -> str:
    text = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]|\x1b[()][A-Za-z0-9]|\x1b[=>78DEHM]", b" ", data)
    return text.decode("latin-1")


qemu, qemu_fd = spawn(command, 24, 80)
serial = bytearray()
screen = bytearray()
deadline = time.monotonic() + args.timeout
tn = None
tn_fd = None
step = 0
seen_from = 0
completed = False
try:
    with args.log.open("wb") as log, args.serial_log.open("wb") as serial_log:
        while time.monotonic() < deadline and qemu.poll() is None:
            fds = [qemu_fd] + ([tn_fd] if tn_fd is not None else [])
            ready, _, _ = select.select(fds, [], [], 0.25)
            if qemu_fd in ready:
                try:
                    chunk = os.read(qemu_fd, 4096)
                except OSError:
                    break
                serial.extend(chunk)
                serial_log.write(chunk)
                serial_log.flush()
            if b"Boot halted by selection" in serial:
                completed = True
                break
            if tn is None and b"Profile: " in serial:
                env = dict(os.environ, TERM="xterm", LINES="26", COLUMNS="80")
                argv = [emulator] + ([f"trace={args.trace}"] if args.trace else []) + [f"127.0.0.1:{args.port}"]
                tn, tn_fd = spawn(argv, 26, 80, env)
                continue
            if tn_fd is not None and tn_fd in ready:
                try:
                    chunk = os.read(tn_fd, 65536)
                except OSError:
                    chunk = b""
                screen.extend(chunk)
                log.write(chunk)
                log.flush()
            if tn_fd is not None and step < len(steps):
                wait, keys = steps[step]
                if wait in plain(bytes(screen[seen_from:])):
                    time.sleep(0.3)
                    seen_from = len(screen)
                    for key in keys.replace("\\r", "\r"):
                        os.write(tn_fd, key.encode("latin-1"))
                        time.sleep(0.02)
                    step += 1
finally:
    for proc, fd in ((tn, tn_fd), (qemu, qemu_fd)):
        if proc is None:
            continue
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        os.close(fd)

if not completed:
    print(f"tn5250 session did not finish ({step} of {len(steps)} steps)", file=sys.stderr)
    raise SystemExit(1)
print(f"tn5250 session OK: {step} steps")
