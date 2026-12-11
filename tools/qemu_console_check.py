#!/usr/bin/env python3
"""Run QEMU on a pseudo-terminal and answer the Open400i boot menu."""

import argparse
import os
import pty
import select
import subprocess
import sys
import termios
import time
import tty
from pathlib import Path


parser = argparse.ArgumentParser()
parser.add_argument("--log", required=True, type=Path)
parser.add_argument("--timeout", type=float, default=80.0)
parser.add_argument("--choices", default="1",
                    help="comma-separated responses for profile/password/job prompts")
# Another separator for responses that contain commas (SQL statements).
parser.add_argument("--separator", default=",")
# Ends the run when this text appears instead (a guest that stops itself).
parser.add_argument("--stop-marker", default="")
# INDEX:command runs a host command (its output goes to the log) once the
# prompt for response INDEX (from 0) is up, before that response is typed:
# the guest then waits at that prompt (2026-12-10, the SQL service check).
parser.add_argument("--host-step", action="append", default=[])
parser.add_argument("command", nargs=argparse.REMAINDER)
args = parser.parse_args()
command = args.command[1:] if args.command[:1] == ["--"] else args.command
if not command:
    parser.error("a QEMU command is required after --")
choices = args.choices.split(args.separator)
# 191 matches the console command buffer (192 bytes including the terminator).
if not choices or any(not choice or len(choice) > 191 or "\n" in choice
                      for choice in choices):
    parser.error("responses must be nonempty comma-separated tokens up to 191 characters")
if "0" in choices[:-1]:
    parser.error("0 halts the guest and must be the final choice")

host_steps = {}
for step in args.host_step:
    index, _, step_command = step.partition(":")
    host_steps[int(index)] = step_command

master_fd, slave_fd = pty.openpty()
tty.setraw(slave_fd, when=termios.TCSANOW)
process = subprocess.Popen(command, stdin=slave_fd, stdout=slave_fd,
                           stderr=slave_fd, close_fds=True)
os.close(slave_fd)

captured = bytearray()
sent_choice = False
sent_choices = 0
program_choices_sent = 0
profile_response_sent = False
completed = False
deadline = time.monotonic() + args.timeout
try:
    with args.log.open("wb") as log:
        while time.monotonic() < deadline:
            if process.poll() is not None:
                break
            ready, _, _ = select.select([master_fd], [], [], 0.25)
            if not ready:
                continue
            try:
                chunk = os.read(master_fd, 4096)
            except OSError:  # The PTY closes when QEMU exits.
                break
            if not chunk:
                break
            captured.extend(chunk)
            log.write(chunk)
            log.flush()
            prompt_markers = (b"Open400i> ", b"Profile: ", b"Set password (4-64 chars): ",
                              b"Confirm password: ", b"Password: ",
                              b"Current password: ", b"New password (4-64 chars): ",
                              b"Confirm new password: ", b"Reply: ",
                              # The stream-file line editor (EDTSTMF).
                              b"EDTSTMF> ", b"Input> ",
                              # A display-file input field (show-cursor sequence).
                              b"\x1b[?25h\x1b[24m")
            prompts = sum(captured.count(marker) for marker in prompt_markers)
            if sent_choices < len(choices) and prompts > sent_choices:
                if sent_choices in host_steps:
                    time.sleep(0.5)
                    step = subprocess.run(host_steps.pop(sent_choices), shell=True,
                                          capture_output=True, text=True)
                    log.write(step.stdout.encode("latin-1", "replace"))
                    log.write(f"host step exit status: {step.returncode}\n".encode("ascii"))
                    log.flush()
                choice = choices[sent_choices]
                if profile_response_sent and len(choice) == 1 and choice in "1234":
                    program_choices_sent += choice != "0"
                elif profile_response_sent and choice.upper().startswith(("CRTBNDCBL ", "CRTBNDRPG ")):
                    program_choices_sent += 2  # cobc or rpgc, then occ
                elif profile_response_sent and choice.upper().startswith(("CALL ", "SBMJOB ", "CRTBNDC ")):
                    program_choices_sent += 1
                profile_response_sent = True
                # <ENTER> sends an empty line (an inquiry's default reply);
                # <F3>, <F7>, <F8>, <F12>, <TAB> and <BTAB> (Shift-Tab) send
                # those keys alone, and text<TAB> sends the text then Tab.
                keys = {"<F3>": "\x1bOR", "<F12>": "\x1b[24~", "<F7>": "\x1b[18~",
                        "<F8>": "\x1b[19~", "<TAB>": "\t", "<BTAB>": "\x1b[Z"}
                text = "" if choice == "<ENTER>" else choice
                if choice in keys:
                    text = keys[choice]
                elif choice.endswith("<TAB>"):
                    text = choice[:-5] + "\t"
                else:
                    text = text + "\r"
                for character in text:
                    os.write(master_fd, character.encode("ascii"))
                    time.sleep(0.01)
                sent_choices += 1
                sent_choice = True
            jobs_selected = program_choices_sent
            marker = (b"Boot halted by selection"
                      if choices[-1] == "0" or choices[-1].upper() == "SIGNOFF"
                      else f"Job complete: {jobs_selected}".encode("ascii"))
            if args.stop_marker:
                marker = args.stop_marker.encode("ascii")
            if marker in captured:
                completed = True
                break
finally:
    os.close(master_fd)
    if process.poll() is None:
        process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()

if not sent_choice:
    print("QEMU boot menu prompt was not reached", file=sys.stderr)
    raise SystemExit(1)
if not completed:
    print("QEMU guest did not reach the selected boot outcome", file=sys.stderr)
    raise SystemExit(1)
