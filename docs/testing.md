# What was tested

State of 29 December 2026. First what was tested with v0.9.3-beta.1 to beta.4, then the older tests, and what was **not** tested.

## v0.9.3-beta.1 to beta.4 on a real router

One RT-AC86U, 28 and 29 December 2026. This port has not been tried on any other router. beta.2 adds WPA3 at 160 MHz to beta.1, beta.3 adds
`dualboot setup` to beta.2, beta.4 adds the automatic return in dual boot, HTTPS, and a longer reach of the watchdog. Nothing else in the image changed.

| What | Result |
|---|---|
| Updates with `sysupgrade`, from beta.1 up to beta.4 | Settings kept, the router came back by itself |
| 5 GHz at 160 MHz, channel 36, after a restart | On the air after the radar check |
| Simulated radar at 160 MHz | Left the channel |
| WPA3 at 160 MHz | Two devices logged in, link up to 1733 Mbit/s |
| Hardware NAT, cable to 5 GHz | 99 % of a speed test went past the CPU, both cores at 5 % or less |
| `dualboot setup --confirm` over an older installation, from A | Less than a minute, both installations complete afterwards, A still chosen |
| Start of the new B, and back to A | Both worked at the first try |
| beta.4: B started for a try | It stayed by itself. The build before the release, which waited 2 minutes instead of 1 |
| beta.4: A started for a try, restarted before it stayed | B came back. The same build |
| beta.4: LuCI at https://192.168.1.1 | Answers |

Downloads with `iperf3`, computer on 5 GHz close to the router, server at the WAN port, 10 seconds each, median of the runs:

| 5 GHz | 1 connection | 4 connections |
|---|---|---|
| 160 MHz, WPA2 (beta.1) | 933 Mbit/s | 929 Mbit/s |
| 160 MHz, WPA3 (the firmware of beta.2 to beta.4) | 901 Mbit/s | 910 Mbit/s |

