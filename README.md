# OpenWrt for the ASUS RT-AC86U (unofficial)

This is OpenWrt for a router that OpenWrt itself does not support, **with the hardware NAT and Wi-Fi offload of its Broadcom chip working**.
You get a ready image, guides for every step, and the scripts and patches to build it yourself.

> **This is a beta.** v0.9.3-beta.4 runs on one router, since 29 December 2026, installed as an update. A first install of
> this image has not been tried, and there is no experience over weeks yet. Install it only if you can live without the router for a while.

It is not made or supported by OpenWrt or ASUS.

## What you get

- **[Hardware NAT and Wi-Fi offload](#hardware-nat-and-wi-fi-offload)**: the packet engine of the chip forwards connections by cable and over both
  radios, with a driver written for this port. In a speed test over 5 GHz about 99 % of the traffic went past the CPU, which stayed at 5 % or less.
- Current OpenWrt with kernel 6.18 and its web interface, LuCI, also over HTTPS.
- **160 MHz Wi-Fi on 5 GHz.** A computer on the test router downloads at about 900 to 940 Mbit/s with it. The network ports, at 1 Gbit/s, allow no more.
- WPA2 and WPA3 on both radios, on 5 GHz also at 160 MHz.
- **63 MB for settings and packages.** The rest of the flash can become one of two things:
  - [the full storage](docs/full-storage.md): 163 MB instead of 63 (measured with an earlier build), or
  - [dual boot](docs/dual-boot.md): a second, separate installation with about 64 MB of its own, set up with one command. You switch in LuCI or with a
    command, and if the other one does not run well, the router goes back by itself.
- WireGuard, traffic shaping (SQM) and USB drives, built in.
- A faster CPU: 1950 MHz instead of 1800. [You can set it back](#before-you-install).

![Status page in LuCI on the test router: kernel 6.18.68, 490 MiB of memory, 162.96 MiB of disk space](docs/images/overview.png)

*The test router with an earlier build, with the full storage unlocked.*

![Dual Boot page in LuCI: a table with the status and kernel of both slots. Slot A is running and the default, slot B is on standby, with the button Try slot B](docs/images/dual-boot.png)

*Dual boot on the test router: two installations, one button to try the other one. This page is newer than v0.9.3-beta.4, where it looks different and shows no kernel.*

## Hardware NAT and Wi-Fi offload

The BCM4906 has a packet engine, called Runner, that can forward packets without the CPU. ASUS' firmware uses it, Linux has no driver for it. This port
has one: `ac86u_runner_nat`. It was worked out from ASUS' firmware, first in an emulator and then step by step on the router.

It covers the radios too. A packet from a Wi-Fi device goes from the radio straight into the engine and out of the network port, and the other
way round. The CPU only sees the start of a connection.

| 5 GHz | Through the CPU | In hardware |
|---|---|---|
| Upload at 80 MHz, `iperf3` | 634 to 687 Mbit/s, one core at about 80 % | 665 to 671 Mbit/s, cores at about 3 % |
| Speed test at 160 MHz, download | 595 Mbit/s | 812 Mbit/s |
| Highest load of the two cores in that speed test | 87 % and 52 % | 2 % and 4 % |

These are builds from before the release, and the speed test ran once each way, so compare the load rather than the speed. In `iperf3` at 160 MHz
the CPU alone also reached 928 Mbit/s with one connection, and 688 with four. [How it works and how it was found](docs/how-it-works.md#hardware-nat), and
[its limits](#know-the-limits).

## Speed

Downloads on the test router, computer on 5 GHz close to it, server at the WAN port, `iperf3`, 10 seconds each, median of the runs:

| 5 GHz | 1 connection | 4 connections |
|---|---|---|
| 80 MHz, hardware NAT (earlier build) | 629 Mbit/s | 646 Mbit/s |
| 160 MHz, hardware NAT, WPA2 (v0.9.3-beta.1) | 933 Mbit/s | 929 Mbit/s |
| 160 MHz, hardware NAT, WPA3 (firmware of v0.9.3-beta.2 to beta.4) | 901 Mbit/s | 910 Mbit/s |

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
- The `health` command that some guides mention is not in the released images yet, only in one you build yourself.
- Do not run `one-disk setup` on a router with two installations. It takes part of the other one.

## Start here

1. [Install OpenWrt](docs/install.md), about 20 minutes
2. If you like: [unlock the full storage](docs/full-storage.md) or [set up a second installation](docs/dual-boot.md), about 5 minutes
3. [Set up Wi-Fi](docs/wifi.md)

The files are on the [Releases page](../../releases). `update.sh` is in [tools](tools).

## Later

- [Update](docs/update.md)
- [When something goes wrong](docs/recovery.md), and the way back to ASUS firmware
- [Keep the connection responsive under load](docs/sqm.md) (SQM)
- [Run the CPU faster](docs/cpu-speed.md)
- [Switch between two installations](docs/dual-boot.md#switch) (dual boot)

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
- Once the full storage is unlocked or a second installation is set up, the old firmware in the second slot is gone. The way back is the rescue
  mode.
- Setting up the second installation next to the ASUS firmware was tested in a virtual router only. On the real one it replaced an older
  installation.

[What was tested](docs/testing.md) lists it all, also what was not tested.

## For the curious

- [How it works](docs/how-it-works.md)
- [Build the image yourself](docs/build.md). The code here is that of v0.9.3-beta.4, except for
  [a few scripts](docs/build.md#your-image-and-the-released-one).
- [Changes](CHANGELOG.md)

## Credits and licences

- Patches 0001 to 0042 come from `asus-rt-ac86u` by Daaboulex, adapted to newer OpenWrt. That project got OpenWrt running on this router.
  Patch 0007 is by another author, named in it.
- Scripts and guides: [MIT](LICENSE). The patches are under the licences of what they change, mostly GPL-2.0.
- The image also contains files that are **not open source**: Broadcom's radio firmware in two versions (the one for 2.4 GHz with one
  instruction changed, the one for 5 GHz from ASUS' GT-AC2900 with WPA3 added), ASUS' programs for the packet engine that does the hardware
  NAT, and `cferam.000`, the part of ASUS' bootloader with the rescue mode.

There is no warranty. You install this at your own risk.
