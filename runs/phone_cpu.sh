#!/bin/bash
# runs/phone_cpu.sh SECONDS [NAME=value ...]: launches TDU2 on the phone with these env.txt lines
# (auto-advance into free roam), waits, and prints fps with the "iOS CPU" line of each 5 s:
# cores busy, share on performance cores, both clusters' clocks.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
D="${DEVICE:?set DEVICE to your device ID (xcrun devicectl list devices)}"; B="${BUNDLE:?set BUNDLE to your app ID (com.<team>.tdu2)}"
T=$(mktemp -d); secs=$1; shift
echo REX_TDU2_AUTO_ADVANCE=24 > $T/env.txt; for l in "$@"; do echo "$l" >> $T/env.txt; done
xcrun devicectl device copy to --device $D --domain-type appDataContainer --domain-identifier $B --source $T/env.txt --destination Documents/env.txt >/dev/null 2>&1
start=$(date '+%Y-%m-%d %H:%M:%S'); xcrun devicectl device process launch --device $D --terminate-existing $B >/dev/null 2>&1; sleep $secs
for f in tdu2.1.log tdu2.log; do for t in 1 2 3; do xcrun devicectl device copy from --device $D --domain-type appDataContainer --domain-identifier $B --source Documents/logs/$f --destination $T/$f >/dev/null 2>&1; [ -s $T/$f ] && break; sleep 2; done; done
cat $T/tdu2.1.log $T/tdu2.log 2>/dev/null | awk -v s="$start" 'substr($0,2,19)>=s' > $T/run.log
python3 - $T/run.log <<'PY'
import re,sys
fps=None
for l in open(sys.argv[1],errors='replace'):
    m=re.search(r'guest fps ([0-9.]+)',l)
    if m: fps=m.group(1)
    m=re.search(r'iOS thermal state: (\w+.*)',l)
    if m: print(l[12:20],'thermal',m.group(1).strip())
    if 'entering the background' in l: print(l[12:20],'BACKGROUND')
    m=re.search(r'CPU: ([0-9.]+) cores busy, (\d+)% .*?power ([0-9.]+) W \(([0-9.]+) W.*?clocks ([0-9.]+) GHz performance, ([0-9.]+) GHz efficiency; threads:(.*)',l)
    if m: print(l[12:20],f'fps {fps:>5}  cores {m.group(1)}  P-share {m.group(2):>3}%  {m.group(3)} W (P {m.group(4)})  P {m.group(5)} GHz  E {m.group(6)} GHz |',m.group(7)[:int(sys.argv[2]) if len(sys.argv)>2 else 70])
PY
echo "log: $T/run.log"
