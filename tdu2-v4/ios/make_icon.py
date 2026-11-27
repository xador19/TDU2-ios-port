#!/usr/bin/env python3
"""The iOS app icon from the game's own title image (ios/README.md).

Extracts the 64x64 title image from game/Default.xex with ShiftGlue's tool
(`rexglue init achievements`, which also writes the achievement icons) into
out/ios-icon, then scales it to the home-screen sizes in ios/local-res.
Both folders stay on this Mac: the image is game data from your disc.

  python3 ios/make_icon.py [--xex PATH]
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent          # tdu2-v4
KIT = ROOT.parent
REXGLUE = KIT / "tools" / "shiftglue-sdk" / "out" / "mac-arm64" / "Release" / "rexglue"
WORK = ROOT / "out" / "ios-icon"
OUTPUT = ROOT / "ios" / "local-res"
# File name -> pixels: iPhone 60 pt at 2x and 3x, iPad 76 pt at 2x, iPad Pro
# 83.5 pt at 2x (CFBundleIconFiles in ios/Info.plist.in).
SIZES = {
    "AppIcon60x60@2x.png": 120,
    "AppIcon60x60@3x.png": 180,
    "AppIcon76x76@2x~ipad.png": 152,
    "AppIcon83.5x83.5@2x~ipad.png": 167,
}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--xex", type=Path, default=KIT / "game" / "Default.xex")
    args = parser.parse_args()
    if not args.xex.is_file():
        print(f"{args.xex} is missing: is missing")
        return 1
    if not REXGLUE.is_file():
        print(f"{REXGLUE} is missing: build the SDK's mac-arm64-release rexglue first")
        return 1
    WORK.mkdir(parents=True, exist_ok=True)
    xex = str(args.xex.resolve())
    subprocess.run([str(REXGLUE), "init", "--project-name", "ios-icon", "--xex-path", xex,
                    "achievements", xex, str(WORK)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    title = WORK / "icons" / "title.png"
    if not title.is_file():
        print("the game has no title image")
        return 1
    OUTPUT.mkdir(parents=True, exist_ok=True)
    for name, size in SIZES.items():
        shutil.copyfile(title, OUTPUT / name)
        subprocess.run(["sips", "-z", str(size), str(size), str(OUTPUT / name)],
                       check=True, stdout=subprocess.DEVNULL)
    print(f"app icons in {OUTPUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
