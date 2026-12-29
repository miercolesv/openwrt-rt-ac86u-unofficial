# Unlock the full storage

After the install, OpenWrt has 63 MB for settings and packages. ASUS divided the flash for two complete firmwares and some storage of its own,
and most of that now lies unused. This step joins it to **one disk of 163 MB**.

```text
Before
  +-------------------+--------------------------+------------+
  | OpenWrt           | old firmware             | /jffs      |
  | + 63 MB for you   | (unused)                 | (unused)   |
  +-------------------+--------------------------+------------+

After
  +---------+----------------------------------------+--------+
  | OpenWrt | one disk, 163 MB for you               | spare  |
  |         |                                        | rescue |
  +---------+----------------------------------------+--------+
```

It takes about 5 minutes, and you need to do it only once. Your settings stay.

After the install, LuCI shows this:

![63.39 MiB of disk space](images/storage-before.png)

And this after the step below:

![162.96 MiB of disk space](images/storage-after.png)

## What is erased

> [!WARNING]
> This is **gone for good**:
>
> - the old firmware in the second slot
> - the `/jffs` folder of the ASUS or Merlin firmware, with your scripts
> - packages you have already added to OpenWrt

If you have [two installations](dual-boot.md), do not do this. It takes part of the other one. It is one or the other.

Not touched: the bootloader, the radio calibration, the ASUS settings, and a spare copy of the rescue mode.

## Do it

Connect the computer by cable. The router must already run OpenWrt from [the install](install.md).

Each command asks for the password you set in LuCI. Nothing is shown while you type. If it asks whether to continue connecting, type `yes`.

**1.** Copy the image to the router, the same file as for the install:

```bash
cd ~/Downloads && scp -O openwrt-unofficial-rt-ac86u-v0.9.3-beta.3.bin root@192.168.1.1:/tmp/fw.bin
```

**2.** Switch:

```bash
ssh root@192.168.1.1 one-disk setup /tmp/fw.bin
```

You should see these two lines, with some others:

```text
Switching to one disk. The router restarts by itself; do not cut the power.
Commencing upgrade. Closing all shell sessions.
```

After that nothing more is shown, and the prompt may not come back. That is normal. Press Ctrl-C.

**3.** **Do not cut the power.** The router restarts by itself and is back after about 2 minutes. You do not have to turn it off and on this
time.

If it prints an error and no `Commencing upgrade`, nothing was erased. The message says why.

If you have an SSH key on the router, one command does all of this and checks the result:

```bash
cd ~/Downloads && bash update.sh openwrt-unofficial-rt-ac86u-v0.9.3-beta.3.bin --full-storage
```

It has been tested with a simulated router only.

## Check it

```bash
ssh root@192.168.1.1 one-disk
```

```text
One disk:
Filesystem                Size      Used Available Use% Mounted on
/dev/ubi1_0             163.0M     60.0K    158.2M   0% /overlay
```

LuCI shows the same under Status > Overview, as "Disk space". Packages you install now go there by themselves.

If it says `Not set up`, the switch did not happen. Do steps 1 and 2 again.

## What happens later

- **Updates** work as usual. Settings and the big disk stay.
- **A factory reset** empties the disk. It keeps its size.
- **An upload in rescue mode** goes back to 63 MB and default settings. You can then do this step again.
- **An image that does not know the one disk** is refused by the update, because it could not start.

The switch and the check above were done on the real router. The other points were tested in a virtual router.

## Why not all 256 MB?

- The system itself and what is needed to start it take 40 MB.
- The bootloader, the ASUS settings, the calibration and the spare rescue mode stay where they are.
- The flash needs spare blocks to replace worn ones, and the file system needs some room for itself.

[How it works](how-it-works.md#the-flash) has the exact sizes.
