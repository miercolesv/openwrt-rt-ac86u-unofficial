# Changelog

## v0.9.0-beta.1

First public version. OpenWrt main at commit `a2147fdafc`, kernel 6.18.68.

- Wired network, both radios with WPA2 and WPA3, radar channels, USB, LEDs and CPU temperature.
- `one-disk`: joins the unused flash to one disk of 163 MB for settings and packages, instead of 63 MB. Optional.
- `health`: checks the router and gives a verdict.
- CPU clock above 1800 MHz as an option, with a guard that lowers it after an error. Off by default.
- Tools for the computer: `backup.sh` before the first install, `update.sh` for updates.

It is a beta because a nearly identical build ran on one router only, and this exact image has not run on a router yet.
[docs/testing.md](docs/testing.md) lists what was tested and what was not.
