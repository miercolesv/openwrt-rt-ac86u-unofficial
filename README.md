# OpenWrt for the ASUS RT-AC86U (unofficial)

This is OpenWrt for a router that OpenWrt itself does not support. You get a ready image, guides for every step, and
everything needed to build it yourself.

> [!WARNING]
> **This is a beta.** One router runs a test build, since 23 December 2026. There is no experience over weeks yet. The image of this release has
> the same patches and packages, but has not run on a real router. Install it only if you can live without the router for a while.

It is not made or supported by OpenWrt or ASUS.

## What you get

- Current OpenWrt with kernel 6.18 and its web interface, LuCI.
- Wi-Fi on 2.4 and 5 GHz, with WPA2 and WPA3.
- **163 MB for settings and packages** instead of 63, after one extra step.
- WireGuard, traffic shaping (SQM) and USB drives, built in.
- A `health` command that says whether everything is all right.
- A faster CPU, if you want it. It is off by default.

![Status page in LuCI on the test router: kernel 6.18.68, 490 MiB of memory, 162.96 MiB of disk space](docs/images/overview.png)

*The test router, with the full storage unlocked.*

## Start here

1. [Install OpenWrt](docs/install.md), about 20 minutes
2. [Unlock the full storage](docs/full-storage.md), about 5 minutes
3. [Set up Wi-Fi](docs/wifi.md)

The files are on the [Releases page](../../releases). **The first release is not published yet.**

## Later

- [Update](docs/update.md)
- [When something goes wrong](docs/recovery.md), and the way back to ASUS firmware
- [Keep the connection responsive under load](docs/sqm.md) (SQM)
- [Run the CPU faster](docs/cpu-speed.md)

## Know the limits

- Tested on one router. Another RT-AC86U can behave differently. Nobody here has tried an RT-AC2900.
- Wi-Fi uses Broadcom's closed radio firmware. There is no mesh and no monitor mode.
- The radios follow the region stored in the router at the factory, not the country you choose. On the test router that is a European
  table. [More about that](docs/wifi.md#which-rules-the-radios-follow)
- Routing runs on the CPU. That was enough for a 1 Gbit/s line by cable.
- Updates keep your settings, but not the packages you added.
- Extra kernel modules cannot be installed later. The [common ones are built in](docs/update.md#what-is-built-in).
- Once the full storage is unlocked, the old firmware in the second slot is gone. The way back is the rescue mode.

[What was tested](docs/testing.md) lists it all, also what was not.

## For the curious

- [How it works](docs/how-it-works.md)
- [Build the image yourself](docs/build.md)
- [Changes](CHANGELOG.md)

## Credits and licences

- Patches 0001 to 0042 come from `asus-rt-ac86u` by Daaboulex, adapted to newer OpenWrt. That project got OpenWrt running on this router.
  Patch 0007 is by another author, named in it.
- Scripts and guides: [MIT](LICENSE). The patches are under the licences of what they change, mostly GPL-2.0.
- The image also contains two files that are **not open source**: Broadcom's radio firmware, with one instruction changed so that 5 GHz
  beacons go out at full power, and `cferam.000`, the part of ASUS' bootloader with the rescue mode, unchanged.

There is no warranty. You install this at your own risk.
