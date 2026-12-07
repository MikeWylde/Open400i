#!/usr/bin/env python3
"""Decodes the QR codes Open400i draws and compares them with what they
should hold (needs OpenCV for Python: python3-opencv).

    qr_check.py --console LOG TEXT...   codes drawn in half blocks on a console
    qr_check.py --image PNG TEXT        a picture of a 5250 screen

On a console a code is a run of lines made only of the characters
U+2588, U+2580, U+2584 and blanks, two module rows per line, light
modules as blocks. Each code found is turned back into modules, drawn
dark on light, decoded, and must hold the next TEXT.
"""
import argparse
import sys

import cv2
import numpy as np

parser = argparse.ArgumentParser()
group = parser.add_mutually_exclusive_group(required=True)
group.add_argument("--console", help="serial console log")
group.add_argument("--image", help="PNG of a 5250 screen")
parser.add_argument("texts", nargs="+")
args = parser.parse_args()

detector = cv2.QRCodeDetector()


def decode(image):
    text, _, _ = detector.detectAndDecode(image)
    return text


def console_codes(path):
    blocks = set("█▀▄ ")
    lines = open(path, encoding="utf-8", errors="replace").read().replace("\r", "").split("\n")
    codes, current = [], []
    for line in lines + [""]:
        if line.strip() and set(line) <= blocks and "█" in line:
            current.append(line)
            continue
        if len(current) >= 5:
            codes.append(current)
        current = []
    images = []
    for code in codes:
        width = max(len(line) for line in code)
        rows = []
        for line in code:
            top, bottom = [], []
            for ch in line.ljust(width):
                top.append(ch in "█▀")
                bottom.append(ch in "█▄")
            rows.extend([top, bottom])
        scale = 8
        image = np.zeros((len(rows) * scale, width * scale), np.uint8)
        for y, row in enumerate(rows):
            for x, light in enumerate(row):
                if light:
                    image[y * scale:(y + 1) * scale, x * scale:(x + 1) * scale] = 255
        images.append(cv2.copyMakeBorder(image, 32, 32, 32, 32, cv2.BORDER_CONSTANT, value=255))
    return images


if args.console:
    images = console_codes(args.console)
    if len(images) < len(args.texts):
        sys.exit(f"qr_check: {len(images)} QR code(s) in {args.console}, expected {len(args.texts)}")
    found = [decode(image) for image in images]
    for want in args.texts:
        if want not in found:
            sys.exit(f"qr_check: no code holding {want!r}; decoded {found!r}")
        print(f"qr_check: console code decodes to {want!r}")
else:
    image = cv2.imread(args.image, cv2.IMREAD_GRAYSCALE)
    got = decode(image)
    if got != args.texts[0]:
        sys.exit(f"qr_check: {args.image} decodes to {got!r}, expected {args.texts[0]!r}")
    print(f"qr_check: {args.image} decodes to {got!r}")
