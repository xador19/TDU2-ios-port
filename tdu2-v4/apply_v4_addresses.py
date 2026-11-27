"""Rewrites the disc DLL's code addresses (0x88xxxxxx and bare 88xxxxxx in comments) in the v4
project's configs and sources to their v4 matches (scripts/map_v4.py). Run once on the copy."""
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts"))
from map_v4 import map_address

here = os.path.dirname(os.path.abspath(__file__))
files = [os.path.join(here, "config", f) for f in ("testdrive2_dll_functions.toml",
         "testdrive2_dll_hooks_fixed.toml", "testdrive2_dll_hooks.toml")]
files += [os.path.join(here, "src", f) for f in ("tdu2_recorder.cpp", "tdu2_probes.inc",
          "tdu2_guest_hooks.cpp", "tdu2_call_probe.h")]
cache, missing = {}, set()
def sub(m):
    text = m.group(0)
    a = int(m.group(2), 16)
    if a not in cache:
        cache[a] = map_address(a)[0]
    v = cache[a]
    if v is None:
        missing.add(a)
        return text
    digits = f"{v:08X}" if m.group(2).isupper() or not m.group(2).islower() else f"{v:08x}"
    return m.group(1) + digits
for path in files:
    s = open(path, encoding="utf-8").read()
    t = re.sub(r"(0x|sub_|\b)(88[0-9A-Fa-f]{6})\b", sub, s)
    if t != s:
        open(path, "w", encoding="utf-8").write(t)
        print("rewrote", os.path.basename(path))
print("unmapped:", " ".join(f"{a:08X}" for a in sorted(missing)) or "none")
