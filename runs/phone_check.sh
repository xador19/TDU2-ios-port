#!/bin/bash
# Frame-rate A/B on the connected iPhone: for each configuration, writes Documents/env.txt,
# starts TDU2 (an auto-advance pad presses through the title screen), waits, and prints the guest fps of the last 20 s
# and the replay line. The game restarts for each one; Documents/env.txt is emptied at the end.
#
#   runs/phone_check.sh [SECONDS]            the configurations below, SECONDS each (default 90)
#   runs/phone_check.sh 90 'NAME=v NAME2=v'  only these (one quoted list per configuration)
#   COOL=60 runs/phone_check.sh ...           stop the game and wait 60 s after each run
set -u
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
DEVICE="${DEVICE:?set DEVICE to your device ID (xcrun devicectl list devices)}"
BUNDLE="${BUNDLE:?set BUNDLE to the app ID you signed with (com.<team>.tdu2)}"
SECS=90; if [[ "${1:-}" =~ ^[0-9]+$ ]]; then SECS="$1"; shift; fi
CONFIGS=("$@")
if [ ${#CONFIGS[@]} -eq 0 ]; then
  CONFIGS=(
    ""                                             # the built-in iOS defaults
    "MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=0"       # Metal encoding on MoltenVK's own thread
    "MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=1"
    "REX_NATIVE_V2_REFLECTION_FACES=1"             # reflection cube: 1 face a frame (default 2)
    "REX_SHARED_MEMORY_INVALIDATION_WINDOW_KB=64"  # against the default 16
  )
fi
OUT="runs/phone_$(date +%m%d_%H%M)"; mkdir -p "$OUT"; run=0
for config in "${CONFIGS[@]}"; do
  # The auto-advance pad presses Start and A through the title screen into free roam.
  echo "REX_TDU2_AUTO_ADVANCE=24" > "$OUT/env.txt"; for line in $config; do echo "$line" >> "$OUT/env.txt"; done
  xcrun devicectl device copy to --device "$DEVICE" --domain-type appDataContainer \
    --domain-identifier "$BUNDLE" --source "$OUT/env.txt" --destination Documents/env.txt >/dev/null 2>&1
  start=$(date '+%H:%M:%S')
  xcrun devicectl device process launch --device "$DEVICE" --terminate-existing "$BUNDLE" >/dev/null 2>&1
  sleep "$SECS"
  run=$((run + 1)); log="$OUT/run$run.log"; echo "${config:-defaults}" > "$OUT/run$run.txt"
  # Over Wi-Fi a copy can fail: try again a few times.
  for try in 1 2 3 4 5; do
    rm -f "$OUT/all.log"
    xcrun devicectl device copy from --device "$DEVICE" --domain-type appDataContainer \
      --domain-identifier "$BUNDLE" --source Documents/logs/tdu2.log --destination "$OUT/all.log" >/dev/null 2>&1
    [ -s "$OUT/all.log" ] && break
    sleep 3
  done
  awk -v s="$start" '{t=substr($2,1,8)} t>=s' "$OUT/all.log" > "$log"
  fps=$(grep 'guest fps' "$log" | tail -4 | awk '{print $NF}' | tr '\n' ' ')
  fps="$fps (last 2 min: $(grep 'guest fps' "$log" | tail -24 | awk '{s+=$NF; if (m==""||$NF<m) m=$NF} END {if (NR) printf "avg %.1f, min %.1f", s/NR, m}'))"
  replay=$(grep 'Native v2: [0-9]* frames' "$log" | tail -1 | grep -o 'replay [^;]*;[^;]*' | cut -c1-110)
  printf '%-48s fps: %s\n%48s %s\n' "${config:-defaults}" "$fps" "" "$replay"
  grep -o 'iOS thermal state: [a-z]*' "$log" | uniq | tr '\n' ' '; echo
  if [ "${COOL:-0}" -gt 0 ]; then
    # Cool down between runs: the game stopped, the phone left idle.
    pid=$(xcrun devicectl device info processes --device "$DEVICE" 2>/dev/null | awk '/TDU2.app\/TDU2/ {print $1}')
    [ -n "$pid" ] && xcrun devicectl device process signal --device "$DEVICE" --pid "$pid" --signal SIGKILL >/dev/null 2>&1
    sleep "$COOL"
  fi
done
: > "$OUT/env.txt"
xcrun devicectl device copy to --device "$DEVICE" --domain-type appDataContainer \
  --domain-identifier "$BUNDLE" --source "$OUT/env.txt" --destination Documents/env.txt >/dev/null 2>&1
echo "logs in $OUT"
