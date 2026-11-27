#!/usr/bin/env python3
"""Pulls one file out of an Xbox 360 content package (STFS: CON, LIVE or PIRS).

  stfs_extract.py --file NAME --out PATH [--find MARKER] PACKAGE_OR_FOLDER...

Looks through the packages given (folders are searched, sub-folders included) for the first
one that holds NAME (and, with --find, a file called MARKER next to it) and writes NAME to
PATH. make_ipa.sh uses it to take TestDrive2_DLL.xex out of the "Mandatory 04" title update
pack, the one that also holds a file called version4. Exit code 1 when no package matches.
"""
import argparse
import hashlib
import os
import struct
import sys


class Package:
    def __init__(self, path):
        self.f = open(path, "rb")
        head = self.f.read(0xA000)
        if len(head) < 0xA000 or head[:4] not in (b"CON ", b"LIVE", b"PIRS"):
            raise ValueError("not an STFS package")
        header_size = struct.unpack(">I", head[0x340:0x344])[0]
        self.per_table = 1 if (head[0x37B] & 1) else 2
        table_count = struct.unpack("<H", head[0x37C:0x37E])[0]
        table_block = int.from_bytes(head[0x37E:0x381], "little")
        self.base = (header_size + 0xFFF) & ~0xFFF
        self.entries = {}
        for i in range(table_count):
            data = self.block(table_block + i)
            for k in range(0, 0x1000, 0x40):
                e = data[k:k + 0x40]
                flags = e[0x28]
                if not (flags & 0x3F) or (flags & 0x80):
                    continue
                name = e[:flags & 0x3F].decode("latin-1")
                size = struct.unpack(">I", e[0x34:0x38])[0]
                start = int.from_bytes(e[0x2F:0x32], "little")
                self.entries[name.lower()] = (size, start, bool(flags & 0x40))

    def backing(self, b):
        block, base = b, 170
        for _ in range(3):
            block += ((b + base) // base) * self.per_table
            if b < base:
                break
            base *= 170
        return block

    def block(self, b):
        self.f.seek(self.base + (self.backing(b) << 12))
        return self.f.read(0x1000)

    def read(self, name):
        size, start, consecutive = self.entries[name.lower()]
        count = (size + 0xFFF) // 0x1000
        out = []
        b = start
        for _ in range(count):
            data = self.block(b)
            out.append(data)
            if consecutive:
                b += 1
                continue
            # Chained: the block's entry in the hash table before its group of 170 holds its
            # SHA-1 and the next block; of the table's two copies the one that matches is live.
            table = self.backing(170 * (b // 170)) - self.per_table
            nxt = None
            for copy in range(self.per_table):
                self.f.seek(self.base + ((table + copy) << 12) + (b % 170) * 0x18)
                entry = self.f.read(0x18)
                if entry[:0x14] == hashlib.sha1(data).digest():
                    nxt = int.from_bytes(entry[0x15:0x18], "big")
                    break
            if nxt is None:
                raise ValueError(f"damaged package: no hash entry matches block {b}")
            b = nxt
        return b"".join(out)[:size]


def packages(paths):
    for path in paths:
        if os.path.isdir(path):
            for folder, _, names in sorted(os.walk(path)):
                for name in sorted(names):
                    yield os.path.join(folder, name)
        else:
            yield path


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--file", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--find")
    parser.add_argument("paths", nargs="+")
    args = parser.parse_args()
    for path in packages(args.paths):
        try:
            package = Package(path)
        except (OSError, ValueError, struct.error):
            continue
        if args.file.lower() not in package.entries:
            continue
        if args.find and args.find.lower() not in package.entries:
            continue
        data = package.read(args.file)
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "wb") as out:
            out.write(data)
        print(f"  {args.file} from {os.path.basename(path)}")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
