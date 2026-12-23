#!/usr/bin/env python3
"""One test in the virtual router: case.py NAME. run.sh starts it, README.md says what each case is."""

import hashlib
import json
import os
import re
import signal
import sys
import time

from vm import DISK_MARK, FLASH_SIZE, MISC2, SLOT, SYSTEM, WORK, Flash, Router, read, without_mark

PLAIN = (60, 66)        # MB for settings and packages, on the real router 63
ONE_DISK = (140, 188)   # on the real router 163
READY = f"{WORK}/setup.done"    # the flash after the case "setup", where most others begin

name = sys.argv[1]
flash = Flash(f"{WORK}/{name}.ram")
begin = time.time()
passed = True
# From "timeout" in run.sh. Leaving this way also ends QEMU
signal.signal(signal.SIGTERM, lambda *_: give_up("in time", "took too long"))


# --- helpers -------------------------------------------------------------------------------

def say(text):
    print(f"[{name} {time.time() - begin:3.0f}s] {text}", flush=True)


def check(what, good, detail=""):
    global passed
    if good:
        say(f"ok   {what}")
    else:
        passed = False
        say(f"BAD  {what}\n{str(detail)[-2000:]}")
    return good


def give_up(what, detail):
    check(what, False, detail)
    say("FAILED")
    sys.exit(1)


def start(slot=2, finish=True):
    router = Router(flash, slot)
    if not router.login():
        give_up("starts", router.text)
    router.sh("dmesg -n 1")
    if finish:
        # The test kernel has no nftables, and the firewall's script waits for it for ever. Without it the
        # start goes on to its last step, which makes the settings permanent
        out = router.sh('while [ "$(readlink /overlay/.fs_state)" != 2 ]; do '
                        "kill $(pgrep -f S19firewall) 2>/dev/null; sleep 1; done", 300)
        if router.status != 0:
            give_up("the start finishes", out + "\nStill running:\n" + router.sh("ps w | grep -v '\\['", 60))
    return router


def fetch(router):
    """Copy the files from flash.bring() into the running router, as /tmp/0.bin and /tmp/1.bin."""
    router.sh(flash.copy_command, 120)
    for i, data in enumerate(flash.files):
        out = router.sh(f"sha256sum /tmp/{i}.bin")
        if hashlib.sha256(data).hexdigest() not in out:
            give_up(f"file {i} arrives", out)


def check_disk(router, what, size):
    out = router.sh("df -k /overlay; grep ' /overlay ' /proc/mounts")
    found = re.search(r" (\d+) +\d+ +\d+ +\d+% /overlay", out)
    mb = int(found[1]) / 1024 if found else 0
    check(f"{what}: {mb:.0f} MB for settings and packages", size[0] < mb < size[1] and "/overlay ubifs rw" in out, out)


def make_settings(router):
    router.sh("uci set system.@system[0].hostname=Proof; uci set system.cpuclock.mhz=2000; uci commit system; "
              "echo kept > /etc/config/proof; touch /root/not-a-setting; sync")


def settings(router):
    return router.sh("uci get system.@system[0].hostname; uci get system.cpuclock.mhz; cat /etc/config/proof; ls /root")


def check_kept(router):
    out = settings(router)
    check("settings are kept, and the CPU's speed of 2000", out.split()[:3] == ["Proof", "2000", "kept"], out)


def check_new(router):
    """What a router without settings must look like."""
    out = router.sh("uci get system.cpuclock.mhz")
    check("the CPU's speed is set to 1800", out == "1800", out)
    version = router.sh("cat /etc/port-version")
    out = router.sh("ubus call system board")
    try:
        description = json.loads(out)["release"]["description"]
    except (ValueError, KeyError):
        description = ""
    check(f"it calls itself: {description}", version and f"(unofficial RT-AC86U port {version})" in description, out)


def check_health(router):
    """There are no radios here. Everything else must be good, but for the speed, which cannot be set here."""
    out = router.sh("health", 300)
    bad = re.findall(r"^  BAD   (.*)$", out, re.M)
    status = router.status
    mhz = router.sh("uci get system.cpuclock.mhz")
    if mhz != "1800":
        bad = [b for b in bad if not b.startswith("CPU at 1800 MHz, not")]
    good = bad == ["radio 0 was not found", "radio 1 was not found"] and "problem(s) found." in out
    check('"health" misses the two radios and nothing else', good and status == 1, out)


def accepts(router, file):
    """What LuCI asks before it installs an image."""
    out = router.sh(f"ubus -t 120 call system validate_firmware_image '{{\"path\":\"{file}\"}}'", 150)
    try:
        return json.loads(out)["valid"], out
    except (ValueError, KeyError):
        return None, out


