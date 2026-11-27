#!/bin/bash
# tdu2-v4/ios/touch_test/build.sh [SIMULATOR NAME OR UDID]: builds the stand-in app for the
# on-screen controls and installs it in a booted simulator (default: "booted").
set -e
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
cd "$(dirname "$0")"
OUT="${TMPDIR:-/tmp}/tdu2_touch_test/TouchTest.app"; rm -rf "$OUT"; mkdir -p "$OUT"
SDK="$(xcrun --sdk iphonesimulator --show-sdk-path)"
xcrun --sdk iphonesimulator clang++ -std=c++20 -fobjc-call-cxx-cdtors -arch arm64 \
  -mios-simulator-version-min=16.0 -isysroot "$SDK" main.mm ../../src/tdu2_ios_touch.mm \
  -framework UIKit -framework QuartzCore -framework CoreGraphics -framework Metal -framework GameController -framework Foundation \
  -o "$OUT/TouchTest"
cat > "$OUT/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>TouchTest</string>
<key>CFBundleIdentifier</key><string>com.example.tdu2.touchtest</string>
<key>CFBundleName</key><string>TouchTest</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>LSRequiresIPhoneOS</key><true/>
<key>UIRequiresFullScreen</key><true/>
<key>UISupportedInterfaceOrientations</key><array><string>UIInterfaceOrientationLandscapeLeft</string><string>UIInterfaceOrientationLandscapeRight</string></array>
<key>UILaunchScreen</key><dict/>
<key>UIApplicationSceneManifest</key><dict><key>UIApplicationSupportsMultipleScenes</key><false/></dict>
</dict></plist>
PLIST
echo "$OUT"
