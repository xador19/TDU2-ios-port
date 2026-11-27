#!/bin/bash
# Builds the Test Drive Unlimited 2 iPhone app from your own copy of the game.
#
#   ./make_ipa.sh [GAME_FOLDER] [DLC_FOLDER]
#
#   GAME_FOLDER   the Xbox 360 disc's files, extracted (it holds Default.xex).  Default: ./game
#   DLC_FOLDER    the game's marketplace packages as copied off the console (the files with
#                 long names such as A8C6AD2C...).  Default: ./dlc
#
# Nothing in this repository is game code or game data. The script reads your game, checks it
# is the version this port was made for, gets the open-source parts, translates the game's
# code on your Mac and builds dist/TDU2-unsigned.ipa. BUILDING.md has the walkthrough.
#
# The open-source parts (deps.lock names them) come from a deps archive when there is one:
# the file named there next to this script, or --deps FILE. Then nothing is downloaded.
# Without it they are downloaded from their official addresses. Either way they are checked
# against the checksums in deps.lock before anything is built.
#
# Options (after the folders):
#   --jobs N        compile jobs at a time (default: one per 5 GB of memory, at least 2)
#   --bundle-id ID  the app identifier written into the app (default: com.example.tdu2;
#                   Sideloadly and AltStore replace it when they sign)
#   --keep-going    do not stop when a game file's checksum differs (untested versions)
#   --deps FILE     the deps archive to use instead of downloading (scripts/make_deps_archive.sh)
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"

# ---- what this port was made for ---------------------------------------------------------
# Default.xex of the disc (title ID 49470804) and the game DLL of the "Mandatory 04" title
# update pack, SHA-256.
DEFAULT_XEX_SHA=8db9b1aeacc2f6ed64f3f320e7e626b05c8608b2976b97f71772a9fffa312ab8
DLL_V4_SHA=09b02e2d138ed9126a014b336103f72a2c01c207b422cb65db2c0e7b11ce4149

# ---- the open-source parts, pinned: SDK_URL, SDK_COMMIT, SDK_TREE_SHA, MOLTENVK_URL,
# MOLTENVK_SHA, DEPS_ARCHIVE ------------------------------------------------------------------
. "$ROOT/deps.lock"

GAME="" DLC="" JOBS="" BUNDLE_ID="com.example.tdu2" KEEP_GOING=0 DEPS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --jobs) JOBS="$2"; shift 2 ;;
    --bundle-id) BUNDLE_ID="$2"; shift 2 ;;
    --keep-going) KEEP_GOING=1; shift ;;
    --deps) DEPS="$2"; shift 2 ;;
    -h|--help) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option $1 (see ./make_ipa.sh --help)"; exit 2 ;;
    *) if [ -z "$GAME" ]; then GAME="$1"; elif [ -z "$DLC" ]; then DLC="$1"; else
         echo "too many folders (see ./make_ipa.sh --help)"; exit 2; fi; shift ;;
  esac
done
GAME="${GAME:-$ROOT/game}"
DLC="${DLC:-$ROOT/dlc}"
[ -n "$DEPS" ] || { [ -f "$ROOT/$DEPS_ARCHIVE" ] && DEPS="$ROOT/$DEPS_ARCHIVE"; } || true
[ -z "$DEPS" ] || [ -f "$DEPS" ] || { echo "no deps archive at $DEPS"; exit 2; }

step() { printf '\n\033[1m[%s/7] %s\033[0m\n' "$1" "$2"; }
fail() { printf '\n\033[31mStopped: %s\033[0m\n' "$1" >&2; exit 1; }
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }

# ---- 1. this Mac --------------------------------------------------------------------------
step 1 "Checking this Mac"
[ "$(uname -s)" = Darwin ] || fail "this script needs a Mac."
[ "$(uname -m)" = arm64 ] || fail "this script needs an Apple silicon Mac (M1 or newer)."
if [ -z "${DEVELOPER_DIR:-}" ] && [ -d /Applications/Xcode.app/Contents/Developer ]; then
  export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
xcrun --sdk iphoneos --show-sdk-path >/dev/null 2>&1 ||
  fail "Xcode with the iOS platform is missing. Install Xcode from the App Store, open it once and let it install iOS support."
