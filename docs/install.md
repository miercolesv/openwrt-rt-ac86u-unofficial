# Install OpenWrt

About 20 minutes (estimate). You will be offline from step 3 to step 6. Read the page once before you start, and keep it and
[When something goes wrong](recovery.md) open on a phone with mobile data, or print them.

> [!CAUTION]
> - The rescue mode is the **Reset** button. **Never hold WPS while you turn the router on.** According to the bootloader's code, that erases
>   the calibration of the radios. It was measured in the factory for this one router.
> - **Never cut the power** while something is being installed.
> - After the upload, **wait 2 minutes, then turn the router off and on**. It does not start by itself.

## Does it fit your router?

- **RT-AC86U**: yes. This port was tested on one, the port it builds on was tested on another. Other hardware revisions are not tested.
- **RT-AC2900**: described as the same hardware, but nobody here has tried it.
- Anything else: no. Do not install it.

## What you need

- A computer with a network port and a cable. The commands are for the Terminal on macOS or Linux. There is a
  [hint for Windows](#windows), not tested.
- These four files from the [Releases page](../../../releases), all in your Downloads folder:
  `openwrt-unofficial-rt-ac86u-v0.9.3-beta.4.bin`, `SHA256SUMS`, `backup.sh` and `update.sh`.
- The login of your internet provider, if it needs one. The settings of the ASUS firmware are not taken over.
- For the way back: the ASUS firmware for the RT-AC86U, from the ASUS support page. If it is a zip file, unpack it and keep the file that ends
  in `.w`.

On Linux, install the program for the upload now too. On Debian or Ubuntu:

```bash
sudo apt-get install tftp-hpa
```

## 1. Check the download

On macOS:

```bash
cd ~/Downloads && shasum -a 256 -c SHA256SUMS
```

On Linux:

```bash
cd ~/Downloads && sha256sum -c SHA256SUMS
```

The line with the image must end in `OK`. If not, delete the image and `SHA256SUMS` and download both again. Their names must not have a
`(1)` or similar added.

## 2. Back up the router

Each router has its own radio calibration, measured in the factory. This copies it to your computer, with the rest of the flash.

1. In the ASUS or Merlin web page, open Administration > System and set Enable SSH to **LAN only**.
2. Run this. In place of `admin`, put the user name for the router's web page, and in place of `192.168.50.1` the address of that page:

```bash
cd ~/Downloads && bash backup.sh admin@192.168.50.1
```

The first time, the Terminal asks whether you want to continue connecting. Type `yes`. Then enter the password of the router's web page.
Nothing is shown while you type.

It reads everything twice, so it takes a while. Lines with `CHANGED WHILE READING` are normal for parts that are in use. **Go on only if the
last line says `nvram and data are verified`.** If you see `NOT SAFE TO INSTALL YET`, run it again.

The copy is in the folder `backup` in your Downloads folder. Keep it private: it contains passwords and addresses. There is no guide for
writing it back, but without the copy there would be nothing to write back.

The script has been tested with a simulated router only, not with a real one yet.

## 3. Start the rescue mode

Do not use the update page of the ASUS firmware. That was tried once with a very early build, and the router did not come up.

1. Connect the computer to a **LAN** port of the router. Unplug the router's WAN cable and turn off Wi-Fi on the computer.
2. In the network settings of the computer, give the wired connection a fixed address: `192.168.1.10`, netmask `255.255.255.0`, router or
   gateway empty.
3. Turn the router off.
4. Hold **Reset**, turn the router on, and let go when the power LED blinks slowly.
5. Check that it answers:

```bash
ping -c 3 192.168.1.1
```

Every answer must say `ttl=100`. Another number means that this is not the rescue mode, or not this router.

## 4. Send the image

On macOS:

```bash
cd ~/Downloads && printf 'binary\nput openwrt-unofficial-rt-ac86u-v0.9.3-beta.4.bin\nquit\n' | tftp 192.168.1.1
```

On Linux:

```bash
cd ~/Downloads && tftp -v -m binary 192.168.1.1 -c put openwrt-unofficial-rt-ac86u-v0.9.3-beta.4.bin
```

It takes about 40 seconds and ends with a line like `Sent 17301524 bytes`. The number is the size of the file.

If it says `Transfer timed out` instead, nothing was installed. Check the cable and the `ping`, turn off the firewall of the computer for
the moment, and try again. The router answers from another port, and many firewalls block that.

The macOS way was used on the real router. The Linux command was tried with a test server.

## 5. Turn it off and on

1. **Wait 2 minutes.** The router is still writing, and there is nothing to see.
2. Turn it off and on, **without holding a button**.
3. Set the network of the computer back to automatic (DHCP). If you turned off its firewall, turn it on again.

After about a minute, http://192.168.1.1 opens the login page. https://192.168.1.1 works too. The browser warns there once, because the router
made the certificate itself.

## 6. Log in

1. Log in as `root`, without a password.

   ![Login page: user name root, password empty](images/login.png)

2. **Set a password right away**: System > Administration.

   ![Router Password page with two fields and Save](images/password.png)

3. Plug the WAN cable in again. Keep the computer on the cable, with its Wi-Fi off, until you are done with the next page.

If your provider hands out the address by itself (DHCP), the internet works now. If it needs a login, enter it under Network > Interfaces,
at `wan`.

**Behind another router**, both may use `192.168.1.1`, and then the internet does not work. Give this one another address, for example
`192.168.2.1`:

1. Network > Interfaces, Edit at `lan`, change the IPv4 address, Save, then Save & Apply. If LuCI warns about the connection, click Apply
   checked.
2. Unplug the network cable from the computer, plug it in again and open http://192.168.2.1. After 90 seconds without that, LuCI takes the
   change back.

Use the new address in the other guides, and write `HOST=root@192.168.2.1 bash update.sh ...` for the script. Only the rescue mode always
stays at `192.168.1.1`.

If the Terminal later says that the host identification has changed, that is because of the new system on the router. This forgets the old
one:

```bash
ssh-keygen -R 192.168.1.1
```

## Next

Decide what to do with the rest of the flash, where the old firmware still is. You can do one of these, or leave it as it is:

- **[Unlock the full storage](full-storage.md)**: 163 MB instead of 63 for settings and packages. Do it before you install packages, because they
  would be lost.
- **[Set up a second installation](dual-boot.md)**, to switch between the two.

After that, [set up Wi-Fi](wifi.md). It is off until then.

Something did not work? See [When something goes wrong](recovery.md).

## Windows

**Not tested.** Two ways that should work:

- Turn on "TFTP Client" in "Turn Windows features on or off". Then send the image in the Command Prompt:

```bat
cd %USERPROFILE%\Downloads && tftp -i 192.168.1.1 put openwrt-unofficial-rt-ac86u-v0.9.3-beta.4.bin
```

- ASUS' own program, Firmware Restoration, talks to the same rescue mode. Whether it accepts this image is not known.

Everything else on this page stays the same, the 2 minutes and the restart above all. `backup.sh` and `update.sh` need Linux or macOS.
