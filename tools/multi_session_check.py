#!/usr/bin/env python3
"""Drives the main console and two separate sessions of Open400i at once.

Starts QEMU with its serial console on a pseudo-terminal (channel S) and
connects to the guest's separate sessions (TCP port 2424, through a QEMU
host forward on --port) as channels A and B. --steps lists what to do,
separated by --separator, each step one of:

  S>text   wait until channel S shows a prompt after the last line sent
           there, then type text and Enter
  A+       open channel A (a new TCP connection)
  A-       close channel A
  A?text   wait until channel A has received text since the last step on A
           that waited or typed (the text may span several reads); the
           next step on A looks from just after where the text began
  A!text   fail if channel A received text so far (checked at once)

with S, A and B in any of the places. Each channel's bytes go to
LOG-PREFIX-S.log, -A.log and -B.log. The run ends after the last step, or
fails after --timeout seconds.
"""
import argparse
import os
import pty
import select
import socket
import subprocess
import sys
import termios
import time
import tty
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--log-prefix", required=True)
parser.add_argument("--port", required=True, type=int)
parser.add_argument("--timeout", type=float, default=180.0)
parser.add_argument("--steps", required=True)
parser.add_argument("--separator", default="|")
parser.add_argument("command", nargs=argparse.REMAINDER)
args = parser.parse_args()
command = args.command[1:] if args.command[:1] == ["--"] else args.command
steps = args.steps.split(args.separator)
PROMPTS = (b"Open400i> ", b"Profile: ", b"Set password (4-64 chars): ",
           b"Confirm password: ", b"Password: ", b"Reply: ")

master_fd, slave_fd = pty.openpty()
tty.setraw(slave_fd, when=termios.TCSANOW)
process = subprocess.Popen(command, stdin=slave_fd, stdout=slave_fd, stderr=slave_fd,
                           close_fds=True)
os.close(slave_fd)
received = {"S": bytearray(), "A": bytearray(), "B": bytearray()}
mark = {"S": 0, "A": 0, "B": 0}      # where the next wait starts looking
sockets: dict = {}
deadline = time.monotonic() + args.timeout


def pump(wait: float) -> None:
    fds = [master_fd] + [s for s in sockets.values() if s is not None]
    ready, _, _ = select.select(fds, [], [], wait)
    for fd in ready:
        if fd == master_fd:
            try:
                data = os.read(master_fd, 4096)
            except OSError:
                data = b""
            received["S"] += data
            continue
        for name, sock in sockets.items():
            if sock is fd:
                try:
                    data = sock.recv(4096)
                except OSError:
                    data = b""
                if not data:
                    sock.close()
                    sockets[name] = None
                received[name] += data


def wait_for(condition, what: str) -> None:
    while not condition():
        if time.monotonic() > deadline or process.poll() is not None:
            raise SystemExit(f"timed out waiting for {what}")
        pump(0.2)


def ends_with_prompt(name: str) -> bool:
    tail = bytes(received[name][mark[name]:]).rstrip(b"\r\n")
    data = bytes(received[name][mark[name]:])
    return any(data.endswith(p) for p in PROMPTS) and len(tail) > 0


def send(name: str, text: str) -> None:
    payload = text.encode() + b"\r"
    if name == "S":
        for byte in payload:
            os.write(master_fd, bytes([byte]))
            time.sleep(0.01)
    else:
        sockets[name].sendall(payload + b"\n")
    mark[name] = len(received[name])


status = 0
try:
    wait_for(lambda: b"Profile: " in received["S"], "the main console's first prompt")
    for step in steps:
        name, action, text = step[0], step[1], step[2:]
        if name not in received or action not in "+->?!":
            raise SystemExit(f"bad step: {step!r}")
        if action == "+":
            for _ in range(40):
                try:
                    sockets[name] = socket.create_connection(("127.0.0.1", args.port), timeout=2)
                    break
                except OSError:
                    time.sleep(0.5)
            else:
                raise SystemExit(f"could not connect {name}")
            mark[name] = len(received[name])
        elif action == "-":
            if sockets.get(name) is not None:
                sockets[name].close()
            sockets[name] = None
            pump(0.5)
        elif action == ">":
            wait_for(lambda: ends_with_prompt(name), f"a prompt on {name} before {text!r}")
            send(name, text)
        elif action == "?":
            needle = text.encode()
            wait_for(lambda: needle in received[name][mark[name]:], f"{text!r} on {name}")
            # The next wait starts where the text began, so a prompt that
            # came with it still counts for the next typed line.
            mark[name] = received[name].index(needle, mark[name]) + 1
        elif action == "!":
            pump(0.5)
            if text.encode() in received[name]:
                raise SystemExit(f"{text!r} arrived on {name}")
    end = time.monotonic() + 2
    while time.monotonic() < end:
        pump(0.2)
except SystemExit as error:
    print(error, file=sys.stderr)
    status = 1
finally:
    for name, data in received.items():
        Path(f"{args.log_prefix}-{name}.log").write_bytes(bytes(data))
    process.kill()
    process.wait()
sys.exit(status)
