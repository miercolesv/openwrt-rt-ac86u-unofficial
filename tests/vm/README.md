# The virtual router

This starts a finished image in a virtual RT-AC86U and does to it what people do to their router: a first install, updates, the switch to
one disk, a factory reset, an upload in rescue mode, a power cut. It is there to find mistakes that would leave a router without its
settings, or unable to start.

The flash is a piece of the emulator's memory with the same size, block size and partitions as in the router, and with four bad blocks. The
system and its update tools run unchanged from the image.

## What it cannot show

- **Radios, switch, LEDs, CPU speed:** they do not exist here. `health` therefore reports two missing radios, and that is the expected result.
- **The bootloader:** the tests do its work themselves, as it was seen on a real router.
- **The kernel in the image:** a kernel of the same version starts instead, built with the same patches. It has no firewall support, so the
  tests stop the firewall's start script, which would wait for ever.
- **The driver for the real flash chip**, and wear.

An image that passes here has not been tested on hardware.

## Run it

You need the build folder of `scripts/build.sh` ([how to build](../../docs/build.md)), about 5 GB of space, and two programs:

```bash
sudo apt-get install qemu-system-arm device-tree-compiler
```

Build the test kernel once. It takes about 5 minutes on four cores.

```bash
tests/vm/build-kernel.sh ~/openwrt-rt-ac86u ~/rt-ac86u-vm
```

Then test an image. This takes 20 to 30 minutes on four cores. Results appear as they come.

```bash
tests/vm/run.sh ~/rt-ac86u-vm out/openwrt-unofficial-rt-ac86u-v0.9.0-beta.1.bin
```

The last line says `ALL PASSED`, or which cases failed. Their output is in `CASE.out` in the work folder, everything the router printed in
`CASE.ram.log`. To repeat only some cases, name them at the end:

```bash
tests/vm/run.sh ~/rt-ac86u-vm out/openwrt-unofficial-rt-ac86u-v0.9.0-beta.1.bin reset cutoff
```

Do not use the computer for other heavy work meanwhile. A virtual router that gets too little time can fail for that reason alone.

## The cases

- `setup`: a new router. The version, a CPU speed of 1800 MHz, `health`, and what LuCI asks before it installs an image. Then the switch to one disk.
- `plain`: update and factory reset without one disk.
- `again`: large files, a restart and another update on one disk.
- `reset`: factory reset on one disk.
- `refuse`: images that do not know the one-disk layout are refused, even when forced.
- `broken`: the disk cannot be read. The router must start anyway, and an update must repair it.
- `cutoff`: the power fails near the end of an update.
- `rescue-same-slot`, `rescue-other-slot`: an upload in rescue mode, then the switch to one disk again.
- `from-old`: update from an image without the one-disk layout. Needs `OLD=image.bin`.
- `asus`: first install next to the ASUS firmware. Needs `ASUS=firmware.w`.

Every update must keep the settings, among them a CPU speed of 2000 MHz that was set before.

## Without a full build

`test-image.sh` puts the present `openwrt/rootfs` and the update code into an existing image. That is enough to try a change in them here. Such
an image is not for a router.
