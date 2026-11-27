import re,glob,collections,sys
names=["vs","ps","fetch","boolloop","ctx2000","ctx2100","ctx2180","ctx2200","ctx2280","ctx2300","ctx2380"]
dec={};v2=[]
state=None
for f in sorted(glob.glob("tdu2*.log")):
  for l in open(f,errors="ignore"):
    m=re.search(r"DRAWSTATE(V2)? \d+ woff \S+ sel \S+ (.*)$",l)
    if m: state=(m.group(1),m.group(2).split()); continue
    m=re.search(r"DRAWDUMP(V2)? \d+ .* (indexed|auto) prim (\d+) count (\d+) dma ([0-9A-F]+) vs ([0-9A-F]+) ps ([0-9A-F]+) surf ([0-9A-F]+)",l)
    if m and state and state[0]==m.group(1):
      key=(m.group(3),m.group(4),m.group(5),m.group(8))
      if m.group(1): v2.append((key,state[1]))
      else: dec.setdefault(key,[]).append(state[1])
      state=None
diff=collections.Counter(); matched=0
for key,h in v2:
  if key not in dec: continue
  matched+=1
  best=min(dec[key], key=lambda d: sum(a!=b for a,b in zip(d,h)))
  for i,(a,b) in enumerate(zip(best,h)):
    if a!=b: diff[names[i]]+=1
print("v2 draws",len(v2),"matched",matched)
print(diff.most_common())
