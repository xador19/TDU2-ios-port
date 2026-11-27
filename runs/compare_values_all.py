# Usage (in a run folder): python ../compare_values.py <index count> [surf]
# Diffs DRAWVAL registers between the decoder's and the replay's draw with the same index address.
import re,glob,collections,sys
count=sys.argv[1]; surf=sys.argv[2] if len(sys.argv)>2 else r"[0-9A-F]+"
groups={"":collections.defaultdict(list),"V2":collections.defaultdict(list)}
cur={"":{},"V2":{}}
for f in sorted(glob.glob("tdu2*.log")):
  for l in open(f,errors="ignore"):
    m=re.search(r"DRAWVAL(V2)? sel \S+ ([0-9A-F]{4})((?: [0-9A-F]{8})+)",l)
    if m: cur[m.group(1) or ""][int(m.group(2),16)]=m.group(3).split(); continue
    m=re.search(r"DRAWDUMP(V2)? \d+ .* prim (\d+) count "+count+r" dma ([0-9A-F]+) .*surf "+surf,l)
    if m:
      k=m.group(1) or ""
      if cur[k]: groups[k][m.group(3)].append(dict(cur[k]))
      cur[k]={}
    elif "DRAWDUMP" in l:
      cur["V2" if "DRAWDUMPV2" in l else ""]={}
common=sorted(set(groups[""])&set(groups["V2"])); print("index addresses", common[:8])
if len(sys.argv)>3: common=[sys.argv[3]]
for dma in common[:1]:
  print("instances decoder", len(groups[""][dma]), "v2", len(groups["V2"][dma]))
  v=groups["V2"][dma][-1]
  d=min(groups[""][dma], key=lambda dd: sum(dd.get(b)!=v.get(b) for b in dd))
  for b in sorted(d):
    pass
    if d.get(b)!=v.get(b): print(hex(b),"D"," ".join(d[b])); print(hex(b),"V"," ".join(v.get(b,[])))
