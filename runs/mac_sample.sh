#!/bin/bash
# runs/mac_sample.sh NAME [--option=value ...]: the mac_cpu.sh street run, sampled for 8 s from
# 70 s; prints each busy thread's share running / on a mutex / yielding and its top functions.
cd "$(dirname "$0")/.."
NAME="$1"; shift
(SECS=95 runs/mac_cpu.sh "$NAME" "$@" > "runs/$NAME.cpu.txt" 2>&1 &)
sleep 72
PID=$(pgrep -f "user_data_root=$PWD/runs/$NAME/user" | head -1)
sample "$PID" 8 1 -file "runs/$NAME.sample.txt" > /dev/null 2>&1
sleep 22
cat "runs/$NAME.cpu.txt"
python3 runs/mac_sample.py "runs/$NAME.sample.txt" "${TOP:-10}"
