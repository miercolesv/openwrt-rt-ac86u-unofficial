# Build the image yourself

You need this page only if you want your own image or want to change something. To use the port, take the finished image and follow
[install.md](install.md).

## What you need

- Ubuntu or Debian, on a computer, in a virtual machine or in WSL2.
- 30 GB of free space on the Linux machine's own disk.
- A normal user who may use `sudo`. OpenWrt refuses to build as root.
- On a PC, the script installs `gcc-multilib`. That removes Ubuntu's cross compilers for other processors, if you have them.
- About 50 minutes for the first build on GitHub's computers (measured with v0.9.0-beta.1). Your own may take longer. Later builds take
  less, because only what changed is built again.

## Build on Ubuntu

```bash
sudo apt-get update && sudo apt-get install -y git
```

```bash
git clone https://github.com/miercolesv/openwrt-rt-ac86u-unofficial
```

```bash
cd openwrt-rt-ac86u-unofficial && scripts/build.sh
```

The script installs the programs it needs, gets OpenWrt into `~/openwrt-rt-ac86u`, applies the patches, builds, and checks the result. It
stops with an error if a patch does not apply or the image lacks something it needs.

The image is then in the folder `out`:

- `openwrt-unofficial-rt-ac86u-VERSION.bin`, for the first install and for updates
- `SHA256SUMS`, its checksum

`VERSION` comes from the file [VERSION](../VERSION).

## On a Mac

Use a Linux virtual machine with Ubuntu, for example with OrbStack. Then follow the steps above inside it. ARM Ubuntu on Apple
Silicon works: the test images for this port were built that way.

The build folder must be on the virtual machine's own disk. The script refuses folders below `/Users`.

## On Windows

Install Ubuntu in WSL2. In PowerShell:

```powershell
wsl --install -d Ubuntu
```

Then open Ubuntu and follow the steps above. Clone the repository inside Ubuntu, in your home folder, and not below `/mnt/c`: Windows
folders lose the file permissions that end up in the image.

To get the finished image, this opens its folder in the Explorer:

```bash
cd ~/openwrt-rt-ac86u-unofficial/out && explorer.exe .
```

Building in WSL2 has not been tested yet.

## Without a machine of your own

GitHub can build the image for you:

1. Fork the repository on GitHub.
2. In your fork, open **Actions** and allow workflows if GitHub asks.
3. Choose **Image**, then **Run workflow**.
4. When the run is finished, open it and download the artifact **image**. It is a zip file with the image and its checksum, kept for 30 days.

If the run fails, the artifact **logs** has the build logs.

## Options

| Option | What it does |
|---|---|
| `-d FOLDER` | Build in another folder |
| `-j NUMBER` | Number of parallel jobs. Fewer need less memory |
| `-k` | Recompile the kernel and the Wi-Fi driver first, then make the image |
| `-f FILE` | Use your own copy of the ASUS firmware, `.zip` or `.w` |
| `-i IMAGE` | Take the closed files for 160 MHz and hardware NAT from this released image instead of downloading one |
| `-h` | Show the help |

To build again after a change, run the script again. To start from zero, delete the build folder first.

If the build fails, the script repeats it step by step and shows the error. The logs are in the build folder.

## What is downloaded

- OpenWrt and its package feeds, at fixed versions.
- The source code of all programs in the image, as in every OpenWrt build.
- **ASUS firmware 3.0.0.4.386_52334** from ASUS, about 70 MB. Only one file is taken from it: `cferam.000`, the second stage of the
  bootloader. Every image needs it, and the rescue mode is in it. It belongs to ASUS and Broadcom, so it is not in this repository. Its
  checksum is compared, and it goes into the image unchanged.
- The firmware for 2.4 GHz, version 10.10.131.116, from a public mirror of a source release by Zyxel. Its checksum is compared as well.
- **The released image v0.9.3-beta.2** of this project, 17 MB. Six files are taken from it: the firmware for 5 GHz with 160 MHz and WPA3, and ASUS'
  programs for the hardware NAT with their start values. They belong to Broadcom and ASUS too. `scripts/image.py` has their checksums.

