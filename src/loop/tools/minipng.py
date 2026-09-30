"""Tiny dependency-free PNG writer + line drawing (numpy only).

Used by the loop analysis tools so they run in the shared venv without
matplotlib. Images are HxWx3 uint8 arrays.
"""
import struct
import zlib

import numpy as np


def save_png(path, img):
    img = np.ascontiguousarray(img, dtype=np.uint8)
    h, w, _ = img.shape
    raw = b"".join(b"\x00" + img[y].tobytes() for y in range(h))

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


def canvas(w, h, bg=(24, 26, 31)):
    img = np.zeros((h, w, 3), np.uint8)
    img[:] = bg
    return img


def vline(img, x, y0, y1, col):
    h, w, _ = img.shape
    if x < 0 or x >= w:
        return
    a, b = sorted((int(y0), int(y1)))
    a, b = max(a, 0), min(b, h - 1)
    if a <= b:
        img[a:b + 1, x] = col


def hline(img, y, x0, x1, col):
    h, w, _ = img.shape
    if y < 0 or y >= h:
        return
    a, b = sorted((int(x0), int(x1)))
    img[y, max(a, 0):min(b, w - 1) + 1] = col


def polyline(img, xs, ys, col):
    """Connect consecutive points with vertical spans (fine for waveforms)."""
    xs = np.asarray(xs).astype(int)
    ys = np.asarray(ys).astype(int)
    for i in range(len(xs)):
        if i == 0:
            vline(img, xs[i], ys[i], ys[i], col)
            continue
        x0, x1, y0, y1 = xs[i - 1], xs[i], ys[i - 1], ys[i]
        if x1 == x0:
            vline(img, x1, y0, y1, col)
            continue
        for x in range(min(x0, x1), max(x0, x1) + 1):
            t = (x - x0) / (x1 - x0)
            ya = y0 + (y1 - y0) * max(0.0, t - 0.5 / abs(x1 - x0))
            yb = y0 + (y1 - y0) * min(1.0, t + 0.5 / abs(x1 - x0))
            vline(img, x, round(ya), round(yb), col)


# 5x7 bitmap font for labels (digits, upper-case letters and a few symbols).
_FONT = {
    "0": "01110100011001110101110011000101110", "1": "00100011000010000100001000010001110",
    "2": "01110100010000100010001000100011111", "3": "11111000100010000010000011000101110",
    "4": "00010001100101010010111110001000010", "5": "11111100001111000001000011000101110",
    "6": "00110010001000011110100011000101110", "7": "11111000010001000100010000100001000",
    "8": "01110100011000101110100011000101110", "9": "01110100011000101111000010001001100",
    "A": "01110100011000111111100011000110001", "B": "11110100011000111110100011000111110",
    "C": "01110100011000010000100001000101110", "D": "11100100101000110001100011001011100",
    "E": "11111100001000011110100001000011111", "F": "11111100001000011110100001000010000",
    "G": "01110100011000010111100011000101111", "H": "10001100011000111111100011000110001",
    "I": "01110001000010000100001000010001110", "J": "00111000100001000010000101001001100",
    "K": "10001100101010011000101001001010001", "L": "10000100001000010000100001000011111",
    "M": "10001110111010110101100011000110001", "N": "10001100011100110101100111000110001",
    "O": "01110100011000110001100011000101110", "P": "11110100011000111110100001000010000",
    "Q": "01110100011000110001101011001001101", "R": "11110100011000111110101001001010001",
    "S": "01111100001000001110000010000111110", "T": "11111001000010000100001000010000100",
    "U": "10001100011000110001100011000101110", "V": "10001100011000110001100010101000100",
    "W": "10001100011000110101101011010101010", "X": "10001100010101000100010101000110001",
    "Y": "10001100011000101010001000010000100", "Z": "11111000010001000100010001000011111",
    ".": "00000000000000000000000000110001100", "-": "00000000000000011111000000000000000",
    ":": "00000011000110000000011000110000000", "/": "00001000010001000100010001000010000",
    "%": "11000110010001000100010001001100011", "=": "00000000001111100000111110000000000",
    "+": "00000001000010011111001000010000000", "(": "00010001000100001000010000010000010",
    ")": "01000001000001000010000100010001000", " ": "0" * 35, ",": "00000000000000000000001100010001000",
    "<": "00010001000100010000010000010000010", ">": "01000001000001000001000100010001000",
    "_": "00000000000000000000000000000011111",
}


def text(img, x, y, s, col=(220, 224, 232), scale=2):
    for ch in s.upper():
        g = _FONT.get(ch, _FONT[" "])
        for i, bit in enumerate(g):
            if bit == "1":
                r, c = divmod(i, 5)
                img[y + r * scale:y + (r + 1) * scale, x + c * scale:x + (c + 1) * scale] = col
        x += 6 * scale
    return x
