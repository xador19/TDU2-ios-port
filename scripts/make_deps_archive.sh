#!/bin/bash
# Packs every build dependency into one file, so the port can be built with no downloads and
# keeps building if an upstream repository moves or disappears.
#
#   scripts/make_deps_archive.sh [--print-hash]
#
# It downloads ShiftGlue at the commit in deps.lock, with its submodules, and MoltenVK, checks
# both against the checksums in deps.lock, and writes dist/<DEPS_ARCHIVE> (about 300 MB).
# Put that file next to make_ipa.sh (or pass --deps FILE) and make_ipa.sh uses it instead of
# the internet, checking the same checksums.
#
# The archive holds other people's open-source code with their licence files, unchanged. It is
# meant for a release page, not for the git history.
#
#   --print-hash   only download ShiftGlue and print its tree checksum (for whoever moves
#                  SDK_COMMIT in deps.lock to a new commit).
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
. "$ROOT/deps.lock"

PRINT_ONLY=0
[ "${1:-}" = "--print-hash" ] && PRINT_ONLY=1

fail() { printf '\nStopped: %s\n' "$1" >&2; exit 1; }
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }

WORK="$ROOT/tools/deps-archive"
rm -rf "$WORK"
mkdir -p "$WORK/tdu2-deps" "$ROOT/dist"
SDK="$WORK/tdu2-deps/shiftglue-sdk"

echo "Downloading ShiftGlue at $SDK_COMMIT"
git clone --filter=blob:none --no-checkout "$SDK_URL" "$SDK"
git -C "$SDK" fetch --quiet origin "$SDK_COMMIT" 2>/dev/null || true
git -C "$SDK" -c advice.detachedHead=false checkout --quiet --force "$SDK_COMMIT" ||
  fail "ShiftGlue commit $SDK_COMMIT is not at $SDK_URL."
git -C "$SDK" submodule update --init --recursive --depth 1 --jobs 4

tree="$(python3 "$ROOT/scripts/tree_hash.py" "$SDK")"
if [ "$PRINT_ONLY" = 1 ]; then
  echo "SDK_TREE_SHA=$tree"
  rm -rf "$WORK"
  exit 0
fi
[ "$tree" = "$SDK_TREE_SHA" ] ||
  fail "ShiftGlue's files do not match deps.lock (got $tree, expected $SDK_TREE_SHA)."
echo "  ShiftGlue: ok"

echo "Downloading MoltenVK"
curl -fL --progress-bar -o "$WORK/tdu2-deps/MoltenVK-ios.tar" "$MOLTENVK_URL"
[ "$(sha "$WORK/tdu2-deps/MoltenVK-ios.tar")" = "$MOLTENVK_SHA" ] ||
  fail "the MoltenVK download did not match its checksum."
echo "  MoltenVK: ok"

cat > "$WORK/tdu2-deps/README.txt" <<EOF
Build dependencies for the TDU2 iPhone/PC port, unchanged from their sources.

shiftglue-sdk/     $SDK_URL
                   commit $SDK_COMMIT, with its submodules
                   tree checksum $SDK_TREE_SHA (scripts/tree_hash.py)
MoltenVK-ios.tar   $MOLTENVK_URL
                   SHA-256 $MOLTENVK_SHA

Each part keeps its own licence files: shiftglue-sdk/LICENSE (BSD 3-Clause), the folders under
shiftglue-sdk/thirdparty/ (FFmpeg: LGPL 2.1 or later, with its COPYING files; the others MIT,
BSD, zlib, Boost or Apache 2.0), and the LICENSE inside MoltenVK-ios.tar (Apache 2.0).
EOF

OUT="$ROOT/dist/$DEPS_ARCHIVE"
echo "Packing $OUT"
python3 "$ROOT/scripts/pack_tree.py" "$WORK" tdu2-deps "$OUT"
rm -rf "$WORK"
echo
echo "Done: dist/$DEPS_ARCHIVE ($(du -h "$OUT" | cut -f1 | tr -d ' '))"
echo "SHA-256: $(sha "$OUT")"
