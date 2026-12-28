# OpenWrt for the ASUS RT-AC86U (unofficial)

This is OpenWrt for a router that OpenWrt itself does not support. You get a ready image, guides for every step, and
the scripts and patches to build it yourself.

> [!WARNING]
> **This is a beta.** v0.9.3-beta.2 runs on one router, since 28 December 2026, installed as an update of v0.9.3-beta.1. A first install of
> this image has not been tried, and there is no experience over weeks yet. Install it only if you can live without the router for a while.

It is not made or supported by OpenWrt or ASUS.

## What you get

- Current OpenWrt with kernel 6.18 and its web interface, LuCI.
- **160 MHz Wi-Fi on 5 GHz.** A computer on the test router downloads at about 900 to 940 Mbit/s with it. The network ports, at 1 Gbit/s, allow no more.
- **Hardware NAT** for cable and both radios: about 99 % of a speed test over 5 GHz went past the CPU, which stayed at 5 % or less.
- WPA2 and WPA3 on both radios, on 5 GHz also at 160 MHz.
- **63 MB for settings and packages**, or 163 MB after one extra step (measured with an earlier build). That step uses the space of a second
  installation, so it is either that or dual boot, which leaves about 64 MB for each.
- WireGuard, traffic shaping (SQM) and USB drives, built in.
- A faster CPU: 1950 MHz instead of 1800. [You can set it back](#before-you-install).
- Commands and a page in LuCI to [switch between two installations](docs/dual-boot.md) (dual boot). There is no installer for the second one yet.

![Status page in LuCI on the test router: kernel 6.18.68, 490 MiB of memory, 162.96 MiB of disk space](docs/images/overview.png)

*The test router with an earlier build, with the full storage unlocked.*

## Speed

Downloads on the test router, computer on 5 GHz close to it, server at the WAN port, `iperf3`, 10 seconds each, median of the runs:

| 5 GHz | 1 connection | 4 connections |
|---|---|---|
| 80 MHz, hardware NAT (earlier build) | 629 Mbit/s | 646 Mbit/s |
| 160 MHz, hardware NAT, WPA2 (v0.9.3-beta.1) | 933 Mbit/s | 929 Mbit/s |
| 160 MHz, hardware NAT, WPA3 (firmware of this release) | 901 Mbit/s | 910 Mbit/s |

Only devices that can use 160 MHz on 5 GHz gain from it. Many phones and computers stop at 80 MHz. Uploads at 160 MHz were not measured this way.

## Before you install

- **The CPU runs at 1950 MHz by default**, above what ASUS uses. The test router handles more than that, another one may not. To go back to 1800:

  ```bash
  ssh root@192.168.1.1 'uci set system.cpuclock.mhz=1800; uci commit system; /etc/init.d/cpuclock restart'
  ```

- **5 GHz follows European rules**, wherever the router was sold. Do not use it where other rules apply.
- **WPA3 at 160 MHz is new.** The radio firmware that can do 160 MHz came without it, so this project added it. Two devices have used it. If a
  device does not connect on 5 GHz, choose `WPA2-PSK`.
- **Coming from v0.9.3-beta.1**, 5 GHz stays on WPA2 until you choose `WPA2-PSK/WPA3-SAE Mixed Mode`. Before you go back to that release, set it
  to `WPA2-PSK` again, otherwise 5 GHz stays off.
- 5 GHz appears about a minute after the rest. Channels 36 to 64 include radar channels, so the router listens first.
- The guides were written for v0.9.0-beta.1. Where a command names that image, use the name of the one you downloaded. Leave out the steps with
  `health`, because this image does not have that command.
- Do not run `one-disk setup` on a router with two installations. It takes part of the other one.

## Start here

1. [Install OpenWrt](docs/install.md), about 20 minutes
2. [Unlock the full storage](docs/full-storage.md), about 5 minutes
3. [Set up Wi-Fi](docs/wifi.md)

The files are on the [Releases page](../../releases). `update.sh` is in [tools](tools).

## Later

- [Update](docs/update.md)
- [When something goes wrong](docs/recovery.md), and the way back to ASUS firmware
- [Keep the connection responsive under load](docs/sqm.md) (SQM)
- [Run the CPU faster](docs/cpu-speed.md)
- [Switch between two installations](docs/dual-boot.md) (dual boot)

## Know the limits

- Tested on one router. Another RT-AC86U can behave differently. Nobody here has tried an RT-AC2900.
- Wi-Fi uses Broadcom's closed radio firmware. There is no mesh and no monitor mode.
- 2.4 GHz follows the region stored in the router at the factory, 5 GHz a European table. Neither follows the country you choose.
  [More about 2.4 GHz](docs/wifi.md#which-rules-the-radios-follow)
- Radar at 160 MHz was tested with simulated radar only.
- Hardware NAT is for IPv4, without a login (PPPoE) or VLAN on the internet side, and for up to 127 connections at once. The CPU handles the rest.
- Traffic shaping (SQM) does not see traffic that takes the fast path. [Turn that off first](docs/sqm.md).
- Updates keep your settings, but not the packages you added.
- Extra kernel modules cannot be installed later. The [common ones are built in](docs/update.md#what-is-built-in).
- Once the full storage is unlocked, the old firmware in the second slot is gone. The way back is the rescue mode.

[What was tested](docs/testing.md) lists the tests up to v0.9.0-beta.1, also what was not tested.

## For the curious

- [How it works](docs/how-it-works.md)
- [Build the image yourself](docs/build.md). **The code here is still that of v0.9.0-beta.1.** It has no 160 MHz, hardware NAT or dual boot yet.
- [Changes](CHANGELOG.md)

## Credits and licences

- Patches 0001 to 0042 come from `asus-rt-ac86u` by Daaboulex, adapted to newer OpenWrt. That project got OpenWrt running on this router.
  Patch 0007 is by another author, named in it.
- Scripts and guides: [MIT](LICENSE). The patches are under the licences of what they change, mostly GPL-2.0.
- The image also contains files that are **not open source**: Broadcom's radio firmware in two versions (the one for 2.4 GHz with one
  instruction changed, the one for 5 GHz from ASUS' GT-AC2900 with WPA3 added), ASUS' programs for the packet engine that does the hardware
  NAT, and `cferam.000`, the part of ASUS' bootloader with the rescue mode.

There is no warranty. You install this at your own risk.
