#!/usr/bin/env python3
"""Drive Open400i's SQL service (TCP port 4400 in the guest) from the host.

Actions are separated by '|'. Each names a connection (one letter) and
what to do on it:

  A>text    send a line on connection A (opened, and its greeting read, on
            first use) and print what comes back: after a profile name up
            to "Password: ", after the password up to the sign-on answer,
            after a statement up to its "OK." or "FAILED OPNnnnn." line
  A!close   close connection A from this side
  A?open    open connection A and print whether the guest accepted it
  =seconds  wait (fractions allowed)

Everything received is printed with the connection's letter ("A< ...").
"""

import argparse
import socket
import sys
import time

parser = argparse.ArgumentParser()
parser.add_argument("--port", type=int, required=True)
parser.add_argument("--timeout", type=float, default=20.0)
parser.add_argument("actions")
args = parser.parse_args()

connections = {}
pending = {}


def show(letter, text):
    for line in text.replace("\r", "").split("\n"):
        if line:
            print(f"{letter}< {line}", flush=True)


def read_until(letter, done):
    sock = connections[letter]
    deadline = time.monotonic() + args.timeout
    data = pending.get(letter, "")
    while not done(data):
        if time.monotonic() > deadline:
            show(letter, data)
            print(f"{letter}: timed out", flush=True)
            raise SystemExit(1)
        sock.settimeout(0.5)
        try:
            chunk = sock.recv(4096)
        except socket.timeout:
            continue
        if not chunk:
            show(letter, data)
            print(f"{letter}: closed by the guest", flush=True)
            pending[letter] = ""
            return False
        data += chunk.decode("latin-1")
    pending[letter] = ""
    show(letter, data)
    return True


def open_connection(letter):
    sock = socket.create_connection(("127.0.0.1", args.port), timeout=args.timeout)
    connections[letter] = sock
    # QEMU's user network accepts the host side first: a connection the
    # guest turns away closes before its greeting.
    if not read_until(letter, lambda d: d.endswith("Profile: ")):
        raise OSError("turned away")


stage = {}
for action in args.actions.split("|"):
    if action.startswith("="):
        time.sleep(float(action[1:]))
        continue
    letter, kind, text = action[0], action[1], action[2:]
    if kind == "?":
        try:
            open_connection(letter)
            print(f"{letter}: accepted", flush=True)
        except (OSError, SystemExit):
            print(f"{letter}: refused", flush=True)
            connections.pop(letter, None)
        stage[letter] = 0
        continue
    if kind == "!":
        connections.pop(letter).close()
        print(f"{letter}: closed", flush=True)
        continue
    if letter not in connections:
        open_connection(letter)
        stage[letter] = 0
    connections[letter].sendall(text.encode("latin-1") + b"\r\n")
    if stage[letter] == 0:
        read_until(letter, lambda d: d.endswith("Password: "))
    elif stage[letter] == 1:
        read_until(letter, lambda d: "QUIT ends." in d or "failed" in d or "expired" in d)
    else:
        def finished(d):
            lines = d.replace("\r", "").split("\n")
            return any(l == "OK." or l.startswith("FAILED OPN") or l == "Bye." for l in lines)
        read_until(letter, finished)
    stage[letter] += 1
sys.exit(0)
