# Run the CPU faster

ASUS runs the CPU at 1800 MHz. You can set it higher.

> [!IMPORTANT]
> **The released images v0.9.3-beta.1 to beta.3 start with 1950 MHz**, on a router where no speed was set before. If you do not want that,
> [turn it off](#turn-it-off). An image you [build yourself](build.md) starts with 1800.

## Is it worth it?

Mostly not. Routing reaches the full speed of a 1 Gbit/s line at 1800 MHz already, and hardware NAT hardly needs the CPU. A faster CPU helps where the CPU is the limit,
for example with a VPN. ChaCha20, the encryption of WireGuard, was **about 17 % faster at 2100 MHz**. That speed turned out to be too
high, so expect less.

> [!WARNING]
> **Errors at too high a speed are silent.** The router does not freeze and shows no message, it just calculates wrong. A wrong result can
> end up in a file or a setting. If the router has to be reliable, leave it at 1800.

## What one router could do

| Speed | Result |
|---|---|
| 2000 MHz | no error in 10 seconds. In use on the test router since 23 December 2026, not proven over a longer time |
| 2050 MHz | no error in 30 seconds |
| 2100 MHz | wrong result after 25 seconds |

Your router can have a lower limit. The voltage cannot be raised.

## Find your speed

**1.** Make a backup of your settings: LuCI, System > Backup / Flash Firmware > Generate archive.

**2.** Set the first step, 1850:

```bash
ssh root@192.168.1.1 'uci set system.cpuclock.mhz=1850; uci commit system; /etc/init.d/cpuclock restart'
```

**3.** Let the router calculate for 60 seconds and compare the results:

```bash
ssh root@192.168.1.1 cpucheck 60
```

- `all correct`: go on.
- `WRONG RESULT`: this is too fast.
- The router freezes: this is too fast too. Turn it off and on, and set a lower speed right away. Otherwise it goes on with almost the same
  speed, or the same.

**4.** See whether the speed is really set, in MHz, and how warm the router is, in thousandths of a degree:

```bash
ssh root@192.168.1.1 'cat /sys/module/bcm4908_cpuclock/parameters/mhz /sys/class/thermal/thermal_zone0/temp'
```

**5.** Repeat 2 to 4 with 1900, 1950 and 2000, always 50 more.

When a speed fails, set one that is **at least 100 lower**. A minute without an error proves little: 2100 MHz passed a test of 10 seconds
before it failed in a longer one. So run a longer test at the speed you want to keep. This one takes 10 minutes:

```bash
ssh root@192.168.1.1 cpucheck 600
```

## What watches over it

Above 1800 MHz the router tests itself, one minute after the start and then every hour, for 5 seconds. It lowers the speed by 50 MHz, for
good, when

- a result is wrong,
- the last run ended in a crash,
- the last run ended within 10 minutes. Pulling the plug in that time counts too, a normal restart does not.

The system log says why. `health` says it too, if the image has that command. To clear that, set a speed again as in step 2.

This makes it safer, not safe: an error between two tests goes unnoticed. It has been tested with a simulation, not with a real error on a
real router.

## Turn it off

```bash
ssh root@192.168.1.1 'uci set system.cpuclock.mhz=1800; uci commit system; /etc/init.d/cpuclock restart'
```

The router also starts every time at 1800 MHz and changes the speed only at the end of the start.
