"""The virtual RT-AC86U: its flash, and QEMU running the image that is in it.

The flash is a piece of the emulator's memory, and that memory is a file. So the flash survives a restart,
and can be read and written from outside while the router is off.
"""

import atexit
import os
import re
import select
import subprocess
import sys
import time
import zlib

WORK = os.path.realpath(os.environ["WORK"])

BLOCK = 0x20000
SLOT_SIZE = 0x5F00000
SLOT = {1: 0x100000, 2: 0x6000000}
MISC2 = 0xC700000
SYSTEM = 0x800000               # where the system begins in an image, and in a slot after an update
DISK_MARK = 0x2800000           # patch 0049, from the start of the slot

FLASH_SIZE = 0x10000000
FLASH = 0x20000000              # place of the flash in the memory file, address 0x60000000 (device-tree.py)
CHIP = 0x30000000               # place of the second chip, which brings files into the router
CHIP_HALF = 0x2000000
BAD_BLOCKS = (0x1100000, 0x6900000, 0x9000000, 0xC800000)      # as in fake-nand.patch


def read(name):
    with open(os.path.join(WORK, name), "rb") as f:
        return f.read()


def without_mark(image):
    """The image as if it were from before the one-disk layout, otherwise valid."""
    mark = b"rt-ac86u-one-disk"
    if mark not in image:
        sys.exit("the image has no one-disk mark")
    body = image[:-20].replace(mark, b"x" * len(mark))
    # Broadcom's trailer: the checksum comes first
    return body + (zlib.crc32(body) ^ 0xFFFFFFFF).to_bytes(4, "little") + image[-16:]


class Flash:
    def __init__(self, path):
        self.path = path
        self.files = ()
        self.copy_command = ""

    def clear(self):
        """A new chip, everything erased."""
        with open(self.path, "wb") as f:
            f.truncate(1 << 30)
        self.erase(0, FLASH_SIZE)

    def erase(self, at, size):
        with open(self.path, "r+b") as f:
            f.seek(FLASH + at)
            f.write(b"\xff" * size)

    def write(self, at, data):
        """Like the bootloader and mtd: a bad block is left out, the rest moves on."""
        with open(self.path, "r+b") as f:
            for i in range(0, len(data), BLOCK):
                while at in BAD_BLOCKS:
                    at += BLOCK
                f.seek(FLASH + at)
                f.write(data[i:i + BLOCK])
                at += BLOCK

    def rescue_upload(self, slot, firmware, number=0):
        """What the rescue mode does: clear a slot and write the image.

        It puts the system 1 MiB further back than it is in the image, seen on the real router.
        NUMBER is the counter in the name of "cferam.000"; the bootloader starts the slot with the higher one.
        """
        if number:
            firmware = renumber(firmware, number)
        system = firmware.find(b"UBI#")
        self.erase(SLOT[slot], SLOT_SIZE)
        self.write(SLOT[slot], firmware[:system])
        self.write(SLOT[slot] + system + 0x100000, firmware[system:])

    def bring(self, *files):
        """Put one or two files into the second chip. "copy_command" copies them to /tmp/0.bin and 1.bin."""
        self.files = files
        self.copy_command = "m=$(sed -n 's/^mtd\\([0-9]*\\):.*\"image\"$/\\1/p' /proc/mtd)"
        with open(self.path, "r+b") as f:
            for i, data in enumerate(files):
                assert len(data) <= CHIP_HALF
                f.seek(CHIP + i * CHIP_HALF)
                f.write(data)
                self.copy_command += (f"; dd if=/dev/mtdblock$m bs={BLOCK} skip={i * CHIP_HALF // BLOCK} 2>/dev/null"
                                      f" | head -c {len(data)} > /tmp/{i}.bin")

    def copy_from(self, other):
        """Only the flash: nothing else survives when a router is switched off."""
        self.clear()
        with open(other, "rb") as source, open(self.path, "r+b") as f:
            source.seek(FLASH)
            f.seek(FLASH)
            f.write(source.read(FLASH_SIZE))


def renumber(firmware, number):
    """Change "cferam.000" in the JFFS2 of the start partition, with the checksum of the name."""
    data = bytearray(firmware)
    name = data.index(b"cferam.000")
    node = name - 40
    assert data[node:node + 2] == b"\x85\x19" and data[node + 28] == 10, "not a JFFS2 directory entry"
    data[name + 7:name + 10] = b"%03d" % number
    checksum = zlib.crc32(bytes(data[name:name + 10]), 0xFFFFFFFF) ^ 0xFFFFFFFF
    data[node + 36:node + 40] = checksum.to_bytes(4, "little")
    return bytes(data)


class Router:
    """The running router. Commands go through its serial console."""

    def __init__(self, flash, slot=2):
        self.text = ""          # what came since the last command
        self.status = None      # exit code of the last command, None if it did not end
        self.count = 0
        self.log = open(flash.path + ".log", "a")
        self.qemu = subprocess.Popen(
            ["qemu-system-aarch64", "-machine", "virt,gic-version=2,memory-backend=m",
             "-object", f"memory-backend-file,id=m,size=1G,mem-path={flash.path},share=on",
             "-cpu", "cortex-a53", "-smp", "2", "-m", "1024", "-nographic", "-net", "none", "-no-reboot",
             "-dtb", f"{WORK}/slot{slot}.dtb", "-kernel", f"{WORK}/Image",
             "-append", "console=ttyAMA0 swiotlb=noforce"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        os.set_blocking(self.qemu.stdout.fileno(), False)
        atexit.register(self.off)

    def off(self):
        """Pull the plug."""
        if self.qemu.poll() is None:
            self.qemu.kill()
            self.qemu.wait()

    def read(self):
        if select.select([self.qemu.stdout], [], [], 0.2)[0]:
            new = (self.qemu.stdout.read() or b"").decode(errors="replace")
            self.text += new.replace("\r", "")
            self.log.write(new)
            self.log.flush()

    def wait_for(self, pattern, seconds):
        end = time.time() + seconds
        while True:
            off = self.qemu.poll() is not None
            self.read()
            found = re.search(pattern, self.text, re.S)
            if found or off or time.time() > end:
                return found

    def wait_off(self, seconds):
        """True if the router ends by itself, by a restart or shutdown."""
        end = time.time() + seconds
        while time.time() < end and self.qemu.poll() is None:
            self.read()
        self.read()
        return self.qemu.poll() is not None

    def send(self, text):
        self.qemu.stdin.write(text.encode())
        self.qemu.stdin.flush()

    def login(self, seconds=180):
        if not self.wait_for("Please press Enter", seconds):
            return False
        time.sleep(1)
        self.send("\n")
        return bool(self.wait_for(r"root@[^\n]*# ", 30))

    def sh(self, command, seconds=180):
        """Run a command, return its output.

        Every command has its own number around its output, so an answer that comes late, after its time was
        up, is never taken for that of a later command. The quotes keep the typed line from matching.
        """
        self.count += 1
        n = self.count
        self.text = ""
        self.send(f'echo "<"{n}">"; {command}; echo "<"$?.{n}">"\n')
        found = self.wait_for(rf"<{n}>\n(.*?)\n?<(\d+)\.{n}>", seconds)
        if not found:
            self.status = None
            self.send("\x03")
            return "NO ANSWER\n" + self.text[-3000:]
        self.status = int(found[2])
        return found[1]
