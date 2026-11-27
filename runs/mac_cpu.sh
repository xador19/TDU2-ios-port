#!/bin/bash
# runs/mac_cpu.sh NAME [--option=value ...]: a street run (parked, the prompts dismissed) of the macOS build at the phone's
# settings and a 60 fps cap, then the CPU each busy thread used per frame (the "CPU:" log lines
# of the last 40 s) and the replay's per-frame numbers. For comparing changes by work done, not
# by frame rate: an M1 holds 60 either way.
cd "$(dirname "$0")/.."
NAME="$1"; shift
B=(--fh1_untile_predicated_tiling=false --ppc_db16cyc_hint=2 --shared_memory_invalidation_window_kb=16
   --shared_memory_keep_cpu_pages=true --shared_memory_kept_rewatch_frames=120 --native_v2_single_pass=true
   --fh1_msaa_single_sample=true --native_v2_reflection_faces=1 --present_effect=bilinear
   --pinyon_shift_fh1_render_fps_limit=60 --tdu2_test_hour=14 --tdu2_auto_advance_a_until=45
   --tdu2_quality_object_distance=1.0 --tdu2_car_shadow_resolution=0 --anisotropic_override=3)
# DRIVE=1: hold the throttle from 50 s (where the car ends up differs run to run).
[[ -n "${DRIVE:-}" ]] && B+=(--tdu2_auto_drive_from=50)
# An option given here replaces the same one above (the parser takes each once).
ARGS=()
for base in "${B[@]}"; do
  keep=1
  for extra in "$@"; do [[ "${extra%%=*}" == "${base%%=*}" ]] && keep=0; done
  [[ $keep == 1 ]] && ARGS+=("$base")
done
runs/mac_check.sh "$NAME" "${SECS:-100}" "${ARGS[@]}" "$@" > /dev/null 2>&1
python3 - "runs/$NAME/tdu2.log" "$NAME" <<'PY'
import re,sys
fps=None; rows=[]; rep=[]; rec=[]
for l in open(sys.argv[1],errors='replace'):
    m=re.search(r'guest fps ([0-9.]+)',l)
    if m: fps=float(m.group(1))
    m=re.search(r' CPU: ([0-9.]+) cores busy.*?power ([0-9.]+) W.*threads:(.*)',l)
    if m and fps:
        t={}
        for a in m.group(3).split(';'):
            a=a.strip()
            if a: k,v=a.rsplit(' ',1); t[k[:14]]=float(v.rstrip('%'))
        rows.append((fps,float(m.group(1)),float(m.group(2)),t))
    m=re.search(r'replay ([0-9.]+) ms/frame, (\d+) ns/draw',l)
    if m: rep.append((float(m.group(1)),int(m.group(2))))
    m=re.search(r'([0-9.]+) ms/frame recording',l)
    if m: rec.append(float(m.group(1)))
c=rows[-8:]
if not c: print(sys.argv[2],'no CPU lines'); sys.exit()
f=sum(r[0] for r in c)/len(c)
ms=lambda k: sum(r[3].get(k,0) for r in c)/len(c)*10/f
names=['RenderThread (','Main XThread (','GPU Commands (','GPU Submission']
r=rep[-4:]; q=rec[-4:]
dr=[int(x) for x in re.findall(r'per frame (\d+) draws', open(sys.argv[1],errors='replace').read())][-3:]
print(f'{sys.argv[2]:<22} {sum(dr)//max(len(dr),1):5d} draws {f:5.1f} fps {sum(x[1] for x in c)/len(c):.2f} cores {sum(x[2] for x in c)/len(c):.2f} W | ms/frame: render {ms(names[0]):.2f} main {ms(names[1]):.2f} gpucmd {ms(names[2]):.2f} submit {ms(names[3]):.2f} sum {sum(ms(n) for n in names):.2f} | replay {sum(x[0] for x in r)/max(len(r),1):.2f} ms, {sum(x[1] for x in r)/max(len(r),1):.0f} ns/draw; recording {sum(q)/max(len(q),1):.2f} ms')
PY
