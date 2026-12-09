#!/usr/bin/env python3
"""A small 5250 emulator for testing Open400i's 5250 sessions.

Starts QEMU with its serial console on a pseudo-terminal (only logged),
waits for the first "Profile: " prompt there, connects to the guest's TCP
port 5250 through a QEMU host forward, negotiates Telnet 5250 (terminal
type IBM-3179-2, binary, end of record) and then answers every screen that
asks for input (Read MDT Fields) with the next response:

  text            typed into the field holding the cursor, then Enter
  a<TAB>b<TAB>c   typed into the screen's input fields in order, then Enter
                  (an empty part leaves that field unchanged)
  <ENTER> <F1> <F3> <F4> <F9> <F5> <F6> <F7> <F8> <F11> <F12> <PAGEDOWN>   that key alone
  text<F4>        typed into the field holding the cursor, then F4 (text<F1>: F1)

Each screen is written to the log as 24 lines (27 after a Clear Unit
Alternate, with --terminal-type IBM-3477-FC) between "--- screen N ---"
markers. The run ends when "Boot halted by selection" appears on the
serial console. --picture TEXT=FILE.png also draws the first screen that
shows TEXT, in the colors of a 5250 color display (needs Pillow).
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
parser.add_argument("--log", required=True, type=Path)
parser.add_argument("--serial-log", required=True, type=Path)
parser.add_argument("--port", required=True, type=int)
parser.add_argument("--timeout", type=float, default=150.0)
parser.add_argument("--choices", required=True)
parser.add_argument("--separator", default="|")
parser.add_argument("--picture", action="append", default=[])
parser.add_argument("--terminal-type", default="IBM-3179-2")
parser.add_argument("command", nargs=argparse.REMAINDER)
args = parser.parse_args()
command = args.command[1:] if args.command[:1] == ["--"] else args.command
choices = args.choices.split(args.separator)

IAC, DONT, DO, WONT, WILL, SB, SE, EOR = 255, 254, 253, 252, 251, 250, 240, 239
AIDS = {"<ENTER>": 0xF1, "<F1>": 0x31, "<F3>": 0x33, "<F9>": 0x39, "<F4>": 0x34, "<F5>": 0x35, "<F6>": 0x36, "<F11>": 0x3B, "<F7>": 0x37, "<F8>": 0x38, "<F12>": 0x3C,
        "<PAGEDOWN>": 0xF5, "<PAGEUP>": 0xF4}


def ebcdic(text: str) -> bytes:
    return text.encode("cp037")


def ascii_of(data: bytes) -> str:
    return data.decode("cp037")


class Screen:
    def __init__(self):
        self.clear()

    def clear(self, rows=24, cols=80):
        self.rows, self.cols = rows, cols
        self.chars = [[" "] * cols for _ in range(rows)]
        self.attrs = [[0x20] * cols for _ in range(rows)]
        self.attr = 0x20
        self.fields = []   # (row, col, length, attribute) from 1
        self.cursor = (1, 1)
        self.message_light = False

    def put(self, pos, ch, attribute=False):
        if 0 <= pos < self.rows * self.cols:
            self.chars[pos // self.cols][pos % self.cols] = ch
            # An attribute's own position shows as a plain blank.
            self.attrs[pos // self.cols][pos % self.cols] = 0x20 if attribute else self.attr

    def text(self):
        return "\n".join("".join(row).rstrip() for row in self.chars)

    def field_text(self, field):
        row, col, length, _ = field
        start = (row - 1) * self.cols + col - 1
        return "".join(self.chars[(start + i) // self.cols][(start + i) % self.cols]
                       for i in range(length))


def write_to_display(screen: Screen, data: bytes, i: int) -> int:
    if data[i + 1] & 0x01:  # CC2: message-waiting light on / off
        screen.message_light = True
    elif data[i + 1] & 0x02:
        screen.message_light = False
    i += 2  # CC1, CC2
    pos = 0
    while i < len(data):
        b = data[i]
        if b == 0x04:       # escape: next command
            return i
        if b == 0x11:       # SBA
            pos = (data[i + 1] - 1) * screen.cols + data[i + 2] - 1
            i += 3
        elif b == 0x13:     # IC
            screen.cursor = (data[i + 1], data[i + 2])
            i += 3
        elif b == 0x1D:     # SF
            ffw0 = data[i + 1]
            j = i + 2
            if ffw0 & 0xC0 == 0x40:
                j += 1      # FFW1
                attribute = data[j]
                j += 1
            else:
                attribute = ffw0
            length = data[j] << 8 | data[j + 1]
            j += 2
            screen.put(pos, " ", True)
            pos += 1
            if ffw0 & 0xC0 == 0x40:
                screen.fields.append(((pos // screen.cols) + 1, (pos % screen.cols) + 1, length, attribute))
            screen.attr = attribute
            i = j
        elif 0x20 <= b <= 0x3F:  # attribute byte
            screen.attr = b
            screen.put(pos, " ", True)
            pos += 1
            i += 1
        elif b == 0x00:
            screen.put(pos, " ")
            pos += 1
            i += 1
        else:
            screen.put(pos, ascii_of(bytes([b])))
            pos += 1
            i += 1
    return i


COLORS = {0x20: (64, 255, 64), 0x22: (255, 255, 255), 0x28: (255, 64, 64),
          0x30: (64, 224, 224), 0x32: (255, 255, 64), 0x38: (255, 96, 224),
          0x3A: (96, 128, 255)}


def draw(screen: Screen, path: str):
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 26)
    cw, ch = 16, 34
    image = Image.new("RGB", (screen.cols * cw + 32, screen.rows * ch + 32), (0, 0, 0))
    pen = ImageDraw.Draw(image)
    for r in range(screen.rows):
        for c in range(screen.cols):
            a = screen.attrs[r][c]
            if a in (0x27, 0x2F, 0x37, 0x3F):
                continue
            key = a & 0x3A
            color = COLORS.get(0x28 if key == 0x2A else key, COLORS[0x20])
            x, y = 16 + c * cw, 16 + r * ch
            reverse = a & 0x01
            if reverse:
                pen.rectangle([x, y, x + cw - 1, y + ch - 1], fill=color)
            text = screen.chars[r][c]
            if text != " ":
                pen.text((x, y + 2), text, font=font, fill=(0, 0, 0) if reverse else color)
            if a & 0x04 and not reverse:
                pen.line([x, y + ch - 3, x + cw - 1, y + ch - 3], fill=color, width=2)
    image.save(path)


def parse_record(screen: Screen, record: bytes) -> bool:
    """Applies a server record; True if it asks for input."""
    assert record[2:4] == b"\x12\xa0", record[:10].hex()
    data = record[6 + record[6]:]
    i = 0
    wants_input = False
    while i < len(data):
        if data[i] != 0x04:
            i += 1
            continue
        cmd = data[i + 1]
        i += 2
        if cmd == 0x40:
            screen.clear()
        elif cmd == 0x20:
            screen.clear(27 if data[i] == 0x00 else 24, 132 if data[i] == 0x00 else 80)
            i += 1
        elif cmd == 0x11:
            i = write_to_display(screen, data, i)
        elif cmd in (0x52, 0x42):
            wants_input = True
            i += 2
    return wants_input


def answer(screen: Screen, choice: str) -> bytes:
    if choice in AIDS:
        body = bytes([screen.cursor[0], screen.cursor[1], AIDS[choice]])
        return body
    aid = 0xF1
    if choice.endswith("<F4>"):  # text<F4>: the text, then F4 instead of Enter
        choice, aid = choice[:-4], AIDS["<F4>"]
    elif choice.endswith("<F1>"):  # text<F1>: the text, then F1 (help)
        choice, aid = choice[:-4], AIDS["<F1>"]
    parts = choice.split("<TAB>")
    if len(parts) == 1:
        target = [f for f in screen.fields if (f[0], f[1]) <= screen.cursor] or screen.fields
        index = screen.fields.index(target[-1])
        values = {index: parts[0]}
    else:
        values = {n: p for n, p in enumerate(parts) if p != ""}
    body = bytearray([screen.cursor[0], screen.cursor[1], aid])
    for n, value in sorted(values.items()):
        row, col, length, _ = screen.fields[n]
        body += bytes([0x11, row, col]) + ebcdic(value[:length])
    return bytes(body)


def frame(body: bytes) -> bytes:
    length = 10 + len(body)
    record = bytes([length >> 8, length & 0xFF, 0x12, 0xA0, 0, 0, 4, 0, 0, 3]) + body
    return record.replace(b"\xff", b"\xff\xff") + bytes([IAC, EOR])


master_fd, slave_fd = pty.openpty()
tty.setraw(slave_fd, when=termios.TCSANOW)
process = subprocess.Popen(command, stdin=slave_fd, stdout=slave_fd, stderr=slave_fd,
                           close_fds=True)
os.close(slave_fd)
serial = bytearray()
deadline = time.monotonic() + args.timeout
connection = None
screen = Screen()
pending = bytearray()
record = bytearray()
sent = 0
screens = 0
terminal_type_sent = False
completed = False


def handle_telnet(log):
    """Consumes pending bytes; returns complete records."""
    global terminal_type_sent
    records = []
    i = 0
    while i < len(pending):
        b = pending[i]
        if b != IAC:
            record.append(b)
            i += 1
            continue
        if i + 1 >= len(pending):
            break
        c = pending[i + 1]
        if c == IAC:
            record.append(IAC)
            i += 2
        elif c == EOR:
            records.append(bytes(record))
            record.clear()
            i += 2
        elif c in (DO, DONT, WILL, WONT):
            if i + 2 >= len(pending):
                break
            opt = pending[i + 2]
            if c == DO:
                connection.sendall(bytes([IAC, WILL if opt in (0, 24, 25) else WONT, opt]))
            elif c == WILL:
                connection.sendall(bytes([IAC, DO if opt in (0, 25) else DONT, opt]))
            i += 3
        elif c == SB:
            end = pending.find(bytes([IAC, SE]), i)
            if end < 0:
                break
            if pending[i + 2] == 24 and pending[i + 3] == 1:
                connection.sendall(bytes([IAC, SB, 24, 0]) + args.terminal_type.encode() + bytes([IAC, SE]))
                terminal_type_sent = True
            i = end + 2
        else:
            i += 2
    del pending[:i]
    return records


try:
    with args.log.open("w") as log, args.serial_log.open("wb") as serial_log:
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
            if b"Boot halted by selection" in serial:
                completed = True
                break
            if connection is None:
                if b"Profile: " in serial:
                    connection = socket.create_connection(("127.0.0.1", args.port), timeout=5)
                    connection.setblocking(False)
                continue
            if connection in ready:
                try:
                    chunk = connection.recv(65536)
                except BlockingIOError:
                    chunk = b""
                if not chunk:
                    connection.close()
                    connection = None
                    break
                pending.extend(chunk)
                for rec in handle_telnet(log):
                    if not parse_record(screen, rec):
                        continue
                    screens += 1
                    log.write(f"--- screen {screens} ---\n{screen.text()}\n")
                    log.write(f"--- fields {screen.fields} cursor {screen.cursor}\n")
                    for wanted in list(args.picture):
                        text, _, path = wanted.partition("=")
                        if text in screen.text():
                            draw(screen, path)
                            args.picture.remove(wanted)
                    if screen.message_light:
                        log.write("--- message waiting light on\n")
                    log.flush()
                    if sent >= len(choices):
                        continue
                    choice = choices[sent]
                    sent += 1
                    log.write(f"--- answer {choice!r}\n")
                    connection.setblocking(True)
                    connection.sendall(frame(answer(screen, choice)))
                    connection.setblocking(False)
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

if not terminal_type_sent:
    print("the server never asked for the terminal type", file=sys.stderr)
    raise SystemExit(1)
if not completed:
    print(f"5250 session did not finish ({sent} of {len(choices)} responses, {screens} screens)",
          file=sys.stderr)
    raise SystemExit(1)
print(f"5250 session OK: {screens} screens, {sent} responses")
