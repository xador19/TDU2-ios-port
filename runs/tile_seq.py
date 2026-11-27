# Usage (in a run folder): python ../tile_seq.py <swap> [v2] - one frame's draws and resolves as the
# decoder (or the v2 replay) issued them, compressed: runs of draws on one surface/window/scissor
# with their counts, and each resolve.
import glob, re, sys
swap = sys.argv[1]
v2 = len(sys.argv) > 2
tag = "DRAWDUMPV2" if v2 else "DRAWDUMP"
rows = []
for f in sorted(glob.glob("tdu2*.log"), key=lambda f: (len(f), f)):
    for line in open(f, errors="ignore"):
        m = re.search(r"\] (DRAWDUMP(?:V2)?) (\d+) woff (\w+) sel (\w+) (.*)", line)
        if not m or m.group(1) != tag or m.group(2) != swap:
            continue
        rows.append((m.group(3), m.group(4), m.group(5)))
out = []
for woff, sel, rest in rows:
    r = re.match(r"resolve dest (\w+)", rest)
    if r:
        out.append(f"RESOLVE {r.group(1)} woff {woff}")
        continue
    d = re.search(r"prim (\d+) count (\d+) .* surf (\w+) c0 (\w+) d (\w+) .* scissor (\w+) (\w+)", rest)
    if not d:
        continue
    key = f"draws surf {d.group(3)} c0 {d.group(4)} d {d.group(5)} woff {woff} sc {d.group(6)} {d.group(7)}"
    if out and out[-1][0].startswith("draws") and out[-1][0] == key:
        out[-1][1] += 1
    else:
        out.append([key, 1])
for o in out:
    print(o if isinstance(o, str) else f"{o[1]:5d} {o[0]}")
