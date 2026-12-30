# How it works

For people who want to understand or change the port. You do not need this page to use it.

- [The hardware](#the-hardware)
- [The flash](#the-flash)
- [Why a failed update should not lock you out](#why-a-failed-update-should-not-lock-you-out)
- [Two installations](#two-installations)
- [Hardware NAT](#hardware-nat)
- [The radio firmware](#the-radio-firmware)
- [Radar channels](#radar-channels)
- [The CPU clock](#the-cpu-clock)
- [Differences from the base port](#differences-from-the-base-port)
- [All patches](#all-patches)
- [What is added to the system](#what-is-added-to-the-system)

## The hardware

| Part | |
|---|---|
| Processor | Broadcom BCM4906, two ARM Cortex-A53 class cores at 1800 MHz |
| Memory | 512 MB, about 491 of them usable |
| Flash | 256 MB NAND |
| 2.4 GHz | Broadcom BCM4366 family, sends on 3 chains |
| 5 GHz | Broadcom BCM4366 family, sends on 4 chains |
| Network | 1 WAN and 4 LAN ports on one built-in switch, all 1 Gbit/s |
| USB | one USB 3 and one USB 2 port |

The ASUS RT-AC2900 is described as the same hardware. Nobody here has tried one.

## The flash

ASUS divides the flash like this:

| Size | Name | Contents |
|---|---|---|
| 1 MiB | bootloader | First stage, board settings, MAC address |
| 95 MiB | firmware slot 1 | One complete firmware |
| 95 MiB | firmware slot 2 | A second one |
| 8 MiB | `misc1` | ASUS settings |
| 47 MiB | `misc2` | `/jffs`, for example Merlin scripts |
| 1 MiB | `misc3` | Crash logs |
| 8 MiB | `data` | Calibration of the radios |
| 1 MiB | | List of bad blocks |

**After the install** OpenWrt is in one slot. Everything else stays as it was, except that `misc3` takes OpenWrt's crash records. Settings
and packages get the rest of that slot, about 63 MB.

**After `one-disk setup`** it looks like this:

| Size | Where | Use |
|---|---|---|
| 8 MiB | slot in use | Second stage of the bootloader, device tree, kernel |
| 32 MiB | slot in use | The system, read-only |
| 0.5 MiB | slot in use | A mark: this layout is in use |
| 188.5 MiB | rest of that slot, most of the other slot, and `misc2` | One disk for settings and packages |
| 8 MiB | start of the other slot | Left as it is: a spare copy of the rescue mode |

The file system on the big disk shows 163 MB, because the flash layer keeps spare blocks for itself. The bootloader, `misc1` and `data` are
write-protected in both layouts. [full-storage.md](full-storage.md) has the steps.

**With a second installation**, both firmware slots hold one: 8 MiB to start it, and the rest for the system, settings and packages. Nothing else
changes. The next section says how the router chooses.

## Why a failed update should not lock you out

The rescue mode is not part of OpenWrt. It is in ASUS' `cferam.000`, the second stage of the bootloader. Every image carries that file
unchanged, and the build checks it.

- **The system does not need the big disk to start.** It has its own 32 MiB. If the disk cannot be read, the router starts with default
  settings in memory: no Wi-Fi and no password. The next update makes a new disk.
- **There is a spare rescue mode.** An update writes the slot in use and the big disk, but never the first 8 MiB of the other slot. If it is
  cut off early, the bootloader can take its second stage from the start of the other slot.
- **The mark is in the slot itself.** By all we have seen, an upload in rescue mode clears the whole slot, and the mark with it. The router is
  then back in the normal layout, whatever the big disk contains.
- **Older images are refused.** An image without patch 0049 could not start in this layout. `sysupgrade` recognises that and stops. The
  rescue mode takes such an image, because the normal layout is back then.

What of this was tried, and where:

- In the virtual router: a damaged disk, an update cut off near its end, a rescue upload to either slot, and the refusal.
- On the real router: only the switch to one disk. A power cut during an update and a start from the spare copy have never been tried
  there.

> [!WARNING]
> Never hold the **WPS** button while turning the router on. According to its code, the bootloader then erases the partition with the
> calibration of the radios. The rescue mode is the **Reset** button.

## Two installations

The bootloader chooses between the two firmware slots, and `dualboot` only sets what it looks at:

- Each slot has a file `cferam.NNN` with a number. A higher number is newer, and 000 is newer than 999.
- The `data` partition holds a saved choice: start the newer one, the older one, or **the newer one once**. If only one slot has something that can start, it takes that.

`dualboot next B` checks both installations first: every start file with its checksum, and every block of both systems. Then it saves
"the newer one once" and reads it back. `data` also holds the calibration of the radios, so it is write-protected. A small kernel module opens it for the moment
of the change and closes it again.

**The way back** is made by the bootloader, not by the installation on trial. With "the newer one once" it first writes "the older one" and only then
starts the newer one. So whatever happens to that one, the next start is the one from before. `/usr/lib/ac86u-boot/trial` runs in the started
installation. After a minute without a problem it changes the choice so that this one stays, and after 10 minutes with one it restarts the router.

There is no "the older one once". If the installation to be tried has the older number, `dualboot next` gives it a newer one. The number is in one
block of its start files. It erases that block, saves the choice, and writes the block again. If the power fails in between, the bootloader finds only
the running installation, and `dualboot next B` goes on from there.

Two gaps remain. A freeze before the watchdog starts, in the first moments of the kernel, needs somebody who turns the router off and on. And if the
power fails in the instant in which the bootloader writes its choice, the choice is lost.

`dualboot setup IMAGE` works in this order:

1. It checks everything that can go wrong before it writes: layout, bad blocks, free memory, the image. The image must have the mark of patch
   0061. It says that this image can switch back.
2. It erases the start files in the other slot. From here on the bootloader finds one installation, the running one.
3. It writes the system and compares it with the image.
4. It writes the start files, with a number that keeps the running installation the chosen one: one higher if the choice is "older", one lower if
   it is "newer".

So the power can fail at any of these steps, and the running installation still starts. That was tried in the virtual router, not on the real one.

The rules of the bootloader were read from its code. On the test router it chose as expected each time.

## Hardware NAT

The chip has a packet engine that Broadcom calls Runner: four small processors that forward packets without the CPU. ASUS' firmware uses it, Linux has
no driver for it. The module `ac86u_runner_nat` in `openwrt/files` is one, written for this port. It loads ASUS' programs into the engine and sets
it up as ASUS' driver does.

1. The first packets of a connection go through Linux as always: firewall, NAT, all rules.
2. Linux then hands the connection to its fast path (`flowtable`). The driver writes it into the tables of the engine.
3. The switch sends the packets of that connection to the engine, which changes the addresses and sends them on, to a cable port or directly to a
   radio. The CPU does not see them.

Limits: IPv4 with TCP or UDP, no login (PPPoE) and no VLAN on the internet side, 127 connections at once. Linux handles everything else, in software.
48 MB of memory are set aside for it. The settings are in `/etc/config/runner_nat`. To turn it off, set Flow offloading type to None or to Software
in LuCI, under Network > Firewall.

The kernel log and `/sys/module/ac86u_runner_nat/parameters/stats` show what it does.

### The switch and the radios

**Cable.** The switch in the chip has several ports towards the inside. Linux keeps the one it always had, port 8. The engine gets port 5. Rules in the
switch send only those connections to port 5 that Linux has already allowed. Everything else still takes the normal way.

**Wi-Fi.** A radio and the driver `brcmfmac` exchange packets through rings in memory. ASUS' programs for the engine can work with such rings,
because ASUS' own Wi-Fi driver uses them, and those of `brcmfmac` have the same layout. So the engine takes over the rings of the radio. The
radio wakes the engine directly over PCIe, without an interrupt for the CPU. Packets for the router itself are passed on to Linux.

### How it was found

Broadcom's source code for a related router is public, but its programs for the engine and its tables differ from those of this router. So it
helped to understand the engine and could not be used as it is. The work was done between 24 and 28 December 2026:

1. **Read and emulate.** ASUS' driver was taken apart, and parts of it ran in an emulator on a computer, to see which values it writes where, and
   what an entry for a connection looks like.
2. **One step at a time on the router:** read the state of the engine, write its memory, start its four processors with a harmless program,
   then with ASUS' programs. Next came the packet buffers, and one packet in a loop.
3. **The first translated packets**, still in a loop inside the chip. The engine did 1.79 million translations a second with short packets, and 1.91 Gbit/s
   with long ones, where the port was the limit.
4. **Real connections by cable**, then the switch rules and the link to OpenWrt's flow offloading.
5. **Wi-Fi:** first uploads over 5 GHz, then downloads, then both radios together.

Two of the faults on the way: clearing the queues of a device that leaves upset the count of packets in use and stopped both radios. And when
the queue to a device was full, the engine dropped packets of Linux without giving their places back. In the emulator, Linux could not
send any more after 256 of them.

## The radio firmware

Each radio has a small processor of its own that runs closed software by Broadcom. Linux loads it at every start and talks to it through the
driver `brcmfmac`. No open replacement is used here.

**2.4 GHz** uses version 10.10.131.116. It is part of a public source release by Zyxel for another device. The author of the base port
found it and chose it, because the version in the usual Linux firmware collection cannot do WPA3 on this chip. One instruction in it is changed
(patch 0039): when it ran the 5 GHz radio, beacons went out much too weak if the power was set to a low limit.

**5 GHz** uses version 10.10.122.20 from ASUS' GT-AC2900, a router with the same radio chip. It does 160 MHz and
works with the hardware NAT. Three things were needed for it:

- It keeps part of its program in the memory of the router and expects 1.3 MB for that. **Without patch 0058 it writes over other memory of the
  router.** The build refuses an image where that patch is missing.
- It has 160 MHz only in its regulatory table `E0/946`. Patch 0060 and a line in `/etc/modules.conf` choose that one.
- It came without WPA3. What an access point needs for it was added, see [openwrt/radio-wpa3](../openwrt/radio-wpa3).

**Calibration.** ASUS measured every router in the factory. At the first start OpenWrt reads these values from the `data` partition and gives
them to the radios. Nothing is written there.

**Power limits.** The firmware contains tables with the allowed channels and power per region, and does not care about the country set in LuCI. The
2.4 GHz radio picks the table by the region code in the calibration data. On the test router that is `E0/962`, a European table. Yours may name
another one. The 5 GHz radio is told to use `E0/946`, see above. The kernel log shows both:

```bash
ssh root@192.168.1.1 'dmesg | grep "regulatory table"'
```

## Radar channels

On 5 GHz, channels 52 to 144 are shared with radar. An access point has to listen for a minute before it uses such a channel, and has to
leave when it hears radar.

The radio firmware can do all of this, but the detector is off until someone turns it on. With the detector off it still reports the check as
passed. The Linux driver neither turned it on nor passed on what the firmware reports.

Patch 0046 does both:

1. It turns the detector on, as the ASUS software does, reads the setting back, and refuses the channel if it is not on.
2. It asks the firmware for its state, every half second during the check and every second after it, and tells the rest of the system.
3. If the detector goes off or the firmware stops answering, it stops the access point.

After radar the channel stays blocked for 30 minutes. The reaction was tested with simulated radar. Whether the detector hears a real one
has not been tested.

## The CPU clock

The CPU gets its clock from a circuit called PLL: 50 MHz x 72 / 2 = 1800 MHz. The driver in `openwrt/files` changes the 72. One step is
25 MHz.

The chip starts this PLL by itself, with fixed values. The registers count only after two "override" bits are set. The names of the registers
and bits are in Broadcom's own GPL source code for its boot firmware.

The driver works like this:

1. It compares the speed calculated from the registers with the measured speed. If they do not match, it changes nothing.
2. It puts the CPU on a fixed 400 MHz clock.
3. It takes over the PLL with the values it already has, then moves the multiplier by one step while the PLL keeps running.
4. It goes back to the PLL and measures again.

It never resets the PLL. Two other outputs of it are in use, and a reset stopped the router when it was tried. These two outputs get faster
together with the CPU. What they feed is not known.

The voltage stays the same: the bootloader leaves the voltage control off, and the router refuses to change it. That is why the limit is
low, and why errors at too high a clock are silent. If a speed above 1800 is set, the service `cpuclock` therefore tests the CPU every hour.
Nothing is stored in the chip, so every start begins at 1800 MHz. [cpu-speed.md](cpu-speed.md) says how to use it.

## Differences from the base port

This port builds on `asus-rt-ac86u` by Daaboulex, who got OpenWrt and WPA3 running on this router. Patches 0001 to 0042 come from there.
What is different here:

- **Radar channels** work (0046).
- **160 MHz** on 5 GHz, with WPA3 (0058 to 0060).
- **Hardware NAT** for cable and both radios (0052 to 0057).
- **One disk** for the unused flash (0049), or a **second installation** in it (0061).
- **WPA3 with newer OpenWrt**: 0043 and 0047 fix what its newer Wi-Fi code broke for these radios. 0023 was reworked.
- **From cable to Wi-Fi**: the switch learns which devices are on Wi-Fi (0044).
- **No memory fence around the radios.** The base port allows each radio only its own 32 MiB, and copies every packet through it. 0048 removes
  that. It frees 64 MiB and saves the copying. In return the closed radio firmware can read and write all of the router's memory, as it can
  with the ASUS firmware. If you want the fence, delete patch 0048 and build your own image (not tested).
- **CPU clock driver**, `health`, `cpucheck`, and crash records that are moved out of the flash.
- **Newer kernel**, 6.18.68.
- **Left out**: the automatic updates of the base port, and extras such as ad blocking and encrypted DNS. You can install packages yourself.

## All patches

Files in [openwrt/patches](../openwrt/patches). `brcmfmac` is the Wi-Fi driver, `hostapd` the program that runs access points.

### Board and image

- **0001** Describes the router to the kernel: memory, flash, ports, buttons, power LED.
- **0002** Adds the router to OpenWrt's image builder and to `sysupgrade`.
- **0003** Lets the build take the bootloader stage of a board from a local folder.
- **0040** Fixes a build tool that ran forever on ARM computers.

### Connections, LEDs, sensors

- **0004** PCIe, through which both radios are connected.
- **0006** USB ports and front LEDs.
- **0009** Hardware random number generator.
- **0011** The power LED is on from the start, as the device tree says.
- **0012** The LED button turns all LEDs off and on.
- **0016** Makes the LED of each radio available to Linux.
- **0017** These LEDs show the state and traffic of the access points.
- **0022** CPU temperature.

### Crashes and restarts

- **0014** Keeps crash records in `misc3`. A CPU that hangs becomes a crash, so the router restarts.
- **0015** Starts the watchdog in a crash, so that a crash that gets stuck still ends in a restart.
- **0021** Keeps the serial console working during a shutdown. Without it, restarts were slow and flash access failed.

### Network switch

- **0018** Sets up the switch once at the start, not several times.
- **0020** Waits 20 ms after the reset of the switch. Without it some starts crashed.
- **0044** Tells the switch which devices are on Wi-Fi, so that one that moves from a cable to Wi-Fi stays reachable.

### Radios and their firmware

- **0005** Adds the Wi-Fi driver and reads the calibration from flash.
- **0008** A missing firmware file is reported as missing, not as an empty file.
- **0013** Fence around the radios' memory access. Undone by 0048.
- **0032** Radio firmware 10.10.131.116, for WPA3.
- **0038** Turns off a transmit mode in which the 2.4 GHz radio failed under load.
- **0039** 5 GHz beacons at full allowed power, by one changed instruction in the radio firmware.
- **0041** Five fixes for `brcmfmac` from newer Linux versions.
- **0048** Removes the fence of 0013.

### Wi-Fi driver

- **0007** Turns on a 2.4 GHz feature without which that radio is not stable.
- **0010** Reports how busy each channel is. Automatic channel selection needs it.
- **0019** Remembers a transmit power that is set before the radio is on.
- **0027** Writes a packet header that the newer firmware can expect from the driver.
- **0028** Signal, speed and counters per device with the newer firmware.
- **0030** Several networks per radio: no leftover interfaces after each restart of Wi-Fi.
- **0033** Restarting one network of a radio no longer silences the others.
- **0034** Shows the details of a device's link: width, streams, modulation.
- **0036** Fixes a crash when a transmit queue is removed while it is in use.
- **0037** Fixes a wrong error value that led to memory access outside an array.
- **0045** Logs which regulatory table each radio uses.
- **0046** Radar channels, see above.

### WPA2 and WPA3

- **0023** `hostapd` describes the network's security in the same way as the firmware. Otherwise devices refuse to join.
- **0024** The driver says which login methods the firmware can offer.
- **0025** Lets OpenWrt's scripts read that list.
- **0042** OpenWrt's Wi-Fi scripts offer only methods from that list.
- **0026** `hostapd` does the WPA3 login, because this firmware leaves it to the computer it is connected to.
- **0029** Announces the newer WPA3 method (hash-to-element) in the beacons.
- **0031** Keeps the default protection of management frames when the firmware refuses to have it set.
- **0035** Answers the join request that the firmware holds back after a WPA3 login.
- **0043** Gives the WPA3 login messages to the right part of the driver. Without it no device could join with WPA3.
- **0047** The end of a WPA3 login no longer runs code meant for clients, which disconnected the access point's own interface after a wrong
  password.

### Storage

- **0049** One disk, see above. Also write-protects the bootloader.
- **0061** A mark in the device tree that says: this image can be a second installation.
- **0062** Another mark: this installation can keep itself after a try.
- **0063** The watchdog runs from the start of its driver on, not only once the system opens it.

### Hardware NAT

- **0052** Sets 48 MB of memory aside for the packet engine.
- **0053** Lets the radios reach the engine over PCIe, to say that they have something for it.
- **0054** A small part of the kernel through which the three drivers find each other.
- **0055** `brcmfmac` hands its packet rings to the engine.
- **0056** The network driver passes on the connections that Linux wants to speed up.
- **0057** Longer queues for downloads over 5 GHz.

### 160 MHz

- **0058** Gives radio firmware of this kind its own piece of memory.
- **0059** Looks for firmware for one radio first, so that both can have different versions.
- **0060** Chooses the regulatory table for each radio.

There are no patches 0050 and 0051.

## What is added to the system

Files in [openwrt/rootfs](../openwrt/rootfs):

| File | What it does |
|---|---|
| `/usr/sbin/health` | Checks radios, errors, clock, temperature, memory, disk and rescue copy. Changes nothing |
| `/usr/sbin/one-disk` | Shows the storage, switches to one disk and back |
| `/lib/upgrade/one-disk.sh`, `/lib/upgrade/one-disk-undo.sh`, `/lib/preinit/25_one_disk` | The parts of it that run in updates and at the start |
| `/etc/init.d/runner-nat`, `/etc/config/runner_nat` | Starts the hardware NAT before the radios, and its settings |
| `/etc/hotplug.d/net/60-wifi-offload` | Loads the firewall again when a radio comes on late, or its connections would stay with the CPU |
| `/etc/hotplug.d/ieee80211/20-wifi160` | Sets 5 GHz to 160 MHz on a new router |
| `/lib/preinit/82_wifi160` | Names the regulatory table for 5 GHz before the driver is loaded |
| `/usr/sbin/cpucheck` | Does the CPU calculate correctly? |
| `/etc/init.d/cpuclock` | Sets the clock and lowers it by 50 MHz after a wrong result, a crash or an early freeze. Does nothing at 1800 |
| `/etc/init.d/ac86u-dualboot` | After a switch, keeps this installation if it runs well, or restarts |
| `/etc/init.d/crashlog` | Moves crash records from flash to `/root/crash` and keeps the newest 10 |
| `/etc/init.d/gro_off` | Turns off GRO, a receive feature that slows this router down |
| `/etc/uci-defaults/90-flow-offloading` | Turns on flow offloading, a shortcut for routed connections, in hardware too |
| `/etc/uci-defaults/91-cpuclock` | Creates the clock setting with 1800 |
| `/etc/uci-defaults/92-port-version` | Shows the version of this port in LuCI |
| `/etc/uci-defaults/93-sqm` | Sets the traffic shaping to the `wan` port. It stays off |

Three packages in [openwrt/files](../openwrt/files) are new too: the CPU clock driver, the hardware NAT, and `dualboot` with its page in LuCI.

Traffic shaping (SQM) does not see offloaded connections. [sqm.md](sqm.md) says how to turn the offloading off.
