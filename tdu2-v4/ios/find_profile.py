#!/usr/bin/env python3
"""Provisioning profile helpers for ios/build.sh.

  find_profile.py --app-id TEAM.BUNDLE_ID
      prints the newest unexpired profile Xcode made for that app ID that grants
      the kernel entitlements in ios/tdu2.entitlements, or exits 1.

  find_profile.py --entitlements PROFILE --merge FILE
      prints the entitlements to sign the app with: the profile's identifiers
      and get-task-allow, and the entitlements in FILE (which the profile must
      grant).
"""

import argparse
import datetime
import plistlib
import subprocess
import sys
from pathlib import Path

PROFILE_FOLDERS = (
    Path.home() / "Library/Developer/Xcode/UserData/Provisioning Profiles",
    Path.home() / "Library/MobileDevice/Provisioning Profiles",
)
REQUIRED = (
    "com.apple.developer.kernel.extended-virtual-addressing",
    "com.apple.developer.kernel.increased-memory-limit",
)
SIGNING_KEYS = (
    "application-identifier",
    "com.apple.developer.team-identifier",
    "get-task-allow",
)


def decode(path: Path) -> dict:
    data = subprocess.run(["security", "cms", "-D", "-i", str(path)],
                          capture_output=True, check=True).stdout
    return plistlib.loads(data)


def find(app_id: str) -> Path | None:
    now = datetime.datetime.now(datetime.timezone.utc)
    best = None
    for folder in PROFILE_FOLDERS:
        for path in folder.glob("*.mobileprovision"):
            try:
                profile = decode(path)
            except (subprocess.CalledProcessError, plistlib.InvalidFileException):
                continue
            entitlements = profile.get("Entitlements", {})
            expires = profile.get("ExpirationDate")
            if expires and expires.tzinfo is None:
                expires = expires.replace(tzinfo=datetime.timezone.utc)
            if (entitlements.get("application-identifier") != app_id
                    or not expires or expires <= now
                    or not all(entitlements.get(key) for key in REQUIRED)):
                continue
            if best is None or expires > best[0]:
                best = (expires, path)
    return best[1] if best else None


def merged(profile_path: Path, extra_path: Path) -> bytes:
    granted = decode(profile_path).get("Entitlements", {})
    extra = plistlib.loads(extra_path.read_bytes())
    missing = [key for key in extra if key not in granted]
    if missing:
        raise SystemExit(f"{profile_path.name} does not grant {', '.join(missing)}")
    result = {key: granted[key] for key in SIGNING_KEYS if key in granted}
    result.update(extra)
    return plistlib.dumps(result)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--app-id")
    parser.add_argument("--entitlements", type=Path)
    parser.add_argument("--merge", type=Path)
    args = parser.parse_args()
    if args.app_id:
        path = find(args.app_id)
        if not path:
            return 1
        print(path)
        return 0
    if args.entitlements and args.merge:
        sys.stdout.buffer.write(merged(args.entitlements, args.merge))
        return 0
    parser.error("pass --app-id, or --entitlements with --merge")
    return 2


if __name__ == "__main__":
    sys.exit(main())
