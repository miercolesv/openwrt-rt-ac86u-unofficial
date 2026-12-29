# Set up Wi-Fi

Wi-Fi is off after the install. You turn it on once for each band, 2.4 GHz and 5 GHz.

## Turn it on

In LuCI, open Network > Wireless. For each of the two networks called `OpenWrt`, click Edit:

1. **The country first.** Device Configuration > General Setup > Country Code. Without it, the radar channels do not work.
2. **The channel.** Device Configuration > General Setup > Operating frequency. See [below](#which-channel). On a new router, 5 GHz is set to
   channel 36 and 160 MHz already. If the channel you want is not in the list, save the country with Save & Apply first and open Edit again.
3. **The name.** Interface Configuration > General Setup > ESSID. Both bands can have the same name.
4. **The password.** Interface Configuration > Wireless Security. Choose `WPA2-PSK/WPA3-SAE Mixed Mode` as Encryption and enter a key with at
   least 8 characters. Without this step the network is open to everybody.
5. Click Save.

Then click Enable at the first network. LuCI applies everything at once, so wait until its message is gone. Then click Enable at the second
one.

5 GHz takes about a minute longer, because the router listens for radar first.

When both are on, Network > Wireless looks like this. The picture is from an earlier build at 80 MHz, with a device connected by WPA3 (addresses
covered):

![Wireless Overview in LuCI: 2.4 GHz on channel 1, 5 GHz on channel 100, one device connected with WPA3 at 866.7 Mbit/s](images/wireless.png)

With the mixed mode, newer devices use WPA3 and older ones WPA2. If a device does not find or join the network, try `WPA2-PSK`. WPA3 at
160 MHz is new, and only two devices have used it so far.

## Which channel

| Band | Channel | Width |
|---|---|---|
| 2.4 GHz | 1, 6 or 11, whichever is least busy | 20 MHz |
| 5 GHz, fastest | 36 | 160 MHz |

**160 MHz is twice as wide as 80** and up to about 940 Mbit/s fast, but only for devices that can use it. Others connect at 80 MHz or less.
It covers channels 36 to 64, or 100 to 128. Both include radar channels, so the router listens for a minute **at every start** before 5 GHz comes
on. If it hears radar later, it leaves these channels, and they stay blocked for 30 minutes. The network may be narrower or off in that time. A
restart ends that.

If 5 GHz has to be there at once, take channel 36 with 80 MHz. That needs no waiting.

This was tested with **simulated radar only**, at 160 MHz on channel 36. Nobody has tested whether the router hears a real one. Channels 100 to 128
at 160 MHz were not tried with the firmware in this image.

## Which rules the radios follow

The radios take their limits from a table in their own firmware. **The country in LuCI does not choose it.** Set the country anyway: OpenWrt
needs it for the radar channels.

- **2.4 GHz** follows the region stored in the router at the factory. On the test router, and on the one of the base port, that is `E0/962`, a
  European table. A router sold elsewhere may have another one.
- **5 GHz** always uses the European table `E0/946`, whatever is stored in the router. It is the one with 160 MHz.

This shows both:

```bash
ssh root@192.168.1.1 'dmesg | grep "regulatory table"'
```

If you live outside Europe, check which channels and what power are allowed where you are. Do not use 5 GHz with this image where those rules do
not fit.

A new router is set to 12 dBm on 5 GHz, a careful value: the limits in that table were not measured. The setting is Device Configuration > General
Setup > Maximum transmit power. Four antennas together send about 6 dB more than one, and the European limit on channels 36 to 64 is 23 dBm.

## What speed to expect

Measured near the test router:

- **5 GHz, 160 MHz wide**, a computer with two antennas: 900 to 940 Mbit/s down. The network ports, at 1 Gbit/s, allow no more. Uploads were not
  measured the same way.
- **5 GHz, 80 MHz wide**: about 630 to 650 Mbit/s down.
- **2.4 GHz**, 20 MHz wide: about 100 Mbit/s.

Through walls it is less. The ASUS firmware was not measured for comparison.

At these speeds the packet engine of the router does most of the work, past the CPU ([hardware NAT](how-it-works.md#hardware-nat)).

## What does not work

- Mesh (802.11s) and monitor mode.
- Not tested here: guest networks, and the router as a Wi-Fi client or repeater. The author of the base port ran two networks per band.

## Check it

Network > Wireless lists both networks, with channel and connected devices. While the router listens for radar, 5 GHz is not on yet. Look again
after a minute.
