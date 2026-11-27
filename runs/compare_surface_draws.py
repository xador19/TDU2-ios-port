# Usage (in a run folder): python ../compare_surface_draws.py <surf info hex>
# Counts decoder vs replay draws by (kind, prim, count) on one surface over the dump frames.
import re,glob,collections,sys
surf=sys.argv[1]
dec=collections.Counter(); v2=collections.Counter()
for f in sorted(glob.glob("tdu2*.log")):
  for l in open(f,errors="ignore"):
    m=re.search(r"DRAWDUMP(V2)? (\d+) .* (indexed|auto) prim (\d+) count (\d+) .*surf "+surf,l)
    if m:
      (v2 if m.group(1) else dec)[(m.group(3),m.group(4),m.group(5))]+=1
print("decoder",sum(dec.values()),"v2",sum(v2.values()))
for k in sorted(set(dec)|set(v2), key=lambda k:-(dec[k]+v2[k])):
  if dec[k]!=v2[k]: print(k, "decoder", dec[k], "v2", v2[k])
