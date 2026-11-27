#!/usr/bin/env python3
"""Prints one SHA-256 for a whole folder: every file's path, kind and contents.

  tree_hash.py FOLDER [--exclude NAME ...]

Used to check that the ShiftGlue sources are exactly the pinned ones, whether they were cloned
with git or unpacked from a deps archive. Git's own folders and files (".git") never count, and
neither do empty folders or dates. --exclude skips a top-level entry (build output).
"""
import argparse
import hashlib
import os
import stat
import sys


def entries(root, exclude):
    for folder, dirs, files in os.walk(root):
        rel = os.path.relpath(folder, root)
        keep = []
        for name in dirs:
            if name == ".git" or (rel == "." and name in exclude):
                continue
            path = os.path.join(folder, name)
            if os.path.islink(path):
                files.append(name)  # a link to a folder is hashed as a link
            else:
                keep.append(name)
        dirs[:] = keep
        for name in files:
            if name == ".git" or (rel == "." and name in exclude):
                continue
            path = os.path.join(folder, name)
            yield os.path.relpath(path, root).replace(os.sep, "/"), path


def file_sha(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder")
    parser.add_argument("--exclude", action="append", default=[])
    args = parser.parse_args()
    if not os.path.isdir(args.folder):
        sys.exit(f"{args.folder} is not a folder")
    total = hashlib.sha256()
    for rel, path in sorted(entries(args.folder, set(args.exclude))):
        info = os.lstat(path)
        if stat.S_ISLNK(info.st_mode):
            line = f"link {rel} {os.readlink(path)}"
        elif stat.S_ISREG(info.st_mode):
            kind = "exec" if info.st_mode & stat.S_IXUSR else "file"
            line = f"{kind} {rel} {file_sha(path)}"
        else:
            continue
        total.update(line.encode("utf-8", "surrogateescape") + b"\n")
    print(total.hexdigest())


if __name__ == "__main__":
    main()
