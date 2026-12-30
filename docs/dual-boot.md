# Two installations (dual boot)

The flash has room for two complete installations, A and B. Only one runs at a time. Each has its own settings, packages, password and SSH key,
and about 64 MB of space. One can stay as it is while you try something on the other.

It is either this or [the full storage](full-storage.md). The one disk of 163 MB takes the space of the second installation.

## Do I have two?

```bash
ssh root@192.168.1.1 dualboot status
```

| Answer | Meaning |
|---|---|
| `Running A   Next A` and a version | Two installations. A runs now and at the next start |
| `Running A   Next B` and a version | Two installations. A runs now, B at the next start |
| The same, and a line with `Trial` | A runs for a try. It stays after a minute, see [Switch](#switch) |
| It mentions `dualboot setup IMAGE` | One installation. The next section adds the second |
| `unsupported layout or selector` | An image before v0.9.3-beta.3 with one installation, or something unexpected. [Update](update.md) first |

After a first install the running one can be A or B. That makes no difference.

## Set up the second one

> [!WARNING]
> This **erases the other half of the flash** for good: the old ASUS or Merlin firmware, or the installation there with its settings. The
> one that is running is not changed.
>
> It worked on the test router, over an older installation of this port. Next to the ASUS firmware, as after a first install, it was tested in
> a [virtual router](testing.md#in-a-virtual-router) only.

You need v0.9.3-beta.3 or later on the router, a cable, and stable power. In the commands, `IMAGE.bin` stands for the name of the image, the
same as for an [update](update.md).

**1.** [Save your settings](update.md#in-luci): LuCI, System > Backup / Flash Firmware > Generate archive.

**2.** Copy the image to the router:

```bash
cd ~/Downloads && scp -O IMAGE.bin root@192.168.1.1:/tmp/new.bin
```

**3.** Check. This changes nothing. It says what would be erased:

```bash
ssh root@192.168.1.1 dualboot setup /tmp/new.bin
```

Go on only if the last line is `The image is fine. Nothing was changed yet. To go on, add --confirm to the command.`

**4.** Erase the other half and write the image there. It takes about a minute. Do not cut the power:

```bash
ssh root@192.168.1.1 dualboot setup /tmp/new.bin --confirm
```

At the end it says `holds the second installation now`. The router still starts the one that is running. If it stops with an error, that one
still starts too, and you can run the command again.

## Switch

The other installation starts **for a try**. If it runs well for a minute, it stays. If not, the present one comes back by itself. Do not cut the
power while you select.

**In LuCI:**

1. Open System > Dual Boot. The one that runs shows `Running · Default`.
2. Click **Try slot B** and confirm. Wait until B shows `Tried at the next start`.

   ![Dual Boot page in LuCI: a table with the status and kernel of both slots. Slot A is running and the default, slot B is on standby, with the button Try slot B](images/dual-boot.png)

   In v0.9.3-beta.4 the page looks different, the buttons are the same.

3. Click **Reboot into slot B** and confirm.

**In the Terminal** it is the same in two steps. Go on to the second only if the first ends with `Slot B selected for a try`:

```bash
ssh root@192.168.1.1 dualboot next B
```

```bash
ssh root@192.168.1.1 reboot
```

To go back, do the same with A. Once an installation has stayed, it starts every time until you choose the other one, also after a power cut.

Changed your mind before the restart? Select the one that is running again: `dualboot next A`.

### When it comes back by itself

| The new one | What happens |
|---|---|
| cannot be loaded, crashes or freezes | The router restarts and the one from before starts |
| starts, but has no network, or neither SSH nor LuCI | After 10 minutes the router restarts, and the one from before starts |
| is restarted or loses power in the first minute | The one from before starts. Try again |

`dualboot status` and LuCI then say that the other one was tried and did not stay.

- **Wi-Fi and the internet are not checked.** If you use the router over Wi-Fi only, have a cable ready: a new installation starts with Wi-Fi off.
- **Do not update or restart during the try.** `dualboot status` says `Trial` as long as it lasts. `dualboot keep`, or **Keep slot B** in LuCI, ends it at once.
- If the router shows no sign of life for some minutes, turn it off and on once.
- **The other one must have v0.9.3-beta.4 or later** to stay by itself. An older one runs until the next restart, and `dualboot status` says so. Renew it with
  `dualboot setup`, or start it for good with `dualboot next B --keep`. After that there is no automatic way back.

On the test router, one try stayed, and one that was restarted too early led back to the installation from before. Crashes, a missing network and power
cuts were tested in a [virtual router](testing.md#in-a-virtual-router) only.

## After the switch

**The first time**, the new installation is like a new router: address `192.168.1.1`, user `root`, no password, Wi-Fi off. Set a password right
away, under System > Administration. Then [set up Wi-Fi](wifi.md).

Later, log in with the password of **that** installation. Wi-Fi, the address of the router and everything else are its own too.

If the Terminal says that the host identification has changed, that is the other SSH key. This forgets the old one:

```bash
ssh-keygen -R 192.168.1.1
```

## Updates

An [update](update.md) goes to the installation that is running. The other one stays as it is. Before you update, `dualboot status` must show the
same letter twice. If not, wait until the try is over, restart, or select the running one again.

To update the other one, start it and update it there. `dualboot setup` works too, but erases its settings.

## If you have the full storage

`dualboot setup` refuses, because there is no other half. You can go back to the normal layout first. That keeps your settings, but **not the
packages you added or other files**. It has run on one real router only, once. This checks whether it is possible and changes nothing:

```bash
ssh root@192.168.1.1 one-disk undo --check
```

This does it. The router restarts twice, so do not cut the power:

```bash
ssh root@192.168.1.1 one-disk undo --confirm
```

## Do not

- **Run `one-disk setup`** with two installations. It takes part of the other one.
- **Use the rescue mode if you can avoid it.** An upload there replaces an installation.
- **Copy an image into the other half by hand.** A mistake there can leave a router that does not start.
