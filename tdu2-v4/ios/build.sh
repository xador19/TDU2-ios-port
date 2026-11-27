#!/bin/bash
# Builds the iOS app and installs it on your own iPhone or iPad (ios/README.md), the way
# Pinyon Shift's iOS port does. Run from anywhere; paths are relative to this kit.
#
#   tdu2-v4/ios/build.sh --team TEAMID [--bundle-id ID] [--install] [--copy-game] [--copy-save DIR]
#
#   --team ID         your Apple Developer team ID (a paid membership)
#   --bundle-id ID    app identifier, unique to your team (default: com.<team>.tdu2)
#   --identity NAME   the signing certificate (default: the first "Apple Development" one)
#   --install         install the app on the connected device
#   --device ID       the device (xcrun devicectl list devices; default: the first available)
#   --copy-game       copy game/ and dlc_installed/ (or, without it, the packages in dlc/)
#                     from the repository folder into the app's Documents (about 8 GB over USB;
#                     the first time only)
#   --copy-save DIR   copy a save folder (a "user" folder, e.g. saves/play/user) into
#                     Documents/user. Copies only: the original stays on this Mac.
#   --jobs N          parallel compile jobs
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"                 # tdu2-v4
KIT="$(cd .. && pwd)"
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"

TEAM="" BUNDLE_ID="" IDENTITY="" DEVICE="" INSTALL=0 COPY_GAME=0 COPY_SAVE="" JOBS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --team) TEAM="$2"; shift 2 ;;
    --bundle-id) BUNDLE_ID="$2"; shift 2 ;;
    --identity) IDENTITY="$2"; shift 2 ;;
    --device) DEVICE="$2"; shift 2 ;;
    --install) INSTALL=1; shift ;;
    --copy-game) COPY_GAME=1; shift ;;
    --copy-save) COPY_SAVE="$2"; shift 2 ;;
    --jobs) JOBS="$2"; shift 2 ;;
    *) echo "unknown option $1 (see the top of ios/build.sh)"; exit 2 ;;
  esac
done
[ -n "$TEAM" ] || { echo "--team TEAMID is required"; exit 2; }
BUNDLE_ID="${BUNDLE_ID:-com.$(echo "$TEAM" | tr 'A-Z' 'a-z').tdu2}"
PRESET=ios-arm64-release
BUILD="$ROOT/out/build/$PRESET"
APP="$BUILD/TDU2.app"
SDK="$KIT/tools/shiftglue-sdk"

# 1. The generator for this Mac: the iOS build runs it if the hooks changed.
if [ ! -x "$SDK/out/mac-arm64/Release/rexglue" ]; then
  (cd "$SDK" && cmake --preset mac-arm64 -DREXGLUE_USE_VULKAN=ON -DREXGLUE_FFX_API_LOADER=OFF >/dev/null &&
   cmake --build --preset mac-arm64-release --target rexglue)
fi

# 2. MoltenVK for iOS: Khronos' build of the release the SDK pins, at the address and with the
# SHA-256 in deps.lock (make_ipa.sh has usually put it here already).
. "$KIT/deps.lock"
if [ ! -f ios/deps/MoltenVK/MoltenVK/dynamic/MoltenVK.xcframework/ios-arm64/MoltenVK.framework/MoltenVK ]; then
  mkdir -p ios/deps
  curl -fL --progress-bar -o ios/deps/MoltenVK-ios.tar "$MOLTENVK_URL"
  [ "$(shasum -a 256 ios/deps/MoltenVK-ios.tar | cut -d' ' -f1)" = "$MOLTENVK_SHA" ] ||
    { rm -f ios/deps/MoltenVK-ios.tar; echo "MoltenVK did not match its checksum in deps.lock" >&2; exit 1; }
  tar -xf ios/deps/MoltenVK-ios.tar -C ios/deps
  rm ios/deps/MoltenVK-ios.tar
fi

# The home-screen icon from the game's own title image (stays on this Mac).
[ -f ios/local-res/AppIcon60x60@3x.png ] || python3 ios/make_icon.py || true

# 3. The app (Ninja; the Xcode generator is far slower on the generated code).
# TDU2_PGO_PROFILE=<file.profdata>: a profile-guided build (the profile from an instrumented
# macOS build's street run: docs/IOS_HANDOFF.md, "Profile-guided build"). Unset: a plain build.
PGO_FLAGS=""
if [ -n "${TDU2_PGO_PROFILE:-}" ]; then
  PGO_FLAGS="-fprofile-instr-use=$TDU2_PGO_PROFILE -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-backend-plugin"
