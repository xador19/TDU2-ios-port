#!/bin/bash
# runs/mac_gpu_trace.sh NAME [--option=value ...]: a Mac street run at the phone's settings (120 cap,
# distance 0.6, reflection faces 0), a 3 s Metal System Trace at 78 s, then GPU ms a frame by
# stage (runs/gpu_channels.py). The Mac's GPU clock moves between runs: compare runs whose
# compute time agrees, or repeat.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
cd "$(dirname "$0")/.."; S="${TMPDIR:-/tmp}/tdu2_gpu_trace"; mkdir -p "$S"; n=$1; shift
(SECS=100 runs/mac_cpu.sh t_$n --pinyon_shift_fh1_render_fps_limit=120 --fh1_resolve_skip_memory=2 --tdu2_quality_distance=0.6 --tdu2_quality_object_distance=0.6 --native_v2_reflection_faces=0 "$@" > "$S/line_$n.txt" 2>&1 &)
sleep 78; rm -rf "$S/t.trace"
xcrun xctrace record --template 'Metal System Trace' --all-processes --time-limit 3s --output "$S/t.trace" 2>&1 | grep -i "error"
xcrun xctrace export --input "$S/t.trace" --xpath '/trace-toc/run[@number="1"]/data/table[@schema="metal-gpu-intervals"]' > "$S/gpu_$n.xml" 2>/dev/null
sleep 22; cut -c1-150 "$S/line_$n.txt"
fps=$(grep 'guest fps' runs/t_$n/tdu2.log | tail -5 | head -2 | awk '{s+=$NF} END {printf "%.1f", s/NR}')
python3 runs/gpu_channels.py "$S/gpu_$n.xml" $fps | tail -1
rm -rf "$S/t.trace" "$S/gpu_$n.xml"