def update(router, command):
    router.text = ""
    # It answers 0 before the real work begins, so only an error is an end
    router.send(f'{command} || echo "<"ended $?">"\n')
    end = time.time() + 420
    while time.time() < end and router.qemu.poll() is None and not re.search(r"<ended \d+>", router.text):
        router.read()
    router.read()
    good = router.qemu.poll() is not None and "sysupgrade successful" in router.text
    if not good:
        give_up("the update finishes and restarts", router.text)
    check("the update finishes and restarts", True)


def shut_down(router, command="poweroff"):
    router.text = ""
    router.send(command + "\n")
    check(f'"{command}" ends', router.wait_off(120), router.text)
    router.off()


# --- cases ---------------------------------------------------------------------------------

def setup():
    """A new router, then one disk. Its flash is the start of most other cases."""
    flash.clear()
    flash.rescue_upload(1, OTHER, 7)
    flash.rescue_upload(2, NEW, 8)
    flash.bring(IMAGE, without_mark(IMAGE))
    router = start()
    out = router.sh("cat /proc/mtd")
    # 9 MiB, and here one block more because the first after them is bad
    check("the flash is divided as on the real router", re.search(r'009[02]0000 00020000 "bootfs"', out), out)
    check_disk(router, "plain layout", PLAIN)
    check_new(router)
    check_health(router)
    fetch(router)
    valid, out = accepts(router, "/tmp/0.bin")
    check("LuCI would accept the image", valid is True, out)
    valid, out = accepts(router, "/tmp/1.bin")
    check("and one from before the one-disk layout, as there is no such disk yet", valid is True, out)
    out = router.sh("one-disk setup /tmp/1.bin")
    check('"one-disk setup" refuses that one', router.status == 1 and "does not know" in out, out)

    make_settings(router)
    update(router, "one-disk setup /tmp/0.bin")
    router = start()
    check_disk(router, "one disk", ONE_DISK)
    check_kept(router)
    check_health(router)
    out = router.sh("one-disk")
    check('"one-disk" says so', out.startswith("One disk:"), out)
    out = router.sh("cat /sys/class/ubi/ubi0_*/name")
    check("no second disk beside the system", "rootfs_data" not in out, out)
    out = spare_rescue(router)
    check("the other slot still has its rescue mode", "cferam.007" in out, out)
    shut_down(router)
    Flash(READY + ".new").copy_from(flash.path)
    os.replace(READY + ".new", READY)


def spare_rescue(router):
    return router.sh("dd if=/dev/mtd$(sed -n 's/^mtd\\([0-9]*\\):.*\"backup\"$/\\1/p' /proc/mtd) bs=131072 count=64 "
                     "2>/dev/null | tr -c 'a-z0-9.' '\\n' | grep 'cferam\\.[0-9]' | sort -u")


def plain():
    """Update and factory reset for those who do not switch to one disk."""
    flash.clear()
    flash.rescue_upload(1, OTHER, 7)
    flash.rescue_upload(2, NEW, 8)
    flash.bring(IMAGE)
    router = start()
    make_settings(router)
    fetch(router)
    update(router, "sysupgrade /tmp/0.bin")
    router = start()
    check_disk(router, "still the plain layout", PLAIN)
    check_kept(router)
    check_health(router)
    shut_down(router, "factoryreset -y -r")
    router = start()
    check_disk(router, "and after a factory reset", PLAIN)
    check("the settings are gone", "kept" not in settings(router), settings(router))
    check_new(router)


def from_old():
    """Update from an image without the one-disk layout."""
    flash.clear()
    flash.rescue_upload(1, OLD, 7)
    flash.rescue_upload(2, OLD, 8)
    flash.bring(IMAGE)
    router = start()
    check_disk(router, "the old image starts", PLAIN)
    make_settings(router)
    fetch(router)
    update(router, "sysupgrade /tmp/0.bin")
    router = start()
    check_disk(router, "still the plain layout", PLAIN)
    check_kept(router)
    check_health(router)


def asus():
    """A first install: ASUS firmware in the other slot and its files in misc2."""
    firmware = read("fw-asus")
    flash.clear()
    flash.rescue_upload(1, firmware)
    flash.write(MISC2, firmware[:0x300000])     # anything that is not ours
    flash.rescue_upload(2, NEW)
    flash.bring(IMAGE)
    router = start()
    check_disk(router, "starts next to the ASUS firmware", PLAIN)
    check_new(router)
    check_health(router)
    fetch(router)
    update(router, "one-disk setup /tmp/0.bin")
    router = start()
    check_disk(router, "one disk", ONE_DISK)
    out = spare_rescue(router)
    check("the rescue mode of the ASUS firmware is still in the other slot", "cferam.0" in out, out)


def ready():
    flash.copy_from(READY)
    flash.bring(IMAGE)


