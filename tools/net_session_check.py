#!/usr/bin/env python3
"""Signs on to Open400i over the network and runs commands there.

Starts QEMU with its serial console on a pseudo-terminal (only logged,
never typed on), waits for the first "Profile: " prompt there, then
connects to the guest's remote console (TCP port 23 through a QEMU host
forward) and answers prompts on that connection the way
qemu_console_check.py does on the serial console. The token <RECONNECT>
closes the connection and opens a new one. The run ends when "Boot halted
by selection" arrives over TCP.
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
parser.add_argument("--log", required=True, type=Path, help="what came over TCP")
parser.add_argument("--serial-log", required=True, type=Path)
parser.add_argument("--port", required=True, type=int)
parser.add_argument("--timeout", type=float, default=120.0)
parser.add_argument("--choices", required=True)
parser.add_argument("--separator", default=",")
parser.add_argument("command", nargs=argparse.REMAINDER)
args = parser.parse_args()
command = args.command[1:] if args.command[:1] == ["--"] else args.command
choices = args.choices.split(args.separator)
PROMPTS = (b"Open400i> ", b"Profile: ", b"Set password (4-64 chars): ",
           b"Confirm password: ", b"Password: ", b"Reply: ")
BANNER = b"Remote console connected from "
DONE = b"Boot halted by selection"

master_fd, slave_fd = pty.openpty()
tty.setraw(slave_fd, when=termios.TCSANOW)
process = subprocess.Popen(command, stdin=slave_fd, stdout=slave_fd, stderr=slave_fd,
                           close_fds=True)
os.close(slave_fd)
serial = bytearray()
received = bytearray()
deadline = time.monotonic() + args.timeout
connection = None
sent = 0
credits = 0      # prompts we may answer: each banner stands for the prompt before it
banners = 0
completed = False


def connect() -> socket.socket:
    while time.monotonic() < deadline:
        try:
            return socket.create_connection(("127.0.0.1", args.port), timeout=2)
        except OSError:
            time.sleep(0.5)
    raise SystemExit("could not connect to the remote console")


def second_connection_refused() -> bool:
    """A second connection while one is open must be turned away."""
    try:
        other = socket.create_connection(("127.0.0.1", args.port), timeout=3)
        other.settimeout(3)
        data = other.recv(100)
        other.close()
        return data == b""
    except socket.timeout:
        return False  # still open: not turned away
    except OSError:  # reset
        return True


second_refused = None
try:
    with args.log.open("wb") as log, args.serial_log.open("wb") as serial_log:
        while time.monotonic() < deadline and process.poll() is None:
            sockets = [master_fd] + ([connection] if connection else [])
            ready, _, _ = select.select(sockets, [], [], 0.25)
            if master_fd in ready:
                try:
                    chunk = os.read(master_fd, 4096)
                except OSError:
                    break
                serial.extend(chunk)
                serial_log.write(chunk)
                serial_log.flush()
            if connection is None and b"Profile: " in serial:
                connection = connect()
                connection.setblocking(False)
                continue
            if connection is not None and connection in ready:
                try:
                    chunk = connection.recv(4096)
                except BlockingIOError:
                    chunk = b""
                if chunk:
                    received.extend(chunk)
                    log.write(chunk)
                    log.flush()
            if connection is None:
                continue
            if DONE in received:
                completed = True
                break
            if received.count(BANNER) > banners:
                banners += 1
                credits += 1
                if banners == 1:
                    second_refused = second_connection_refused()
            prompts = sum(received.count(p) for p in PROMPTS) + credits
            if sent < len(choices) and prompts > sent:
                choice = choices[sent]
                sent += 1
                if choice == "<RECONNECT>":
                    connection.close()
                    time.sleep(0.5)
                    connection = connect()
                    connection.setblocking(False)
                    # The new connection's banner stands for the prompt
                    # this token used up.
                    continue
                for character in choice + "\r\n":
                    connection.sendall(character.encode("ascii"))
                    time.sleep(0.005)
finally:
    if connection is not None:
        connection.close()
    os.close(master_fd)
    if process.poll() is None:
        process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()

if not completed:
    print(f"remote session did not finish ({sent} of {len(choices)} responses sent)",
          file=sys.stderr)
    raise SystemExit(1)
if second_refused is not True:
    print("a second connection was not turned away", file=sys.stderr)
    raise SystemExit(1)
print("Second connection turned away while the first was open")
print(f"Remote session OK: {sent} responses sent over TCP")
