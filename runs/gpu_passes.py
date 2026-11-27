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
        _,pr=val('process'); dp,_=val('metal-nesting-level'); du,_=val('duration'); _,ch=val('gpu-channel-name'); _,lab=val('formatted-label'); fr,fr2=val("gpu-frame-number"); fr=fr or fr2 or "0"
        if pr and 'tdu2' in pr.lower() and dp in (None,'0') and lab and 'vkQueueSubmit' in lab:
            m=re.search(r'0x([0-9a-f]+)\s*$',lab)
            kind='R' if 'BeginRendering' in lab else 'P' if 'BeginRenderPass' in lab else 'C' if 'Dispatch' in lab else 'B'
            if m: rows.append((int(fr),int(m.group(1),16),kind,ch,int(du)))
        e.clear()
fr=collections.defaultdict(dict)
for f,enc,kind,ch,du in rows:
    d=fr[f].setdefault(enc,[kind,0,0,0]); d['VFC'.index(ch[0])+1 if ch[0] in 'VFC' else 3]+=du
frames=sorted(fr); 
# totals by frame
good=[f for f in frames if len(fr[f])>100]
print('frames',len(frames),'full',len(good))
f=good[len(good)//2]
tot=[0,0,0]
out=[]
for enc in sorted(fr[f]):
    k,v,g,c=fr[f][enc]; tot[0]+=v; tot[1]+=g; tot[2]+=c
    out.append(f'{k}{v//1000 if k!="C" and k!="B" else c//1000}/{g//1000}' if k in 'RP' else f'{k}{c//1000}')
print('frame',f,'encoders',len(fr[f]),'V F C ms',[round(x/1e6,2) for x in tot])
print(' '.join(out))
# average fragment us per render encoder across frames: distribution
fs=[d[2] for f in good for d in fr[f].values() if d[0]=='R']
fs.sort(); n=len(fs); print('fragment us per pass percentiles', [fs[int(n*p)]//1000 for p in (0.1,0.25,0.5,0.75,0.9,0.99)], 'passes/frame', n/len(good))