fi
cmake --preset "$PRESET" -DTDU2_IOS_BUNDLE_ID="$BUNDLE_ID" -DREXGLUE_FFX_API_LOADER=OFF \
      -DCMAKE_C_FLAGS="$PGO_FLAGS" -DCMAKE_CXX_FLAGS="$PGO_FLAGS" >/dev/null
cmake --build "$BUILD" --target tdu2 tdu2_TestDrive2_DLL ${JOBS:+-j "$JOBS"}
echo "built $APP"

# 4. The provisioning profile for the app ID with the two kernel entitlements
#    (ios/tdu2.entitlements). Only Xcode can create it; the first time this asks Xcode to,
#    through a one-file project that has the same ID.
find_profile() {
  python3 ios/find_profile.py --app-id "$TEAM.$BUNDLE_ID"
}
PROFILE="$(find_profile || true)"
if [ -z "$PROFILE" ]; then
  echo "no provisioning profile for $TEAM.$BUNDLE_ID yet: asking Xcode to create one"
  STUB="$ROOT/out/build/ios-signing"
  cmake -S ios/signing -B "$STUB" -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DTDU2_IOS_BUNDLE_ID="$BUNDLE_ID" \
        -DTDU2_IOS_TEAM="$TEAM" \
        -DTDU2_IOS_ENTITLEMENTS="$ROOT/ios/tdu2.entitlements" >/dev/null
  xcodebuild -project "$STUB/tdu2_signing.xcodeproj" -target Tdu2Signing \
             -configuration Release -sdk iphoneos -allowProvisioningUpdates -quiet || true
  PROFILE="$(find_profile || true)"
  if [ -z "$PROFILE" ]; then
    echo
    echo "Xcode could not create the profile from the command line. Once, in the Xcode app:"
    echo "  open $STUB/tdu2_signing.xcodeproj"
    echo "  choose the Tdu2Signing scheme and your device, and press Run."
    echo "Then run this script again."
    exit 1
  fi
fi
echo "provisioning profile: $PROFILE"

# 5. Signing: the libraries in Frameworks first, then the app with the profile's identifiers
#    and the kernel entitlements.
if [ -z "$IDENTITY" ]; then
  IDENTITY="$(security find-identity -v -p codesigning | awk -F'"' '/Apple Development/ {print $2; exit}')"
fi
[ -n "$IDENTITY" ] || { echo "no Apple Development certificate: sign in to Xcode first"; exit 1; }
cp "$PROFILE" "$APP/embedded.mobileprovision"
ENTITLEMENTS="$BUILD/tdu2.signing.entitlements"
python3 ios/find_profile.py --entitlements "$PROFILE" --merge ios/tdu2.entitlements \
        > "$ENTITLEMENTS"
for library in "$APP"/Frameworks/*.dylib "$APP"/Frameworks/*.framework; do
  codesign --force --sign "$IDENTITY" --timestamp=none "$library"
done
codesign --force --sign "$IDENTITY" --timestamp=none --entitlements "$ENTITLEMENTS" "$APP"
codesign --verify --deep --strict "$APP"
echo "signed $APP with $IDENTITY"

# 6. The device.
if { [ "$INSTALL" = 1 ] || [ "$COPY_GAME" = 1 ] || [ -n "$COPY_SAVE" ]; } && [ -z "$DEVICE" ]; then
  DEVICE=$(xcrun devicectl list devices --hide-default-columns --columns Identifier --hide-headers \
           --filter "State CONTAINS 'available' OR State CONTAINS 'connected'" 2>/dev/null \
           | head -1 | sed 's/(UDID)//' | tr -d ' ')
  [ -n "$DEVICE" ] || { echo "no device found (USB, unlocked, Developer Mode on; or pass --device ID)"; exit 1; }
fi
if [ "$INSTALL" = 1 ]; then
  xcrun devicectl device install app --device "$DEVICE" "$APP"
fi
copy_to_documents() {
  xcrun devicectl device copy to --device "$DEVICE" --domain-type appDataContainer \
        --domain-identifier "$BUNDLE_ID" --source "$1" --destination "Documents/$2"
}
if [ "$COPY_GAME" = 1 ]; then
  [ -f "$KIT/game/Default.xex" ] || { echo "the disc's files are not in $KIT/game"; exit 1; }
  copy_to_documents "$KIT/game" game
  if [ -d "$KIT/dlc_installed" ]; then
    copy_to_documents "$KIT/dlc_installed" dlc_installed
  elif [ -d "$KIT/dlc" ]; then
    copy_to_documents "$KIT/dlc" dlc   # the packages; the app installs them at its first start
  fi
fi
if [ -n "$COPY_SAVE" ]; then
  copy_to_documents "$COPY_SAVE" user
fi
