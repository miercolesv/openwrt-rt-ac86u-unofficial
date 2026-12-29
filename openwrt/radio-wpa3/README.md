# WPA3 for the 160 MHz radio firmware

5 GHz runs Broadcom's radio firmware 10.10.122.20 from ASUS' GT-AC2900, because it can do 160 MHz. That firmware knows WPA2 only. The files
here add what an access point needs for WPA3. The WPA3 login itself runs in `hostapd` on the router.

You do not need them to build an image: `scripts/get-firmware.py` takes the finished file from a release.

| File | |
|---|---|
| `wpa3.c`, `entry.S`, `link.ld` | The addition. It goes into a gap of the firmware that is not used otherwise |
| `build.py` | Compiles it, puts it in and points the firmware to it. Refuses any other firmware |
| `test.py` | Runs the changed functions in an emulator. The chip's own ROM is imitated there |

The unchanged firmware is not in this repository, because it belongs to Broadcom. It is in the image of release v0.9.3-beta.1, as
`/lib/firmware/brcm/brcmfmac4366c-pcie.asus,rt-ac86u-pci1.bin`. To make the file with WPA3 from it:

```bash
sudo apt-get install -y gcc-arm-none-eabi
```

```bash
python3 openwrt/radio-wpa3/build.py UNCHANGED.bin WITH-WPA3.bin
```

Another version of the compiler can give another checksum than the one in `scripts/image.py`. `test.py` also needs the Python package
`unicorn`.

It runs on the test router since 28 December 2026. Two devices logged in with WPA3 at 160 MHz. Not tried: a wrong password, a network with
WPA3 alone, devices that know only WPA2.