missing=""
for tool in git cmake ninja python3 zip $([ -n "$DEPS" ] || echo curl); do
  command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
[ -z "$missing" ] ||
  fail "missing tools:$missing. With Homebrew (https://brew.sh): brew install cmake ninja python git"
if [ -z "$JOBS" ]; then
  JOBS=$(( $(sysctl -n hw.memsize) / 5368709120 ))
  [ "$JOBS" -ge 2 ] || JOBS=2
  cores=$(sysctl -n hw.ncpu); [ "$JOBS" -le "$cores" ] || JOBS=$cores
fi
free_gb=$(df -g "$ROOT" | awk 'NR==2 {print $4}')
[ "$free_gb" -ge 8 ] || fail "only $free_gb GB free here; the build needs about 8 GB."
echo "  Xcode: $(xcodebuild -version 2>/dev/null | head -1), $JOBS compile jobs, $free_gb GB free"

# ---- 2. your game -------------------------------------------------------------------------
step 2 "Checking your game"
XEX=""
for name in Default.xex default.xex DEFAULT.XEX; do
  [ -f "$GAME/$name" ] && { XEX="$GAME/$name"; break; }
done
[ -n "$XEX" ] || fail "no Default.xex in $GAME. Pass the folder that holds your extracted disc: ./make_ipa.sh /path/to/game /path/to/dlc"
check() {  # file, expected, what
  local got; got="$(sha "$1")"
  [ "$got" = "$2" ] && { echo "  $3: ok"; return 0; }
  echo "  $3: checksum $got"
  echo "  expected:  $2"
  [ "$KEEP_GOING" = 1 ] && { echo "  (--keep-going: continuing with an untested version)"; return 0; }
  fail "$3 is not the version this port was made for (see BUILDING.md, \"Which game\"). --keep-going tries anyway."
}
check "$XEX" "$DEFAULT_XEX_SHA" "Default.xex"

mkdir -p "$ROOT/game_v4"
if [ ! -f "$ROOT/game_v4/TestDrive2_DLL.xex" ] ||
   [ "$(sha "$ROOT/game_v4/TestDrive2_DLL.xex")" != "$DLL_V4_SHA" ]; then
  [ -d "$DLC" ] || fail "no DLC folder at $DLC. The port needs the game's title update packs (BUILDING.md, \"Which game\")."
  rm -f "$ROOT/game_v4/TestDrive2_DLL.xex"
  python3 "$ROOT/scripts/stfs_extract.py" --find version4 --file TestDrive2_DLL.xex \
          --out "$ROOT/game_v4/TestDrive2_DLL.xex" "$DLC" ||
    fail "the \"Mandatory 04\" title update pack (it holds version4 and TestDrive2_DLL.xex) is not in $DLC."
fi
check "$ROOT/game_v4/TestDrive2_DLL.xex" "$DLL_V4_SHA" "game DLL, title update 4"
cp -f "$XEX" "$ROOT/game_v4/Default.xex"

# ---- 3. the SDK ---------------------------------------------------------------------------
step 3 "Getting ShiftGlue (the recompiler and runtime) and its libraries"
SDK="$ROOT/tools/shiftglue-sdk"
PATCH="$ROOT/patches/shiftglue-sdk.patch"
PATCH_SHA="$(sha "$PATCH")"
UNPACK="$ROOT/tools/deps-unpack"
if [ -n "$DEPS" ]; then
  echo "  using the deps archive $(basename "$DEPS"): nothing is downloaded"
else
  echo "  no deps archive here: downloading from the official addresses in deps.lock"
