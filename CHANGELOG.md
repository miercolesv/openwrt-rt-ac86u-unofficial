# Changelog

## Not released yet

- The Dual Boot page looks like the rest of LuCI, and shows the kernel of each installation. So does `dualboot list`.

## v0.9.3-beta.4

- **Dual boot comes back by itself.** The other installation starts for a try. It stays if it runs well for a minute, otherwise the one from before starts again.
  New: `dualboot keep` and `dualboot next B --keep`. [Guide](docs/dual-boot.md#switch)
- LuCI over HTTPS, https://192.168.1.1, with a certificate that the router makes itself. `http://` still works.
- The watchdog also covers the start of the kernel.

## v0.9.3-beta.3

- `dualboot setup IMAGE` puts a second installation into the half of the flash that is not in use. [Guide](docs/dual-boot.md)
- `dualboot` and its page in LuCI work with any two installations of this port from this version on, and say what is missing if there is one.
- The source code here is that of the release again, except for [a few scripts](docs/build.md#your-image-and-the-released-one).

## v0.9.3-beta.2

- WPA3 on 5 GHz at 160 MHz, mixed with WPA2.

## v0.9.3-beta.1

- 160 MHz on 5 GHz, with radio firmware of its own for that band.
- Hardware NAT for cable and both radios.
- `dualboot`, a command and a page in LuCI to switch between two installations.
- The CPU starts at 1950 MHz instead of 1800.

## v0.9.0-beta.1

First public version. OpenWrt main at commit `a2147fdafc`, kernel 6.18.68.

- Wired network, both radios with WPA2 and WPA3, radar channels, USB, LEDs and CPU temperature.
- `one-disk`: joins the unused flash to one disk of 163 MB for settings and packages, instead of 63 MB. Optional.
- `health`: checks the router and gives a verdict.
- CPU clock above 1800 MHz as an option, with a guard that lowers it after an error. Off by default.
- Tools for the computer: `backup.sh` before the first install, `update.sh` for updates.

It is a beta because a nearly identical build ran on one router only, and this exact image has not run on a router yet.
[docs/testing.md](docs/testing.md) lists what was tested and what was not.