[how-it-works.md](how-it-works.md#the-radio-firmware) says why there are two versions of the radio firmware.

If the download from ASUS fails, get that version from their support page and pass it on:

```bash
scripts/build.sh -f ~/Downloads/FW_RT-AC86U_300438652334.zip
```

## Your image and the released one

The code here has the same kernel, Wi-Fi driver, hardware NAT, dual boot and packages as v0.9.3-beta.4. Some scripts that go into the image
are newer than in the release:

- `health` and the version of this port in LuCI are only here.
- The Dual Boot page is a table in the style of LuCI and shows the kernel of each installation.
- The CPU starts at 1800 MHz instead of 1950, and the service that lowers the clock after an error works more cleanly.
- SQM is set to the `wan` port. It is still off.
- `one-disk setup` cannot be stopped with Ctrl-C while it starts the update.
- The release also has `cpufind`, a search for the highest clock.

No image built from here has run on a router yet.

## Change something

| Folder | What is in it |
|---|---|
| `openwrt/patches` | Changes to OpenWrt, applied in the order of their numbers |
| `openwrt/files` | New packages: the CPU clock driver, the hardware NAT, and dual boot |
| `openwrt/rootfs` | Files that go into the router's system as they are |
| `openwrt/config` | Which packages are built in, and the versions of the feeds |
| `openwrt/radio-wpa3` | The WPA3 addition to the 5 GHz firmware. Not used in a build, because the finished file is downloaded |

Files in `files`, `rootfs` and `config` can be edited directly. Give your image a version of its own in the file [VERSION](../VERSION), for example
`v0.9.3-beta.4-mine`, so that `health` and LuCI do not show it as the release. Then run the build again.

> [!WARNING]
> Never replace or change `cferam.000`. The rescue mode is in that file, and without it a router that does not start cannot be repaired
> over the network.

### Edit a patch

`scripts/patch.sh` makes a separate copy of OpenWrt to work in. This example changes patch 0044. Run the commands in the folder of this
repository, after a first build.

Make a copy with all patches before it:

```bash
scripts/patch.sh start ~/openwrt-rt-ac86u ~/work 0043
```

Apply the patch itself:

```bash
git -C ~/work apply "$PWD"/openwrt/patches/0044-*.patch
```

Edit the files in `~/work`, then write the patch again, with a description of what it does:

```bash
echo "Why this is needed." | scripts/patch.sh save ~/work 0044-bcm4908-learn-the-addresses-behind-the-cpu-port.patch "bcm4908: learn the addresses behind the CPU port"
```

See whether all patches still apply:

```bash
scripts/patch.sh start ~/openwrt-rt-ac86u ~/work-check
```

Remove both copies:

```bash
git -C ~/openwrt-rt-ac86u worktree remove --force ~/work && git -C ~/openwrt-rt-ac86u worktree remove --force ~/work-check
```

For a new patch, start without a number at the end and save under the next free number.

Many patches here add a patch file inside a package, for example for the Wi-Fi driver. Whether those inner patches fit is only seen in a
build.

### Check the result

The build ends with `verify-image.py`. It looks for everything the image needs to start, to run Wi-Fi and to be updated. To check any image
by hand:

```bash
scripts/verify-image.py IMAGE.bin
```

This lists every file that differs between two images. Look at it before you install a changed image: is it only what you meant to change?

```bash
scripts/compare-images.py OLD.bin NEW.bin
```

Both take their helper programs from `~/openwrt-rt-ac86u`. If you built elsewhere, add that folder at the end.

This runs the tests of the scripts and services on your computer, without a router, in about a minute. They need `busybox`, `dash` and `gcc`,
and `node` for the page in LuCI:

```bash
sudo apt-get install -y busybox dash gcc nodejs
```

```bash
tests/run.sh
```

If you changed the flash layout, the start or the updates, also use the [virtual router](../tests/vm/README.md). It runs the real
image in an emulator, with a piece of memory as flash, and tries updates, resets and interrupted updates.

A build that passes all this can still fail on the real router: the virtual one has no radios, no network switch and no bootloader. Before
you install your image, read [recovery.md](recovery.md) and have the rescue mode ready. Then go on with [update.md](update.md), or with
[install.md](install.md) if the router still runs the ASUS firmware.
