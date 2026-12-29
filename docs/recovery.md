# When something goes wrong

Try these from top to bottom, the mildest first.

| What you see | What to do |
|---|---|
| Something seems wrong, but the router answers | [Ask the router](#1-ask-the-router) |
| No access after you changed a setting | [Wait 2 minutes](#2-wait-after-a-bad-change) |
| Password forgotten, or settings broken | [Factory reset](#3-factory-reset) |
| `NOT IN USE`, or your settings are gone after a restart | [Damaged disk](#4-damaged-disk) |
| No answer after an upload in rescue mode | Wait 2 minutes, turn the router off and on. Set the computer to automatic (DHCP) |
| No 5 GHz in the first minute | Normal on channels 52 to 144: it listens for radar |
| It does not start at all | [Rescue mode](#5-rescue-mode) |

> [!CAUTION]
> Never hold **WPS** while you turn the router on. According to the bootloader's code, that erases the calibration of the radios. The rescue
> mode is the **Reset** button.

## 1. Ask the router

```bash
ssh root@192.168.1.1 health
```

It changes nothing and shows no names, addresses or passwords.

The released images up to v0.9.3-beta.4 do not have this command, only images you [built yourself](build.md). Without it, look at Status >
Overview and at Status > System Log in LuCI.

### What health tells you

| Message | What to do |
|---|---|
| `Not ready yet` | Wait a minute and ask again |
| `2.4 GHz is not on` or `5 GHz is not on` | Check channel and country in LuCI. If you changed nothing, restart the router |
| `radio ... was not found` | Turn the router off and on. If it comes back, report it with this output |
| `failures since the start` | Restart the router. If it comes back, report it with this output |
| `CPU at ... because ...` | A too high speed was lowered, see [CPU speed](cpu-speed.md#what-watches-over-it) |
| `CPU at ... MHz, not ... as set` | The speed could not be set. [Set it again, or go back to 1800](cpu-speed.md) |
| `CPU at ... MHz, faster than the ... set` | A speed was saved but not applied. Run the command it names |
| `... C is hot` | Give it more air, and set the CPU to 1800 MHz |
| `only ... MB of memory free` | Restart the router. If it comes back, remove packages you added |
| `settings are kept in memory only` | [Damaged disk](#4-damaged-disk) |
| `the start did not finish` | Save your settings (LuCI, Generate archive), then restart. They may be lost |
| `no spare copy of the rescue mode` | The router works. But if an update is cut off, there may be no rescue mode left to repair it |

## 2. Wait after a bad change

If a change in LuCI cuts you off, do nothing for 2 minutes. LuCI takes back a change that your browser cannot confirm within 90 seconds.
This does not work for changes made in the Terminal.

## 3. Factory reset

This erases all settings and added packages. The size of the disk stays. Afterwards the router is at `192.168.1.1`, without a password
and with Wi-Fi off, as after the install.

**In LuCI**: System > Backup / Flash Firmware > Perform reset.

**In the Terminal**, without another question:

```bash
ssh root@192.168.1.1 factoryreset -y -r
```

This command was tested in a virtual router.

**With the Reset button**, while the router is running: hold it for 5 seconds or a little longer, until the power LED blinks fast, then let
go. Pressed only briefly, it restarts the router.

**If the settings stop the start**, there is OpenWrt's failsafe mode:

1. Give the computer the fixed address `192.168.1.10`, netmask `255.255.255.0`, and connect it to **LAN1**.
2. Turn the router off and on. As soon as the power LED starts to blink, tap the **LED button** about twice a second, for 10 seconds.
3. Log in with `ssh root@192.168.1.1`, without a password. If the computer warns about a changed host identification, run
   `ssh-keygen -R 192.168.1.1` first.
4. Erase the settings with `factoryreset -y -r`. The router restarts.
5. Set the computer back to automatic (DHCP).

The Reset button and the failsafe mode are described by the author of the base port and were tested there, not here. Step 4 has not been
tested in the failsafe mode. If it does not work, use the [rescue mode](#5-rescue-mode).

## 4. Damaged disk

If the [big disk](full-storage.md) cannot be read, the router still starts, but with default settings that it forgets at every restart.
This shows it:

```bash
ssh root@192.168.1.1 one-disk
```

If it says `Set up, but NOT IN USE`, install the image again. That makes a new, empty disk. If your computer
warns about a changed host identification, run `ssh-keygen -R 192.168.1.1` first.

```bash
cd ~/Downloads && scp -O openwrt-unofficial-rt-ac86u-v0.9.3-beta.4.bin root@192.168.1.1:/tmp/fw.bin
```

```bash
ssh root@192.168.1.1 sysupgrade /tmp/fw.bin
```

Then restore your backup in LuCI, if you have one. This was tested in a virtual router.

## 5. Rescue mode

The rescue mode does not need a working OpenWrt. Follow the install guide from [step 3](install.md#3-start-the-rescue-mode) to the end.
Afterwards you have default settings and the normal 63 MB. You can then [unlock the full storage](full-storage.md) again.

With [two installations](dual-boot.md), the upload replaces one of them. We do not know which one, so treat the settings of both as lost.

**If the rescue mode does not answer:**

- Is the cable in a LAN port, and does the computer have the address `192.168.1.10`?
- Did you hold Reset *before* you turned the router on, until the power LED blinked slowly?
- Is the computer's Wi-Fi off?

If it still does not answer, we know of no other way without opening the router.

## Back to ASUS or Merlin firmware

1. Get the firmware for the RT-AC86U. If it is a zip file, unpack it. You need the file that ends in `.w`.
2. Start the [rescue mode](install.md#3-start-the-rescue-mode).
3. Send that file instead of the image, with its own name in place of `FIRMWARE.w`.

On macOS:

```bash
cd ~/Downloads && printf 'binary\nput FIRMWARE.w\nquit\n' | tftp 192.168.1.1
```

On Linux:

```bash
cd ~/Downloads && tftp -v -m binary 192.168.1.1 -c put FIRMWARE.w
```

4. The upload takes 3 to 4 minutes. Then **wait 2 minutes and turn the router off and on**.
5. Set the computer back to automatic (DHCP) and give the router time. The first start of the ASUS firmware can take several minutes.
6. Open the address that the network settings of the computer show as router or gateway.

This worked with ASUS and with Merlin firmware during the first tests, before OpenWrt was in use on the test router. It has **not** been tried
since then, and never with the full storage. In that case `/jffs` will most likely be empty. The old ASUS settings should still be there.
