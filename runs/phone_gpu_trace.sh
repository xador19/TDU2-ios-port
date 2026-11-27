#!/bin/bash
# runs/phone_gpu_trace.sh [NAME]: with TDU2 already running on the phone (USB, unlocked, in the
# world and past the first minute so iOS has slowed it), records a 3 s Metal System Trace of the
# phone and prints the GPU time a frame by stage (runs/gpu_channels.py) and one frame's passes in
# order with their vertex/fragment microseconds (runs/gpu_passes.py). Starts and changes nothing
# on the phone; the trace's tables are kept in runs/phone_trace_NAME/.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
cd "$(dirname "$0")/.."; D="${DEVICE:?set DEVICE to your device ID (xcrun devicectl list devices)}"; B="${BUNDLE:?set BUNDLE to your app ID (com.<team>.tdu2)}"
N="${1:-$(date +%m%d_%H%M)}"; O="runs/phone_trace_$N"; mkdir -p "$O"
echo "recording 3 s..."
xcrun xctrace record --device $D --template 'Metal System Trace' --all-processes --time-limit 3s --output "$O/t.trace" 2>&1 | grep -i 'error\|timed out\|cannot'
xcrun xctrace export --input "$O/t.trace" --xpath '/trace-toc/run[@number="1"]/data/table[@schema="metal-gpu-intervals"]' > "$O/gpu.xml" 2>/dev/null
xcrun devicectl device copy from --device $D --domain-type appDataContainer --domain-identifier $B --source Documents/logs/tdu2.log --destination "$O/tdu2.log" >/dev/null 2>&1
fps=$(grep 'guest fps' "$O/tdu2.log" | tail -2 | awk '{s+=$NF} END {if (NR) printf "%.1f", s/NR; else print 60}')
grep ' CPU: ' "$O/tdu2.log" | tail -1 | grep -o 'clocks [0-9.]* GHz performance'
python3 runs/gpu_channels.py "$O/gpu.xml" "$fps" | tail -1 | tee "$O/channels.txt"
python3 runs/gpu_passes.py "$O/gpu.xml" | tee "$O/passes.txt" | cut -c1-2500
rm -rf "$O/t.trace"
echo "saved in $O"