fi
unpack_deps() {
  [ -d "$UNPACK/tdu2-deps" ] && return 0
  rm -rf "$UNPACK"; mkdir -p "$UNPACK"
  tar -xzf "$DEPS" -C "$UNPACK" || fail "the deps archive could not be unpacked."
  [ -d "$UNPACK/tdu2-deps/shiftglue-sdk" ] && [ -f "$UNPACK/tdu2-deps/MoltenVK-ios.tar" ] ||
    fail "$(basename "$DEPS") is not a deps archive made by scripts/make_deps_archive.sh."
}
if [ ! -f "$SDK/.tdu2-patched" ] || [ "$(cat "$SDK/.tdu2-patched")" != "$SDK_COMMIT $PATCH_SHA" ]; then
  mkdir -p "$ROOT/tools"
  if [ -n "$DEPS" ]; then
    unpack_deps
    # Keep what an earlier run built (out/), replace the sources.
    rm -rf "$ROOT/tools/sdk-out-kept"
    [ -d "$SDK/out" ] && mv "$SDK/out" "$ROOT/tools/sdk-out-kept"
    rm -rf "$SDK"
    mv "$UNPACK/tdu2-deps/shiftglue-sdk" "$SDK"
    [ -d "$ROOT/tools/sdk-out-kept" ] && mv "$ROOT/tools/sdk-out-kept" "$SDK/out"
  else
    if [ ! -d "$SDK/.git" ]; then
      rm -rf "$SDK"
      git clone --filter=blob:none --no-checkout "$SDK_URL" "$SDK"
    fi
    git -C "$SDK" fetch --quiet origin "$SDK_COMMIT" 2>/dev/null || true
    git -C "$SDK" -c advice.detachedHead=false checkout --quiet --force "$SDK_COMMIT" ||
      fail "ShiftGlue commit $SDK_COMMIT is no longer at $SDK_URL (see BUILDING.md, Troubleshooting)."
    git -C "$SDK" clean -fdxq -e out
    echo "  downloading the libraries ShiftGlue builds on (under 1 GB)"
    git -C "$SDK" submodule update --init --recursive --depth 1 --jobs 4
  fi
  echo "  checking ShiftGlue's files against deps.lock"
  got="$(python3 "$ROOT/scripts/tree_hash.py" "$SDK" --exclude out)"
  [ "$got" = "$SDK_TREE_SHA" ] ||
    fail "ShiftGlue's files do not match the checksum in deps.lock (got $got). Nothing was built."
  # The ceiling keeps git from treating the unpacked sources as part of this repository.
  GIT_CEILING_DIRECTORIES="$ROOT/tools" git -C "$SDK" apply --whitespace=nowarn "$PATCH" ||
    fail "this port's changes did not apply to ShiftGlue."
  echo "$SDK_COMMIT $PATCH_SHA" > "$SDK/.tdu2-patched"
else
  echo "  already here"
fi
if [ ! -d "$SDK/.git" ]; then
  # Sources from a deps archive carry no git folders. ShiftGlue's build looks for a ".git" in
  # each library folder to tell that it was downloaded; leave a marker there.
  sed -n 's/^[[:space:]]*path = //p' "$SDK/.gitmodules" | while read -r sub; do
    [ -e "$SDK/$sub/.git" ] || echo "from the deps archive (checked against deps.lock)" > "$SDK/$sub/.git"
  done
fi
MVK="$ROOT/tdu2-v4/ios/deps/MoltenVK/MoltenVK/dynamic/MoltenVK.xcframework/ios-arm64/MoltenVK.framework"
if [ ! -f "$MVK/MoltenVK" ]; then
  mkdir -p "$ROOT/tdu2-v4/ios/deps"
  tarball="$ROOT/tdu2-v4/ios/deps/MoltenVK-ios.tar"
  if [ -n "$DEPS" ]; then
    unpack_deps
    cp "$UNPACK/tdu2-deps/MoltenVK-ios.tar" "$tarball"
  else
    curl -fL --progress-bar -o "$tarball" "$MOLTENVK_URL"
  fi
  [ "$(sha "$tarball")" = "$MOLTENVK_SHA" ] || fail "MoltenVK did not match its checksum in deps.lock."
  tar -xf "$tarball" -C "$ROOT/tdu2-v4/ios/deps"
  rm "$tarball"
fi
rm -rf "$UNPACK"

