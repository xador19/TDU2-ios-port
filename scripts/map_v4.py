"""Maps code addresses of the disc TestDrive2_DLL.xex to the v4 DLL (Mandatory 04 pack).

Usage: map_v4.py <hex address> ...      prints each address's v4 match
       map_v4.py --file <path> ...      the same for every 0x88xxxxxx in the files

Code is compared with branch offsets and immediates masked (both move between builds): an
address maps when the 16 masked words from it occur exactly once in the v4 text section, or else
when the words before it do (for addresses near a function's end).
"""
import re
import sys

import numpy as np

import os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # the kit folder
BASE = 0x88000000
TEXT = 0x881A0000
DISC_END, V4_END = 0x88FE7EB4, 0x89023D2C
N = 16


def load(path, end):
    img = open(path, "rb").read()
    return np.frombuffer(img[TEXT - BASE:end - BASE], dtype=">u4").astype(np.uint64)


def mask(w):
    op = w >> 26
    # b/bl and bc: opcode (and bc's condition fields) only; everything else without its low half
    # (displacements, immediates, and the low register fields some forms keep there).
    return np.where(op == 18, w & 0xFC000000, np.where(op == 16, w & 0xFFFF0000, w & 0xFFFF0000))


def signatures(m):
    h = np.zeros(len(m) - N, dtype=np.uint64)
    for k in range(N):
        h = h * np.uint64(1000003) + m[k:len(m) - N + k]
    return h


disc = signatures(mask(load(ROOT + r"\dlc_extract\disc_image.bin", DISC_END)))
v4 = signatures(mask(load(ROOT + r"\game_v4\image.bin", V4_END)))
order = np.argsort(v4)
sorted_v4 = v4[order]


def lookup(sig):
    lo = np.searchsorted(sorted_v4, sig)
    hi = np.searchsorted(sorted_v4, sig, side="right")
    return [int(order[j]) for j in range(lo, hi)]


def map_address(address):
    """(v4 address, how) or (None, reason)."""
    i = (address - TEXT) // 4
    if address < TEXT or address >= DISC_END or address & 3:
        return None, "not in text"
    if i < len(disc):
        hits = lookup(disc[i])
        if len(hits) == 1:
            return TEXT + 4 * hits[0], "forward"
        if len(hits) > 1:
            forward = f"{len(hits)} forward matches"
        else:
            forward = "no forward match"
    else:
        forward = "at text end"
    if i - N >= 0:
        hits = lookup(disc[i - N])
        if len(hits) == 1:
            return TEXT + 4 * (hits[0] + N), "backward"
    return None, forward


if __name__ == "__main__":
    addresses = []
    if sys.argv[1] == "--file":
        for path in sys.argv[2:]:
            for m in re.finditer(r"0x(8[89A-F][0-9A-Fa-f]{6})", open(path).read()):
                a = int(m.group(1), 16)
                if a not in addresses:
                    addresses.append(a)
    else:
        addresses = [int(a, 16) for a in sys.argv[1:]]
    for a in addresses:
        v, how = map_address(a)
        print(f"{a:08X} -> {v:08X} ({v - a:+X}, {how})" if v else f"{a:08X} -> ?? ({how})")
