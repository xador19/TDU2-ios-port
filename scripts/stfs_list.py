import struct, sys

# Minimal STFS (CON/LIVE/PIRS) file table lister.
def listing(path, out_dir=None, extract=()):
    f = open(path, "rb")
    h = f.read(0xA000)
    header_size = struct.unpack(">I", h[0x340:0x344])[0]
    sep = h[0x37B]
    per_table = 1 if (sep & 1) else 2
    ft_count = struct.unpack("<H", h[0x37C:0x37E])[0]
    ft_block = int.from_bytes(h[0x37E:0x381], "little")
    base_off = (header_size + 0xFFF) & ~0xFFF

    def backing(b):
        block, base = b, 170
        for _ in range(3):
            block += ((b + base) // base) * per_table
            if b < base:
                break
            base *= 170
        return block

    def read_block(b):
        f.seek(base_off + (backing(b) << 12))
        return f.read(0x1000)

    entries = []
    for i in range(ft_count):
        data = read_block(ft_block + i)
        for k in range(0, 0x1000, 0x40):
            e = data[k:k + 0x40]
            flags = e[0x28]
            if not (flags & 0x3F):
                continue
            name = e[:flags & 0x3F].decode("latin-1")
            size = struct.unpack(">I", e[0x34:0x38])[0]
            parent = struct.unpack(">h", e[0x32:0x34])[0]
            start = int.from_bytes(e[0x2F:0x32], "little")
            entries.append((name, flags & 0x80, size, parent))
            if out_dir and name in extract and not (flags & 0x80):
                blocks = (size + 0xFFF) // 0x1000
                chain = [start + j for j in range(blocks)]
                if not (flags & 0x40):
                    # Chained: each data block's level-0 hash entry (the table right before its
                    # group of 170 blocks; two copies when not read-only) holds its SHA-1 and,
                    # in its last 3 bytes, the next block. The copy whose hash matches is live.
                    import hashlib
                    chain, b = [], start
                    for _ in range(blocks):
                        chain.append(b)
                        data_block = read_block(b)
                        table_block = backing(170 * (b // 170)) - per_table
                        nxt = None
                        for copy in range(per_table):
                            f.seek(base_off + ((table_block + copy) << 12) + (b % 170) * 0x18)
                            entry = f.read(0x18)
                            if entry[:0x14] == hashlib.sha1(data_block).digest():
                                nxt = int.from_bytes(entry[0x15:0x18], "big")
                                break
                        assert nxt is not None, f"no hash entry matches block {b}"
                        b = nxt
                data_out = b"".join(read_block(b) for b in chain)[:size]
                import os
                os.makedirs(out_dir, exist_ok=True)
                open(os.path.join(out_dir, name), "wb").write(data_out)

    def full(i):
        name, _, _, parent = entries[i]
        return name if parent == -1 or parent >= len(entries) else full(parent) + "/" + name

    for i, (name, is_dir, size, parent) in enumerate(entries):
        if not is_dir:
            print(f"  {size:>11,}  {full(i)}")


if sys.argv[1] == "-x":
    out = sys.argv[2]
    names = sys.argv[3].split(",")
    for p in sys.argv[4:]:
        listing(p, out + "/" + p[:8], names)
else:
    for p in sys.argv[1:]:
        print("==", p)
        listing(p)
