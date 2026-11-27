#!/bin/bash
# A street run of the macOS build (tdu2-v4/out/build/mac-arm64-release), like v2_check.ps1: a copy
# of the test save, auto-advance through the title screen, SECONDS of play, then fps and v2 stats.
#   runs/mac_check.sh NAME [SECONDS] [--option=value ...]
set -u
cd "$(dirname "$0")/.."
ROOT="$PWD"; NAME="$1"; shift
SECS=90; if [[ "${1:-}" =~ ^[0-9]+$ ]]; then SECS="$1"; shift; fi
RUN="$ROOT/runs/$NAME"; rm -rf "$RUN"; mkdir -p "$RUN"
cp -R "${TDU2_SAVE:-$ROOT/saves/play/user}" "$RUN/user"
EXE="${TDU2_EXE:-$ROOT/tdu2-v4/out/build/mac-arm64-release/tdu2}"
TDU2_GPU_BACKEND=vulkan "$EXE" --game_data_root="$ROOT/game" --user_data_root="$RUN/user" \
  --tdu2_dlc_root="$ROOT/dlc_installed" --log_file="$RUN/tdu2.log" --log_level=info \
  --gpu_plugin=fh1 --native_v2 --tdu2_record --xam_drive_type=1 --host_present_fps_limit=0 \
  --pinyon_shift_fh1_source_presentation=true --clear_memory_page_state=false \
  --tdu2_auto_advance=24 "$@" > "$RUN/stdout.txt" 2>&1 &
PID=$!
sleep "$SECS"; kill $PID 2>/dev/null; sleep 2; kill -9 $PID 2>/dev/null
echo "== $NAME $*"
grep 'guest fps' "$RUN/tdu2.log" | tail -6 | awk '{print $NF}' | tr '\n' ' '; echo
grep 'Native v2: [0-9]* frames' "$RUN/tdu2.log" | tail -1 | grep -o 'replay [^;]*;[^;]*' | head -1
grep -c '\[error\]' "$RUN/tdu2.log" | sed 's/^/errors: /'
