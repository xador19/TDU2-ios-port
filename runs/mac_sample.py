# Summarizes a macOS `sample` file for the busy threads: share of samples running, waiting on a
# mutex or yielding, and the functions with the most samples of their own.
import re,sys,collections
txt=open(sys.argv[1],errors='replace').read()
top=int(sys.argv[2]) if len(sys.argv)>2 else 10
cg=txt[txt.index('Call graph:'):txt.index('Total number in stack')]
WAIT=('__psynch_cvwait','__semwait_signal','mach_msg2_trap','mach_msg','__ulock_wait','__ulock_wait2','semaphore_wait_trap','semaphore_timedwait_trap','kevent','__select','__workq_kernreturn','__psynch_rw_rdlock','kevent64','__sigsuspend')
for t in re.split(r'\n    (?=\d+ Thread_)',cg)[1:]:
    head=t.split('\n',1)[0]
    m=re.match(r'(\d+) Thread_\w+(?:\s+DispatchQueue_\d+)?(?::\s*(.*))?',head)
    if not m: continue
    total=int(m.group(1)); name=(m.group(2) or '').strip()
    if not name.startswith(('GPU Commands','RenderThread','Main XThread','GPU Submission')): continue
    parsed=[]
    for l in t.split('\n')[1:]:
        mm=re.match(r'^([ +!:|]*)(\d+) (.+?)  \(in ([^)]+)\)',l)
        if mm: parsed.append((len(mm.group(1)),int(mm.group(2)),mm.group(3),mm.group(4)))
    selfc=collections.Counter()
    for i,(d,c,fn,lib) in enumerate(parsed):
        child=0; k=i+1; cd=None
        while k<len(parsed) and parsed[k][0]>d:
            if cd is None: cd=parsed[k][0]
            if parsed[k][0]==cd: child+=parsed[k][1]
            k+=1
        if c-child>0: selfc[(re.sub(r'\(.*','',fn)[:58],lib[:18])]+=c-child
    wait=sum(v for (fn,_),v in selfc.items() if fn in WAIT)
    mutex=sum(v for (fn,_),v in selfc.items() if fn in ('__psynch_mutexwait','__psynch_mutexdrop'))
    yld=sum(v for (fn,_),v in selfc.items() if fn=='swtch_pri')
    run=total-wait-mutex-yld
    print(f'== {name[:14]:<14} running {100*run/total:4.1f}%  mutex {100*mutex/total:4.1f}%  yield {100*yld/total:4.1f}%  idle {100*wait/total:4.1f}%')
    n=0
    for (fn,lib),v in selfc.most_common(60):
        if fn in WAIT or fn in ('__psynch_mutexwait','__psynch_mutexdrop','swtch_pri'): continue
        print(f'   {100*v/total:5.2f}%  {fn}  [{lib}]'); n+=1
        if n>=top: break
