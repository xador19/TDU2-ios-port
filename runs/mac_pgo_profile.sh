#!/bin/bash
# runs/mac_pgo_profile.sh: makes tdu2-v4/out/pgo/tdu2.profdata for a profile-guided build
# (TDU2_PGO_PROFILE in tdu2-v4/ios/build.sh): an instrumented macOS build (the same arm64 code
# as the phone's) driven on the street for 210 s at the phone's settings. ~20 minutes the first
# time (a full build in tdu2-v4/out/build/mac-arm64-pgo).
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
F="-march=armv8-a -fprofile-instr-generate"
(cd tdu2-v4 &&
 cmake --preset mac-arm64-release -B out/build/mac-arm64-pgo -DREXSDK_DIR="$ROOT/tools/shiftglue-sdk" \
       -DREXGLUE_USE_VULKAN=ON -DREXGLUE_OUTPUT_DIRECTORY="$ROOT/tdu2-v4/out/build/mac-arm64-pgo/sdk-out" \
       -DCMAKE_C_FLAGS="$F" -DCMAKE_CXX_FLAGS="$F" -DCMAKE_EXE_LINKER_FLAGS=-fprofile-instr-generate \
       -DCMAKE_SHARED_LINKER_FLAGS=-fprofile-instr-generate > /dev/null &&
 cmake --build out/build/mac-arm64-pgo --target tdu2 tdu2_TestDrive2_DLL)
PD="$ROOT/tdu2-v4/out/pgo"; rm -rf "$PD"; mkdir -p "$PD"
# %c: counters written continuously (the run is killed, not exited); %m: one file per binary.
LLVM_PROFILE_FILE="$PD/tdu2-%m%c.profraw" TDU2_EXE="$ROOT/tdu2-v4/out/build/mac-arm64-pgo/tdu2" \
  DRIVE=1 SECS=210 runs/mac_cpu.sh mac_pgo_profile
xcrun llvm-profdata merge -o "$PD/tdu2.profdata" "$PD"/*.profraw
rm -f "$PD"/*.profraw
echo "profile: $PD/tdu2.profdata"
echo "phone build: TDU2_PGO_PROFILE=$PD/tdu2.profdata tdu2-v4/ios/build.sh --team <TEAM> [--device <UDID> --install]"
