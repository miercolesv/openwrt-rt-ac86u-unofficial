"""Reading RT-AC86U firmware images: the parts verify-image.py, compare-images.py and get-cferam.py share."""

import os
import shutil
import struct
import subprocess
import sys
import zlib

# Second stage of ASUS' bootloader, from their firmware 3.0.0.4.386_52334. It holds the rescue mode and is in
# every image unchanged.
CFERAM_SHA256 = "6427360d3e10d507da1195ccfe1c8343fd8c187b068e1d1011f5f59945bc4b12"

# Closed files of Broadcom and ASUS below /lib/firmware that OpenWrt does not have, see get-firmware.py
CLOSED_FILES = {
    # ASUS' programs for the four cores of the packet engine, and what they expect in its memory at the start
    "ac86u-runner/fw_A.bin": "2c15f2ebfbe24ec0c422bc3b3e87f7f5d28246e25c49edbf20150d582bee931f",
    "ac86u-runner/fw_B.bin": "6fd6971aeb1da1420a457cc3386b9349a1a68aa29d1572033ccee936dc2cab48",
    "ac86u-runner/fw_C.bin": "34152f0245ebbea903e8a712476bf71afb3a33d353c4758814f558db99af1930",
    "ac86u-runner/fw_D.bin": "e2e995933ca7f04fb873a1ad25eb08e3e5401f9227611b27aa344057bcf9e917",
    "ac86u-runner/state.bin": "448d639d207c50a010dcc3aed9db331ac6386e73857b1cd19d707bf0595d6a8b",
    # Broadcom's radio firmware 10.10.122.20 from ASUS' GT-AC2900, with WPA3 added (openwrt/radio-wpa3)
    "brcm/brcmfmac4366c-pcie.asus,rt-ac86u-pci1.bin": "467bc65e6a2e077c205e543a8e1e57ac244d1413ccee902fc79601b5fb2d8977",
}

BLOCK = 0x20000


def tool(env, *candidates):
    """Path of a program: from the variable ENV, or the first candidate that exists."""
    if os.environ.get(env):
        return os.environ[env]
    for c in candidates:
        if c and (os.path.isfile(c) or shutil.which(c)):
            return c
    sys.exit(f"{env}: program not found (set ${env})")


def build_tools(tree):
    """bcm4908img and unsquashfs from an OpenWrt build folder."""
    hostbin = os.path.join(os.path.expanduser(tree), "staging_dir/host/bin")
    return (tool("BCM4908IMG", os.path.join(hostbin, "bcm4908img")),
            tool("UNSQUASHFS", os.path.join(hostbin, "unsquashfs4"), "unsquashfs"))


def extract(bcm4908img, image, part):
    """One part of an image: "bootfs", "rootfs" or "firmware"."""
    return subprocess.run([bcm4908img, "extract", "-i", image, "-t", part], check=True, capture_output=True).stdout


def jffs2_files(img):
    """{path: bytes} of a little-endian JFFS2 image, plain or packed with zlib."""
    dirents, inodes, off = {}, {}, 0
    while off + 12 <= len(img):
        magic, ntype, tlen, _ = struct.unpack_from("<HHII", img, off)
        if magic != 0x1985 or tlen < 12:
            off += 4
            continue
        if ntype == 0xE001:
            pino, ver, ino, _, nsize, typ = struct.unpack_from("<IIIIBB", img, off + 12)
            name = img[off + 40:off + 40 + nsize].decode()
            if (pino, name) not in dirents or dirents[(pino, name)][0] < ver:
                dirents[(pino, name)] = (ver, ino, typ)
        elif ntype == 0xE002:
            ino, ver = struct.unpack_from("<II", img, off + 12)
            doff, csize, dsize, compr = struct.unpack_from("<IIIB", img, off + 44)
            data = img[off + 68:off + 68 + csize]
            if compr == 6:
                data = zlib.decompress(data)
            elif compr == 1:
                data = b"\0" * dsize
            inodes.setdefault(ino, []).append((ver, doff, data))
        off += (tlen + 3) & ~3

    names = {ino: (pino, name) for (pino, name), (_, ino, _) in dirents.items()}

    def path(ino):
        pino, name = names[ino]
        return name if pino == 1 else path(pino) + "/" + name

    files = {}
    for _, ino, typ in dirents.values():
        if ino == 0 or typ == 4:
            continue
        buf = bytearray()
        for _, doff, data in sorted(inodes.get(ino, [])):
            buf[doff:doff + len(data)] = data
        files[path(ino)] = bytes(buf)
    return files


def ubi_volume0(img):
    """Contents of the first volume of a UBI image: the squashfs with the system."""
    lebs = {}
    for off in range(0, len(img), BLOCK):
        if img[off:off + 4] != b"UBI#":
            continue
        vid_off, data_off = struct.unpack_from(">II", img, off + 16)
        if img[off + vid_off:off + vid_off + 4] != b"UBI!":
            continue
        vol_id, lnum = struct.unpack_from(">II", img, off + vid_off + 8)
        if vol_id == 0:
            lebs[lnum] = img[off + data_off:off + BLOCK]
    return b"".join(lebs[n] for n in sorted(lebs))


def unpack_system(unsquashfs, bcm4908img, image, folder):
    """Unpack the router's root filesystem into FOLDER, which must not exist yet."""
    sqfs = folder + ".squashfs"
    with open(sqfs, "wb") as f:
        f.write(ubi_volume0(extract(bcm4908img, image, "rootfs")))
    # Without root it cannot restore owners and says so with its exit code: judge by the result
    subprocess.run([unsquashfs, "-no-xattrs", "-q", "-d", folder, sqfs],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return os.path.isdir(os.path.join(folder, "etc"))