**An image built from this repository has not run on a router.** It has the same kernel, drivers and packages as beta.4, and
[some other scripts](build.md#your-image-and-the-released-one).

## Older tests: v0.9.0-beta.1

All on 23 December 2026. That release itself has not run on a real router. The tests ran on builds before it. The last of them, called "last test
build" here, has the same patches and packages. They were not repeated with the newer releases.

What v0.9.0-beta.1 changed against the last test build:

- The `health` command is new.
- The version of the port is shown in the system.
- SQM is set to the `wan` port. It is still off.
- `one-disk setup` can no longer be stopped with Ctrl-C while it starts the update.
- The service that lowers the clock leaves a note that says why, and it stops and restarts more cleanly. Tested in simulation only.
- The CPU runs at 1800 MHz unless you change it. The last test build came with 1950 by default, and the test router was set to 2000.
- A search for the highest clock and a check for files of older test builds were removed.

### Last test build

- Installed as an update with `sysupgrade`, settings kept.
- `one-disk setup`: back by itself, settings kept, all checks good about a minute after the start. The disk shows 163.0 MB, 158.2 free. Before
  it was 63.
- Both radios on: 2.4 GHz on channel 1, 5 GHz on channel 100 at 80 MHz. No radio or kernel error.
- CPU set to 2000 MHz, 1999 measured, 73 °C.
- 391 MB of memory free.

No device was on Wi-Fi during these checks.

### Earlier builds, same day

These tests were **not repeated** on the last test build. Most of them ran before the memory fence around the radios was removed, before the
one-disk layout, and at 1800 MHz.

| What | Result |
|---|---|
| Install through the rescue mode | Works. The router has to be turned off and on after the upload |
| 10 restarts, 5 cold starts | 15 of 15, no crash record |
| WAN and all LAN ports | Work, internet through NAT |
| WPA3 on both bands, WPA2 on 2.4 GHz | Devices joined |
| Computer moved from cable to 5 GHz and back | 1 of 38 pings lost |
| USB | A stick is recognised on both ports, no files copied |
| LED button | All lights off and on |
| Radar channel 52, 20 MHz and 80 MHz | 60 s check, then on; left within a second of simulated radar |
| Radar channel 100, 80 MHz | The same |
| Update with `sysupgrade` | Settings kept, several times |

### Measurements

Most are single runs, so take them as rough values.

| What | Result | How |
|---|---|---|
| Internet by cable | 950 down, 430 up Mbit/s | fast.com on a 1 Gbit/s line, offloading on, GRO off |
| Internet on 5 GHz | 590 down, 430 up Mbit/s | fast.com, 80 MHz, close to the router |
| Internet on 5 GHz, after further changes | 630 down, 380 up Mbit/s | fast.com, presumably on channel 100. Which change helped is not known |
| Most that 5 GHz carried | 674 Mbit/s | Real downloads, counted at the radio. Channel 100, 80 MHz, link 867 Mbit/s |
| Load during that | 63 % and 31 % of the two cores | Read during the same test |
| Internet on 2.4 GHz | about 100 Mbit/s | 20 MHz, next to the router. Program and direction were not noted |
| Power on 5 GHz, channel 40 | 13.25 dBm per chain | Target value read from the radio firmware, not measured with an instrument |
| Power on 5 GHz, channel 100 | 20.5 dBm per chain | The same |
| Power on 2.4 GHz, channel 1 | 11.5 dBm per chain | The same |

The Wi-Fi speed of the ASUS firmware was not measured, so there is nothing to compare with.

### CPU above 1800 MHz

Both cores packed and unpacked data and compared the result.

| Clock | Result |
|---|---|
| 1850 to 2000 MHz | 10 s each, no error, at most 73 °C |
| 2050 MHz | 30 s without an error, 78 °C |
| 2100 MHz | 10 s without an error, but a **wrong result after 25 s** in a longer test |
| 2150 MHz | A wrong result within 10 s |

The wrong results came without a freeze or a message. The voltage was the same throughout. ChaCha20 encryption was 17 % faster at 2100 than at
1800 MHz. Other routers can have a lower limit.

## In a virtual router

An emulator runs the unchanged system and update tools of the real image, with a piece of memory as flash: same partitions, same block size,
four bad blocks. The kernel is the same version with the emulator's console added. There are no radios, no switch, no bootloader and no real
flash driver.

The last test build passed all of these on 23 December 2026, and so did a first build of v0.9.0-beta.1:

- First install next to the ASUS firmware, then one disk
- Update from an older build
- Switch to one disk, and another update after it
- Factory reset with one disk
- Start with a damaged disk, repaired by an update
- Update cut off near its end, repaired by another update
- Rescue upload to either firmware slot, then one disk again
- Refusal of an older image that could not start with one disk

After that, `health`, `cpucheck`, `one-disk`, the service that lowers the clock, and the SQM setting were changed once more.
**The final v0.9.0-beta.1 has not been through it.**

`dualboot setup` and the switch ran in a virtual router too, with the system of an earlier image and this version of the command:

- Second installation next to something like the ASUS firmware, after a rescue upload
- Over an existing pair, from A and from B, and updates of each half afterwards
- Power cut at each write, and Ctrl-C
- Refusal of a wrong image, an older one, and with too little memory
- A try in both directions that stays, is kept by hand, or is left again
- A try with a crash, without network and login, and with a kernel that cannot be loaded: the one from before came back each time
- Power cuts at seven moments while a try is selected

There the bootloader's own code chooses, run in an emulator. Its first stage is not part of that. The test needs a kernel of its own and is not in this repository yet.
`tests/dualboot` does most of it with files as flash.

`health` ran there too and reported only the two missing radios. What it says in other states, and the service that lowers the CPU clock,
were tested on a computer with stand-ins for the router's parts. All cases passed. You can repeat that with `tests/run.sh`, see
[build.md](build.md#check-the-result).

## Not tested

**Installing and updating**

- A first install of v0.9.3-beta.1 to beta.4 through the rescue mode. All of them came as updates.
- An image built from this repository on a router.
- The settings a new or reset router gets on 5 GHz (160 MHz, 12 dBm). Tested with stand-ins only.
- Any other RT-AC86U or RT-AC2900, or another hardware revision.
- `dualboot setup` next to the ASUS firmware, over an empty half, from B, or with a power cut on a real router.
- A try in dual boot that crashes, freezes, or loses power, on a real router. That the watchdog catches a freeze early in the start.
- `one-disk undo` more than once on a real router.
- Installing from the web page of the ASUS or Merlin firmware. It was tried once with a very early build, and the router did not come up.
  Use the rescue mode.
- Going back to the ASUS or Merlin firmware from the one-disk layout. Both were put back through the rescue mode earlier, before
  OpenWrt first ran on this router.
- Rescue upload with the one-disk layout on a real router.
- Power cut during an update on a real router, and a start from the spare copy of the rescue mode.
- `backup.sh` and `update.sh` on a real router.
- The list of installed packages (`sysupgrade -k`), and the factory reset from the failsafe mode.

**Wi-Fi**

- Real radar. The simulated one starts behind the detector.
- Radar channels other than 36 at 160 MHz, and 52 and 100 at 80, as the main channel.
- WPA3 at 160 MHz with a wrong password, with a device that knows only WPA2, or without WPA2 beside it.
- The real power on 5 GHz with the table `E0/946`.
- Wrong WPA3 passwords since patch 0047. That they do no harm is concluded from the code.
- A device that keeps its address when it moves from cable to Wi-Fi (patch 0044). The computer in the test had two addresses.
- Speed and load with and without the memory fence.
- The Wi-Fi button: no result was recorded.

**Everything else**

- Days or weeks of use.
- The service that lowers the CPU clock, after a real error on a real router.
- Speed of USB drives and of VPNs.
- Internet with a login (PPPoE), IPv6, VLANs, guest networks and mesh: nothing is recorded about them.

## Tests by the author of the base port

Measured in November 2026 by the author of `asus-rt-ac86u`, on another router and with another build:

- 90 restarts with patch 0020: no crash. Without it, 8 of 90 crashed.
- WPA3 and WPA2 on four networks, two per band.
- A crash leaves a record in flash, and the router restarts.
- WireGuard with both ends on the router: 589 Mbit/s with one connection. With one end elsewhere it should be faster.
- A fast USB 3 drive read only 35 to 44 MB/s from its start. The cause is not known.

If you try something from the list above, a report helps, also when it works. Please leave out passwords and addresses.
