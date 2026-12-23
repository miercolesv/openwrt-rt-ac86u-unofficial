# Set up Wi-Fi

Wi-Fi is off after the install. You turn it on once for each band, 2.4 GHz and 5 GHz.

## Turn it on

In LuCI, open Network > Wireless. For each of the two networks called `OpenWrt`, click Edit:

1. **The country first.** Device Configuration > General Setup > Country Code. Without it, the radar channels do not work.
2. **The channel.** Device Configuration > General Setup > Operating frequency. See [below](#which-channel). If the channel you want is
   not in the list, save the country with Save & Apply first and open Edit again.
3. **The name.** Interface Configuration > General Setup > ESSID. Both bands can have the same name.
4. **The password.** Interface Configuration > Wireless Security. Choose `WPA2-PSK/WPA3-SAE Mixed Mode` as Encryption and enter a key with at
   least 8 characters. Without this step the network is open to everybody.
5. Click Save.

Then click Enable at the first network. LuCI applies everything at once, so wait until its message is gone. Then click Enable at the second
one.

When both are on, Network > Wireless looks like this. Here a device is connected with WPA3 on 5 GHz (addresses covered):

![Wireless Overview in LuCI: 2.4 GHz on channel 1, 5 GHz on channel 100, one device connected with WPA3 at 866.7 Mbit/s](images/wireless.png)

With the mixed mode, newer devices use WPA3 and older ones WPA2. If an old device does not find or join the network, try `WPA2-PSK`.

## Which channel

| Band | Channel | Width |
|---|---|---|
| 2.4 GHz | 1, 6 or 11, whichever is least busy | 20 MHz |
| 5 GHz, strongest | 100 | 80 MHz |
| 5 GHz, no waiting | 36 | 80 MHz |

**Channel 100 sends much stronger** than 36 to 48: 20.5 instead of 13.25 dBm per antenna. The radio itself reported these values on the test
router. What that means for the range was not measured.

The price is a minute of waiting. Channels 52 to 144 are shared with radar, so the router listens for a minute **at every start** before
5 GHz comes on. If it hears radar later, it changes the channel, and the old one stays blocked for 30 minutes.

This was tested on channels 52 and 100, with **simulated radar only**. Nobody has tested whether it hears a real one.

## Which rules the radios follow

The radios take their limits from a table in their own firmware. The region stored in the router at the factory chooses the table. **The
country in LuCI does not change it.** Set it anyway: OpenWrt needs it for the radar channels.

On the test router, and on the one of the base port, the region is `E0/962`, a European table. In it, channels 14, 120 to 128 and 149 to 165
are off. A router sold elsewhere may have another region. This shows yours:

```bash
ssh root@192.168.1.1 'dmesg | grep "regulatory table"'
```

If you live outside Europe, or your router names another table, check which channels and what power are allowed where you are.

You can lower the power under Device Configuration > General Setup > Maximum transmit power. On channel 100 we estimate about 28 dBm for all
antennas together. The European limit there is 30 dBm, or 27 for devices that do not adjust their power by themselves.

## What speed to expect

Measured near the test router:

- **5 GHz**, 80 MHz wide, device with two antennas: 590 to 630 Mbit/s from the internet. The radio link was the limit, not the router.
- **2.4 GHz**, 20 MHz wide: about 100 Mbit/s.

Through walls it is less. The ASUS firmware was not measured for comparison.

## What does not work

- Mesh (802.11s) and monitor mode.
- Not tested here: guest networks, and the router as a Wi-Fi client or repeater. The author of the base port ran two networks per band.

## Check it

```bash
ssh root@192.168.1.1 health
```

It lists both bands with channel and number of devices. Right after a start, and while the router listens for radar, it says
`Not ready yet`. Ask again after a minute.
