# Usage (in a run folder with --native_v2_debug_signatures): python ../sig_outliers.py
# Frames whose V2SIG fields differ from both neighbours while the neighbours agree.
import glob, re
rows = []
for f in sorted(glob.glob("tdu2*.log"), key=lambda f: (len(f), f)):
    for line in open(f, errors="ignore"):
        m = re.search(r"V2SIG (\d+) (.*)", line)
        if m:
            fields = dict(zip(*[iter(m.group(2).split())] * 2))
            rows.append((int(m.group(1)), line[1:24], fields))
rows.sort(key=lambda r: r[0])
print(len(rows), "frames", rows[0][0] if rows else "", "-", rows[-1][0] if rows else "")
for key in ["words", "draws", "resolves", "clears", "shaders", "regs", "shape", "vertices", "state"]:
    out = []
    for i in range(1, len(rows) - 1):
        a, b, c = rows[i - 1][2].get(key), rows[i][2].get(key), rows[i + 1][2].get(key)
        if a == c and b != a:
            out.append((rows[i][0], rows[i][1], a, b))
    print(f"{key}: {len(out)} one-frame outliers")
    for o in out[:8]:
        print("   frame", o[0], o[1], "neighbours", o[2], "this", o[3])
