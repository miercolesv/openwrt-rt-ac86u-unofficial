#!/usr/bin/env python3
"""List every file that differs between two RT-AC86U images.

    scripts/compare-images.py OLD.bin NEW.bin [OPENWRT-BUILD-FOLDER]

A quick way to see that a new image changes only what it was meant to change. Needs the same programs as
verify-image.py.
"""

import hashlib
import os
import sys
import tempfile

from image import build_tools, extract, jffs2_files, unpack_system


def contents(image, folder, bcm4908img, unsquashfs):
    """{path: fingerprint} of everything in an image."""
    found = {"start partition: " + name: hashlib.sha256(data).hexdigest()
             for name, data in jffs2_files(extract(bcm4908img, image, "bootfs")).items()}
    if not unpack_system(unsquashfs, bcm4908img, image, folder):
        sys.exit(f"{image}: the system does not unpack")
    for base, dirs, files in os.walk(folder):
        for name in files + [d for d in dirs if os.path.islink(os.path.join(base, d))]:
            path = os.path.join(base, name)
            if os.path.islink(path):
                value = "-> " + os.readlink(path)
            elif os.path.isfile(path):
                with open(path, "rb") as f:
                    value = f"{os.stat(path).st_mode:o} " + hashlib.sha256(f.read()).hexdigest()
            else:
                value = "device"
            found["/" + os.path.relpath(path, folder)] = value
    return found


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__.strip())
    tools = build_tools(sys.argv[3] if len(sys.argv) > 3 else "~/openwrt-rt-ac86u")
    with tempfile.TemporaryDirectory() as folder:
        old = contents(sys.argv[1], os.path.join(folder, "old"), *tools)
        new = contents(sys.argv[2], os.path.join(folder, "new"), *tools)
    print(f"{len(old)} and {len(new)} files")
    differences = [name for name in sorted(old.keys() | new.keys()) if old.get(name) != new.get(name)]
    for name in differences:
        print("removed " if name not in new else "added   " if name not in old else "changed ", name)
    if not differences:
        print("no difference")


if __name__ == "__main__":
    main()
