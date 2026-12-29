# Update

An update keeps your settings and the big disk. **Packages you added are removed**, so you have to install them again.

1. Delete the old image and the old `SHA256SUMS` from your Downloads folder. Otherwise the browser gives the new list another name, and you
   check the old file.
2. Take the new image and `SHA256SUMS` from the [Releases page](../../../releases).
3. [Check the download](install.md#1-check-the-download). The line that ends in `OK` must show the name of the **new** image.

In the commands below, `IMAGE.bin` stands for that name.

> [!WARNING]
> Use a cable, and do not cut the power. The router restarts by itself after about 2 minutes. You do not have to turn it off and on.

Choose one of three ways.

## In LuCI

1. System > Backup / Flash Firmware. Click Generate archive and keep that file: it is a backup of your settings.
2. Click Flash image, choose the new image and click Upload. The router checks it and then shows some options.

   ![Backup / Flash Firmware page: Generate archive, Perform reset, Flash image](images/flash.png)

3. Leave "Keep settings" ticked. Tick "Include in backup a list of current installed packages" too. After the update, the list is in
   `/etc/backup/installed_packages.txt`.
4. Click Continue.

If it offers **Force upgrade** instead, stop. The image does not fit this router, or it is too old.

## In the Terminal

```bash
cd ~/Downloads && scp -O IMAGE.bin root@192.168.1.1:/tmp/fw.bin
```

```bash
ssh root@192.168.1.1 sysupgrade -k /tmp/fw.bin
```

The `-k` writes the list of packages described above. The prompt may not come back after `Commencing upgrade`. Press Ctrl-C then.

## With update.sh

This script does the same and also checks the image, waits for the router, and runs `health` at the end if the image has it:

```bash
cd ~/Downloads && bash update.sh IMAGE.bin
```

It needs an SSH key on the router. If there is none, it shows the two commands that put one there. So far it has been tested with a
simulated router only.

With [two installations](dual-boot.md#updates), the update goes to the one that is running.

## Afterwards

The released images up to v0.9.3-beta.3 do not have the `health` command. Look at the version under Status > Overview in LuCI instead. An image
you [built yourself](build.md) has it:

```bash
ssh root@192.168.1.1 health
```

The first line shows the version, the last one should be `All good.` If it says `Not ready yet`, wait a minute.
[What the other messages mean](recovery.md#what-health-tells-you)

## What is kept

- **Kept**: everything you set in LuCI, passwords, SSH keys, scheduled tasks.
- **Not kept**: packages you added, and files of your own, for example in `/root`.

To keep a file or folder of your own, add it in LuCI under System > Backup / Flash Firmware > Configuration.

## Older images

Once you have [the full storage](full-storage.md), images that do not know it are refused, because they could not start. That is true for
images of other RT-AC86U ports too. To install one anyway, use the [rescue mode](recovery.md#5-rescue-mode).

## Packages

Install them in LuCI under System > Software. They come from OpenWrt's own servers, from its development branch. That branch moves on while
this image stays the same, so over time some packages may no longer fit.

![The Software page in LuCI on the test router: 5708 packages available, 159 MiB free](images/software.png)

Install single packages when you need them. Do not upgrade all of them at once: that can bring in parts that do not fit this image. If
something breaks, install the image again.

**Kernel modules do not work that way.** Packages whose names begin with `kmod-` fit only the kernel they were built with, and OpenWrt's
kernel is not exactly this one. A package that needs one that is not built in cannot be installed.

### What is built in

- VPN: WireGuard, and the TUN driver that OpenVPN and similar programs need
- Traffic shaping: SQM with CAKE
- USB drives with ext4, exFAT, FAT or NTFS
- Internet over USB: Android phones, iPhones (with the package `usbmuxd` added), some LTE sticks, and Realtek network adapters. Not tested
- Transparent proxies, BPF traffic control, the BBR congestion control, and virtual network pairs (veth)
- Tools: `iperf3`, `tcpdump`, `ethtool`, `iw`, `nano`

Do you need another module? You can [build your own image](build.md).
