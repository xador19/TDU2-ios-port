"""Find code addresses referenced from data (vtables, callback tables) that codegen didn't register
as functions, and print [functions] overrides for them.

Usage: find_missing_funcs.py <image.bin> <generated_module_dir> [--toml] [--v4]

<image.bin> is a raw image dump from `xexdump <xex> <out.bin>` (loaded at the XEX base).
Function extents come from the generated code: one `// <insn>` comment per instruction.
"""
import glob
import re
import struct
import sys

BASE = 0x88000000
TEXT = (0x881A0000, 0x88FE7EB4)
# .rdata (minus the SEH scope tables at its tail, 0x8814A000-0x8814AD6C, whose handler/filter
# targets live inside their parent functions) and .data.
DATA_SECTIONS = [(0x88000400, 0x8814A000), (0x88FF0000, 0x89483A40)]
if "--v4" in sys.argv:
    # The v4 DLL (Mandatory 04 pack): the same tail, 0x38F8 further on.
    TEXT = (0x881A0000, 0x89023D2C)
    DATA_SECTIONS = [(0x88000400, 0x8814D8F8), (0x89030000, 0x894F6560)]

BLR = 0x4E800020
BCTR = 0x4E800420
MAX_INSNS = 512


def word(img, addr):
    return struct.unpack_from(">I", img, addr - BASE)[0]


def load_extents(gen_dir):
    """Map function start -> end, from instruction comment counts in the generated sources."""
    extents = {}
    func_re = re.compile(r"^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\)")
    insn_re = re.compile(r"^\t// ")
    for path in glob.glob(f"{gen_dir}/*_recomp.*.cpp"):
        current, count = None, 0
        for line in open(path):
            m = func_re.match(line)
            if m:
                if current is not None:
                    extents[current] = current + 4 * count
                current, count = int(m.group(1), 16), 0
            elif current is not None and insn_re.match(line):
                count += 1
        if current is not None:
            extents[current] = current + 4 * count
    return extents


def branch_target(w, addr):
    """Return (target, unconditional, is_link) for b/bc, else None."""
    op = w >> 26
    if op == 18:  # b
        off = w & 0x03FFFFFC
        if off & 0x02000000:
            off -= 0x04000000
        target = off if (w & 2) else addr + off
        return target, True, bool(w & 1)
    if op == 16:  # bc
        off = w & 0xFFFC
        if off & 0x8000:
            off -= 0x10000
        target = off if (w & 2) else addr + off
        always = ((w >> 21) & 0x14) == 0x14
        return target, always, bool(w & 1)
    return None


def find_end(img, start, stops):
    """End of a frameless orphan: first unconditional terminator not jumped past by an earlier branch."""
    import bisect
    ordered = sorted(stops)
    i = bisect.bisect_right(ordered, start)
    next_stop = ordered[i] if i < len(ordered) else start + 4 * MAX_INSNS
    furthest = start
    addr = start
    for _ in range(MAX_INSNS):
        w = word(img, addr)
        nxt = addr + 4
        br = branch_target(w, addr)
        terminator = w in (BLR, BCTR)
        if br:
            target, unconditional, link = br
            # A branch landing ahead in this function's span keeps it going. That includes an
            # unconditional b into a rotated loop's condition; an unconditional b to a known
            # function (e.g. this-adjustor thunk: addi r3,r3,-4; b method) is a tail call.
            internal = start < target < next_stop and target not in stops
            if not link and internal:
                furthest = max(furthest, target)
            terminator = terminator or (unconditional and not link and not internal)
        if terminator and nxt > furthest:
            return nxt
        if nxt in stops and nxt > furthest:
            return nxt
        addr = nxt
    return None


def restores_parent_frame(img, start, end):
    """SEH handler blocks rebuild the parent's stack pointer from a frame register (addi r1,rX,imm)."""
    for addr in range(start, end, 4):
        w = word(img, addr)
        if (w >> 26) == 14 and ((w >> 21) & 31) == 1 and ((w >> 16) & 31) in (11, 12, 31):
            return True
    return False


def main():
    img = open(sys.argv[1], "rb").read()
    extents = load_extents(sys.argv[2])
    emit_toml = "--toml" in sys.argv
    starts = sorted(extents)
    # Every registered function (some aren't emitted via DEFINE_REX_FUNC, so extents misses them).
    registered = set()
    for path in glob.glob(f"{sys.argv[2]}/*_init.cpp"):
        registered.update(int(a, 16) for a in re.findall(r"\{ 0x([0-9A-F]{8}), ", open(path).read()))

    def inside_function(addr):
        import bisect
        i = bisect.bisect_right(starts, addr) - 1
        return i >= 0 and starts[i] < addr < extents[starts[i]]

    refs = {}
    for lo, hi in DATA_SECTIONS:
        for addr in range(lo & ~3, hi - 3, 4):
            v = word(img, addr)
            if TEXT[0] <= v < TEXT[1] and v % 4 == 0 and v not in extents and v not in registered:
                refs.setdefault(v, []).append(addr)

    # Addresses built in code: lis rX,hi followed shortly by addi rY,rX,lo / ori rY,rX,lo.
    hi_regs = {}  # reg -> (value, address of lis)
    for addr in range(TEXT[0], TEXT[1], 4):
        w = word(img, addr)
        op, rd, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
        v = None
        if op == 15 and ra == 0:  # lis
            hi_regs[rd] = (imm << 16, addr)
            continue
        if op == 14 and ra in hi_regs:  # addi rD,rA,simm
            v = (hi_regs[ra][0] + (imm - 0x10000 if imm & 0x8000 else imm)) & 0xFFFFFFFF
        elif op == 24 and rd in hi_regs:  # ori rA,rS,uimm (rS is bits 21-25)
            v = hi_regs[rd][0] | imm
        if v is not None:
            if addr - hi_regs.get(ra if op == 14 else rd, (0, -1 << 40))[1] <= 32:
                if TEXT[0] <= v < TEXT[1] and v % 4 == 0 and v not in extents and v not in registered:
                    refs.setdefault(v, []).append(addr)
        if w in (BLR, BCTR) or (op == 18 and not (w & 1)):
            hi_regs.clear()

    mid_function = {t for t in refs if inside_function(t)}
    orphans = sorted(set(refs) - mid_function)
    stops = set(extents) | registered | set(orphans)

    accepted, seh, unresolved = [], [], []
    for target in orphans:
        end = find_end(img, target, stops - {target})
        if end is None:
            unresolved.append(target)
        elif restores_parent_frame(img, target, end):
            seh.append(target)
        else:
            accepted.append((target, end))

    if emit_toml:
        for target, end in accepted:
            print(f'"0x{target:08X}" = {{ end = 0x{end:08X} }}  # ref 0x{refs[target][0]:08X}')
        return

    print(f"known functions: {len(extents)}")
    print(f"data->code pointers to unregistered addresses: {len(refs)}")
    print(f"  inside an existing function (SEH targets / false positives): {len(mid_function)}")
    print(f"  orphan SEH handler blocks (skipped): {len(seh)}")
    print(f"  orphans needing review (no end found): {len(unresolved)}")
    print(f"  accepted as missing functions: {len(accepted)}")
    singles = sum(1 for t, e in accepted if e == t + 4)
    print(f"    of which empty (single instruction): {singles}")
    for target in unresolved:
        print(f"  REVIEW 0x{target:08X} ref 0x{refs[target][0]:08X}")


if __name__ == "__main__":
    main()