def again():
    """Large files, a restart and another update on one disk."""
    ready()
    router = start()
    router.sh("dd if=/dev/urandom of=/root/big bs=1M count=90; sha256sum /root/big > /root/sum; sync")
    shut_down(router, "reboot")
    router = start()
    out = router.sh("sha256sum -c /root/sum")
    check("a file of 90 MB survives a restart", "big: OK" in out, out)
    check_kept(router)
    fetch(router)
    valid, out = accepts(router, "/tmp/0.bin")
    check("LuCI would accept the image", valid is True, out)
    update(router, "sysupgrade /tmp/0.bin")
    router = start()
    check_disk(router, "still one disk", ONE_DISK)
    check_kept(router)
    out = router.sh("ls /root")
    check("other files are gone, as after any update", "big" not in out, out)


def reset():
    """Factory reset on one disk."""
    ready()
    router = start()
    shut_down(router, "factoryreset -y -r")
    router = start()
    check_disk(router, "still one disk", ONE_DISK)
    check("the settings are gone", "kept" not in settings(router), settings(router))
    check_new(router)


def refuse():
    """Images that do not know the one-disk layout could not start, so they must be refused."""
    ready()
    unmarked = without_mark(IMAGE)
    files = [unmarked] + ([OLD_IMAGE] if OLD else [])
    flash.bring(*files)
    router = start()
    fetch(router)
    for i, what in enumerate(("an image without the mark", "an older image")[:len(files)]):
        valid, out = accepts(router, f"/tmp/{i}.bin")
        check(f"LuCI would refuse {what}", valid is False, out)
        out = router.sh(f"sysupgrade /tmp/{i}.bin")
        check('and so does "sysupgrade"', router.status not in (0, None) and "use the rescue mode" in out, out)
    check_disk(router, "nothing has changed", ONE_DISK)

    # LuCI and "sysupgrade -F" can insist. Then it stops before the first erase and restarts
    router.text = ""
    router.send("sysupgrade -F /tmp/0.bin\n")
    ended = router.wait_off(300)
    check("forced, it still does not install", ended and "does not know the one-disk layout" in router.text
          and "sysupgrade successful" not in router.text, router.text)
    router.off()
    router = start()
    check_disk(router, "and starts as before", ONE_DISK)
    check_kept(router)


def broken():
    """The disk cannot be read any more."""
    ready()
    flash.erase(SLOT[1] + SYSTEM, len(NEW) - SYSTEM)
    flash.write(SLOT[1] + SYSTEM, NEW[SYSTEM:])     # another UBI in the middle of it
    router = start(finish=False)
    out = router.sh("dmesg | grep one-disk; one-disk")
    check("starts, and says that settings are in memory only", "in memory only" in out and "NOT IN USE" in out, out)
    out = router.sh("health", 300)
    check('"health" says so too', "BAD   settings are kept in memory only" in out, out)
    fetch(router)
    update(router, "sysupgrade /tmp/0.bin")
    router = start()
    check_disk(router, "an update repairs it", ONE_DISK)


def cutoff():
    """Power fails in an update, after the system was written and before the disk was ready."""
    ready()
    flash.erase(SLOT[2], DISK_MARK)
    flash.write(SLOT[2], NEW)
    router = start()
    check_disk(router, "starts with the small disk of the image", (5, 30))
    out = router.sh("one-disk")
    check('"one-disk" says that something is wrong', "NOT IN USE" in out, out)
    fetch(router)
    make_settings(router)
    update(router, "sysupgrade /tmp/0.bin")
    router = start()
    check_disk(router, "an update repairs it", ONE_DISK)
    check_kept(router)


def rescue(slot):
    """An upload in rescue mode goes back to the plain layout, and one disk can be set up again."""
    ready()
    flash.rescue_upload(slot, NEW)
    router = start(slot)
    check_disk(router, "plain layout after the upload", (40, 70))
    fetch(router)
    make_settings(router)
    update(router, "one-disk setup /tmp/0.bin")
    router = start(slot)
    check_disk(router, "one disk again", ONE_DISK)
    check_kept(router)


CASES = {
    "setup": setup, "plain": plain, "from-old": from_old, "asus": asus,
    "again": again, "reset": reset, "refuse": refuse, "broken": broken, "cutoff": cutoff,
    "rescue-same-slot": lambda: rescue(2), "rescue-other-slot": lambda: rescue(1),
}

if name not in CASES:
    sys.exit(f"no such case: {name}. There are: {' '.join(CASES)}")
IMAGE = read("new.bin")
NEW = read("fw-new")
OLD = read("fw-old") if os.path.exists(f"{WORK}/fw-old") else b""
OLD_IMAGE = read("old.bin") if OLD else b""
OTHER = OLD or NEW      # for the slot that is not in use

CASES[name]()
say("PASSED" if passed else "FAILED")
sys.exit(0 if passed else 1)