# ---- 4. the recompiler, for this Mac --------------------------------------------------------
# REXGLUE_FFX_API_LOADER=OFF (here and in step 6): the FSR 2/3 loader has no runtime on Apple
# devices, and its headers would be a download during the build.
step 4 "Building the recompiler"
REXGLUE="$SDK/out/mac-arm64/Release/rexglue"
if [ ! -x "$REXGLUE" ] || [ "$SDK/.tdu2-patched" -nt "$REXGLUE" ]; then
  (cd "$SDK" && cmake --preset mac-arm64 -DREXGLUE_USE_VULKAN=ON -DREXGLUE_FFX_API_LOADER=OFF >"$ROOT/tools/sdk-configure.log" 2>&1) ||
    fail "configuring ShiftGlue failed: see tools/sdk-configure.log"
  (cd "$SDK" && cmake --build --preset mac-arm64-release --target rexglue -j "$JOBS") ||
    fail "building the recompiler failed."
fi
[ -x "$REXGLUE" ] || fail "the recompiler was not built ($REXGLUE)."

# ---- 5. your game's code, translated --------------------------------------------------------
step 5 "Translating the game's code to C++ (a few minutes, about 310 MB)"
GEN="$ROOT/tdu2-v4/generated"
INPUTS_SHA="$( (sha "$ROOT/game_v4/Default.xex"; sha "$ROOT/game_v4/TestDrive2_DLL.xex";
               cat "$ROOT/tdu2-v4/tdu2_manifest.toml" "$ROOT"/tdu2-v4/config/*.toml;
               echo "$SDK_COMMIT $PATCH_SHA") | shasum -a 256 | cut -d' ' -f1)"
if [ ! -f "$GEN/.inputs" ] || [ "$(cat "$GEN/.inputs")" != "$INPUTS_SHA" ]; then
  (cd "$ROOT/tdu2-v4" && "$REXGLUE" codegen tdu2_manifest.toml) || fail "translating the game's code failed."
  echo "$INPUTS_SHA" > "$GEN/.inputs"
else
  echo "  already done"
fi

# ---- 6. the app -----------------------------------------------------------------------------
step 6 "Building the app (the long step: an hour or more the first time)"
[ -f "$ROOT/tdu2-v4/ios/local-res/AppIcon60x60@3x.png" ] ||
  (cd "$ROOT/tdu2-v4" && python3 ios/make_icon.py --xex "$XEX" >/dev/null 2>&1) ||
  echo "  (no icon made from the game's title image; the app gets a plain icon)"
BUILD="$ROOT/tdu2-v4/out/build/ios-arm64-release"
(cd "$ROOT/tdu2-v4" && cmake --preset ios-arm64-release -DTDU2_IOS_BUNDLE_ID="$BUNDLE_ID" -DREXGLUE_FFX_API_LOADER=OFF \
   >"$ROOT/tdu2-v4/out-configure.log" 2>&1) || fail "configuring the app failed: see tdu2-v4/out-configure.log"
cmake --build "$BUILD" --target tdu2 tdu2_TestDrive2_DLL -j "$JOBS"
APP="$BUILD/TDU2.app"
[ -f "$APP/TDU2" ] || fail "the app was not built."

# ---- 7. the IPA -----------------------------------------------------------------------------
step 7 "Packing the app"
STAGE="$ROOT/tdu2-v4/out/ipa"
rm -rf "$STAGE"; mkdir -p "$STAGE/Payload" "$ROOT/dist"
cp -R "$APP" "$STAGE/Payload/"
rm -f "$STAGE/Payload/TDU2.app/embedded.mobileprovision"
rm -rf "$STAGE/Payload/TDU2.app/_CodeSignature"
rm -f "$ROOT/dist/TDU2-unsigned.ipa"
(cd "$STAGE" && zip -qry "$ROOT/dist/TDU2-unsigned.ipa" Payload)
rm -rf "$STAGE"

cat <<EOF

Done: dist/TDU2-unsigned.ipa ($(du -h "$ROOT/dist/TDU2-unsigned.ipa" | cut -f1 | tr -d ' '))

It holds your copy of the game's code: it is for your own devices, don't share it.

Next (BUILDING.md has each step):
  1. Install the IPA on your iPhone or iPad (BUILDING.md, "Installing").
  2. Copy your game folder into the app's Documents as "game", and your DLC packages as "dlc"
     (Finder: your device > Files > TDU2).
  3. Start the game. The first start installs the DLC and builds shaders; give it a few minutes.
EOF
