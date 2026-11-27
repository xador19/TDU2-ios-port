import sys, re, collections, xml.etree.ElementTree as ET
ids={}; rows=[]
for ev,e in ET.iterparse(sys.argv[1], events=('end',)):
    i=e.get('id')
    if i is not None and e.tag!='row': ids[i]=(e.text,e.get('fmt'))
    if e.tag=='row':
        def val(tag):
            c=e.find(tag)
            if c is None: return None,None
            return ids[c.get('ref')] if c.get('ref') else (c.text,c.get('fmt'))
        _,pr=val('process'); dp,_=val('metal-nesting-level'); du,_=val('duration'); st,_=val('start-time'); _,ch=val('gpu-channel-name'); _,lab=val('formatted-label')
        if pr and 'tdu2' in pr.lower() and dp in (None,'0'): rows.append((int(st),int(du),ch,lab or ''))
        e.clear()
fps=float(sys.argv[2])
t0=min(r[0] for r in rows); t1=max(r[0]+r[1] for r in rows); span=(t1-t0)/1e9
def busy(v):
    v=sorted(v); tot=0; cur=None
    for a,b in v:
        if cur and a<=cur[1]: cur[1]=max(cur[1],b)
        else:
            if cur: tot+=cur[1]-cur[0]
            cur=[a,b]
    return tot+(cur[1]-cur[0] if cur else 0)
tot=busy([(r[0],r[0]+r[1]) for r in rows])/1e6/span
out=[f'gpu busy {tot/10:3.0f}% = {tot/fps:5.2f} ms/frame at {fps} fps']
for name,f in [('fragment',lambda r:r[2]=='Fragment' and 'BeginRendering' in r[3]),('vertex',lambda r:r[2]=='Vertex' and 'BeginRendering' in r[3]),('compute',lambda r:r[2]=='Compute' and 'Dispatch' in r[3]),('present',lambda r:'BeginRenderPass' in r[3]),('copies',lambda r:'Copy' in r[3])]:
    v=[r for r in rows if f(r)]
    out.append(f'{name} {sum(r[1] for r in v)/1e6/span/fps:5.2f} ms x{len(v)/span/fps:4.0f}')
print(' | '.join(out))
