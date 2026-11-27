#!/usr/bin/env python3
"""Packs a folder into a .tar.gz the same way every time.

  pack_tree.py BASE FOLDER OUT.tar.gz

Packs BASE/FOLDER as FOLDER/... Entries are sorted, dates and owners are zeroed and git's own
folders (".git") are left out, so the same files always give the same archive.
"""
import gzip
import os
import stat
import sys
import tarfile


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    base, folder, out = sys.argv[1:]
    paths = []
    for current, dirs, files in os.walk(os.path.join(base, folder)):
        dirs[:] = sorted(d for d in dirs if d != ".git")
        for name in dirs:
            path = os.path.join(current, name)
            if os.path.islink(path):
                paths.append(path)
        dirs[:] = [d for d in dirs if not os.path.islink(os.path.join(current, d))]
        paths.extend(os.path.join(current, f) for f in files if f != ".git")
    paths.sort(key=lambda p: os.path.relpath(p, base).replace(os.sep, "/"))

    with open(out, "wb") as raw:
        with gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=6, mtime=0) as packed:
            with tarfile.open(fileobj=packed, mode="w", format=tarfile.PAX_FORMAT) as tar:
                for path in paths:
                    info = tar.gettarinfo(path, arcname=os.path.relpath(path, base).replace(os.sep, "/"))
                    info.uid = info.gid = 0
                    info.uname = info.gname = ""
                    info.mtime = 0
                    info.pax_headers = {}
                    if info.islnk():  # a hard link: store it as its own file
                        info.type = tarfile.REGTYPE
                        info.linkname = ""
                        info.size = os.lstat(path).st_size
                    if info.isreg():
                        info.mode = 0o755 if os.lstat(path).st_mode & stat.S_IXUSR else 0o644
                        with open(path, "rb") as handle:
                            tar.addfile(info, handle)
                    elif info.issym():
                        info.mode = 0o777
                        tar.addfile(info)


if __name__ == "__main__":
    main()
