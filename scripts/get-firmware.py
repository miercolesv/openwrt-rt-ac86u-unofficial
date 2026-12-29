#!/usr/bin/env python3
"""Get the closed files for 160 MHz and hardware NAT.

    scripts/get-firmware.py FOLDER [IMAGE]

They belong to Broadcom and ASUS, so they are not part of this repository. They are in the released images, so
this takes them from there: IMAGE, or the release named below, which it downloads (17 MB). The checksum of every
file is compared. FOLDER then holds the files, named as in the router's /lib/firmware.
"""

import hashlib
import os
import subprocess
import sys
import tempfile
import urllib.request

from image import CLOSED_FILES, tool, ubi_volume0

RELEASE = "v0.9.3-beta.2"
URL = ("https://github.com/miercolesv/openwrt-rt-ac86u-unofficial/releases/download/"
       f"{RELEASE}/openwrt-unofficial-rt-ac86u-{RELEASE}.bin")


def checksum(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def complete(folder):
    paths = {os.path.join(folder, name): want for name, want in CLOSED_FILES.items()}
    return all(os.path.isfile(path) and checksum(path) == want for path, want in paths.items())


def download():
    print(f"Downloading the image {RELEASE} for the closed files in it ...", flush=True)
    with urllib.request.urlopen(URL, timeout=60) as reply:
        return reply.read()


def main():
    if not 2 <= len(sys.argv) <= 3 or sys.argv[1].startswith("-"):
        sys.exit(__doc__.strip())
    out = sys.argv[1]
    if len(sys.argv) == 2 and complete(out):
        print("The closed files are here already")
        return
    unsquashfs = tool("UNSQUASHFS", "unsquashfs")
    try:
        data = open(sys.argv[2], "rb").read() if len(sys.argv) == 3 else download()
    except OSError as e:
        sys.exit(f"Could not get the image: {e}\nDownload {URL}\nand give its path: build.sh -i FILE")

    start = data.find(b"UBI#")
    if start < 0:
        sys.exit("This is not an image of this port.")
    with tempfile.TemporaryDirectory() as folder:
        packed, root = os.path.join(folder, "system"), os.path.join(folder, "root")
        with open(packed, "wb") as f:
            f.write(ubi_volume0(data[start:]))
        # Without root it cannot restore owners and says so with its exit code: judge by the result
        subprocess.run([unsquashfs, "-no-xattrs", "-q", "-d", root, packed, "lib/firmware"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        found = os.path.join(root, "lib/firmware")
        if not complete(found):
            sys.exit(f"This image does not have the files. It must be {RELEASE} or a later one with the same files.")
        for name in CLOSED_FILES:
            path = os.path.join(out, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(os.path.join(found, name), "rb") as f, open(path, "wb") as g:
                g.write(f.read())
    print(f"{len(CLOSED_FILES)} closed files are ready, checksums correct")


if __name__ == "__main__":
    main()
