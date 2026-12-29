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

Use a cable and do not cut the power.

> [!WARNING]
> **There is no automatic way back** if the other installation does not start. Turning the router off and on does not help, because the choice
> stays. You would need the [rescue mode](recovery.md#5-rescue-mode), and an upload there may replace either of the two.

**In LuCI:**

1. Open System > Dual Boot. The one that runs shows `Running · Default`.
2. Click **Select slot B** and confirm. Wait until B shows `Selected for next boot`.
3. Click **Reboot into slot B** and confirm.

**In the Terminal** it is the same in two steps. Go on to the second only if the first ends with `Slot B selected persistently`:

```bash
ssh root@192.168.1.1 'dualboot verify && dualboot next B'
```

```bash
ssh root@192.168.1.1 reboot
```

To go back, do the same with A. The choice stays until you change it, also after a power cut.

Changed your mind before the restart? Select the one that is running again: `dualboot next A`.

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
same letter twice. If not, restart, or select the running one again.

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
