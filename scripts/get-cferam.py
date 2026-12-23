#!/usr/bin/env python3
"""Take cferam.000 out of ASUS' own firmware.

    scripts/get-cferam.py OUT [FIRMWARE]

It is the second stage of the router's bootloader. Every image needs it, but it belongs to ASUS and
Broadcom, so it is not part of this repository. FIRMWARE is version 3.0.0.4.386_52334 for the RT-AC86U
as ASUS offers it, .zip or .w. Without it the script downloads it from ASUS (70 MB).
"""

import hashlib
import io
import os
import sys
import urllib.request
import zipfile

from image import CFERAM_SHA256, jffs2_files

URL = ("https://dlcdnets.asus.com/pub/ASUS/wireless/RT-AC86U/"
       "FW_RT-AC86U_300438652334.zip?model=RT-AC86U")


def download():
    print("Downloading ASUS firmware 3.0.0.4.386_52334 for one file in it ...", flush=True)
    request = urllib.request.Request(URL, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(request, timeout=60) as reply:
        return reply.read()


def main():
    if not 2 <= len(sys.argv) <= 3 or sys.argv[1].startswith("-"):
        sys.exit(__doc__.strip())
    out = sys.argv[1]
    try:
        data = open(sys.argv[2], "rb").read() if len(sys.argv) == 3 else download()
    except OSError as e:
        sys.exit(f"Could not get the ASUS firmware: {e}\n"
                 "Download it from ASUS' support page and give its path: build.sh -f FILE")
    if data[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            data = z.read(next(n for n in z.namelist() if n.endswith(".w")))

    # The JFFS2 part ends where the system, a UBI image, begins
    end = data.find(b"UBI#")
    cferam = jffs2_files(data[:end]).get("cferam.000") if end > 0 else None
    if cferam is None or hashlib.sha256(cferam).hexdigest() != CFERAM_SHA256:
        sys.exit("This is not the firmware 3.0.0.4.386_52334 for the RT-AC86U.")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "wb") as f:
        f.write(cferam)
    print(f"cferam.000 is ready, {len(cferam)} bytes, checksum correct")


if __name__ == "__main__":
    main()
