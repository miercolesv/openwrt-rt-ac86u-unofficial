#!/usr/bin/env python3
"""Check an RT-AC86U image before it goes onto a router.

    scripts/verify-image.py IMAGE [OPENWRT-BUILD-FOLDER]

Looks at ASUS' trailer, the start partition with bootloader stage, device tree and kernel, and the files
Wi-Fi and updates need. Ends with an error if something required is missing. build.sh runs it.

Needs bcm4908img and unsquashfs: from the build folder (default ~/openwrt-rt-ac86u), or $BCM4908IMG and
$UNSQUASHFS. The device tree is only looked at if dtc and fdtget are installed.
"""

import hashlib
import lzma
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

from image import CFERAM_SHA256, build_tools, extract, jffs2_files, unpack_system

REQUIRED = (
    "lib/modules/{kernel}/brcmfmac.ko",
    "lib/modules/{kernel}/brcmfmac-bca.ko",
    "lib/modules/{kernel}/bcm4908_cpuclock.ko",
    "lib/firmware/brcm/brcmfmac4366c-pcie.asus,rt-ac86u.bin",
    "lib/preinit/25_one_disk",
    "lib/preinit/81_brcmfmac_nvram",
    "lib/upgrade/one-disk.sh",
    "sbin/sysupgrade",
    "usr/sbin/health",
    "usr/sbin/one-disk",
    "usr/sbin/wpad",
    "etc/init.d/cpuclock",
    "etc/init.d/crashlog",
    "etc/init.d/gro_off",
    "www/luci-static",
)

failures = []


def check(ok, what, detail=""):
    print(("  ok    " if ok else "  FAIL  ") + what + (": " + detail if detail else ""))
    if not ok:
        failures.append(what)


def check_trailer(data):
    print("ASUS trailer")
    tail = data[-20 - 64:-20]
    build, extension = struct.unpack_from("<HH", tail, 4)
    product = tail[8:20].split(b"\0")[0].decode(errors="replace")
    check(product == "RT-AC86U", "product", product)
    print(f"        firmware {'.'.join(str(b) for b in tail[0:4])}, build {build}, extension {extension}")


def check_device_tree(dtb, folder):
    if not (shutil.which("dtc") and shutil.which("fdtget")):
        print("  skip  device tree (dtc is not installed)")
        return
    path = os.path.join(folder, "94908.dtb")
    with open(path, "wb") as f:
        f.write(dtb)
    model = subprocess.run(["fdtget", "-t", "s", path, "/", "model"], check=True, capture_output=True).stdout.decode().strip()
    check(model.upper() == "ASUS RT-AC86U", "device tree", model)
    dts = subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dts", path], check=True, capture_output=True).stdout.decode()
    # The bootloader names the slot in use; both must be there, or the system is not found
    check(dts.count('"brcm,bcm4908-firmware"') == 2, "two firmware slots")
    check(len(re.findall(r"pcie@[45]0000 \{", dts)) == 2, "both radios' PCIe links")


def check_kernel(lz):
    # 20 bytes of Broadcom header, then LZMA with a 13 byte header whose length is wrong
    kernel = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(lz[0x14:0x19] + b"\xff" * 8 + lz[0x14 + 13:])
    start = kernel.find(b"Linux version ")
    version = kernel[start:kernel.find(b" ", start + 14)].decode(errors="replace") if start >= 0 else ""
    check(start >= 0, "kernel", version)
    check(b"brcm,bcm4908-pcie" in kernel, "PCIe driver in the kernel")
    check(b"RT-AC86U ONEDISK" in kernel, "one-disk layout in the kernel")


def main():
    if len(sys.argv) < 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__.strip())
    image = sys.argv[1]
    bcm4908img, unsquashfs = build_tools(sys.argv[2] if len(sys.argv) > 2 else "~/openwrt-rt-ac86u")

    with open(image, "rb") as f:
        data = f.read()
    print(f"{image}\n  {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}\n")
    check_trailer(data)

    with tempfile.TemporaryDirectory() as folder:
        print("\nStart partition")
        raw = extract(bcm4908img, image, "bootfs")
        files = jffs2_files(raw)
        for name in ("1-openwrt", "94908.dtb", "cferam.000", "vmlinux.lz"):
            check(name in files, name)
        check(hashlib.sha256(files.get("cferam.000", b"")).hexdigest() == CFERAM_SHA256, "cferam.000 is ASUS' own, unchanged")
        # Updates look for this, unpacked, before they accept an image (/lib/upgrade/one-disk.sh)
        check(b"rt-ac86u-one-disk\0" in raw, "one-disk mark for updates")
        if "94908.dtb" in files:
            check_device_tree(files["94908.dtb"], folder)
        if "vmlinux.lz" in files:
            check_kernel(files["vmlinux.lz"])

        print("\nSystem")
        root = os.path.join(folder, "root")
        check(unpack_system(unsquashfs, bcm4908img, image, root), "system unpacks")
        modules = os.path.join(root, "lib/modules")
        kernel = os.listdir(modules)[0] if os.path.isdir(modules) else ""
        for name in REQUIRED:
            name = name.format(kernel=kernel)
            check(os.path.lexists(os.path.join(root, name)), name)
        version = os.path.join(root, "etc/port-version")
        check(os.path.isfile(version), "version", open(version).read().strip() if os.path.isfile(version) else "")

    print()
    if failures:
        sys.exit("FAILED: " + ", ".join(failures))
    print("All checks passed.")


if __name__ == "__main__":
    main()
