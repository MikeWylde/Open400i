#!/usr/bin/env python3
"""Checks Open400i's UDP echo service (port 7) through a QEMU host forward.

Sends a datagram to 127.0.0.1:PORT every half second until the same bytes
come back or the timeout passes. Start it alongside QEMU (-nic user,
model=spapr-vlan,hostfwd=udp:127.0.0.1:PORT-:7); it prints "UDP echo OK"
and exits 0 on success, or exits 1.
"""
import argparse
import socket
import sys
import time


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--timeout", type=float, default=60.0)
    parser.add_argument("--count", type=int, default=3,
                        help="distinct datagrams that must come back")
    args = parser.parse_args()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(0.5)
    deadline = time.monotonic() + args.timeout
    echoed = 0
    while echoed < args.count and time.monotonic() < deadline:
        payload = f"open400i udp echo {echoed} {'x' * (echoed * 100)}".encode()
        try:
            sock.sendto(payload, ("127.0.0.1", args.port))
            data, _ = sock.recvfrom(4096)
        except (socket.timeout, ConnectionRefusedError, ConnectionResetError):
            continue
        if data == payload:
            echoed += 1
    if echoed < args.count:
        print(f"UDP echo FAILED: {echoed} of {args.count} datagrams came back", file=sys.stderr)
        return 1
    print(f"UDP echo OK: {echoed} datagrams of {len(payload)} bytes or fewer came back")
    return 0


if __name__ == "__main__":
    sys.exit(main())
