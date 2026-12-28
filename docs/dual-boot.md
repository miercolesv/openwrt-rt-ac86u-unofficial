# Two installations (dual boot)

The flash has room for two complete installations, A and B. Only one runs at a time. Each has its own settings, packages, password and SSH key,
and about 64 MB of space. One can stay as it is while you try something on the other.

> [!IMPORTANT]
> **There is no installer for the second one yet.** It was set up once, on the test router, with steps made for that router. After a normal
> [install](install.md) you have one installation, and the switch below refuses to work. Please do not try to copy an image into the other half by
> hand: a mistake there can leave a router that does not start.

It is either this or [the full storage](full-storage.md). The one disk of 163 MB takes the space of the second installation.

## Do I have two?

```bash
ssh root@192.168.1.1 dualboot status
```

| Answer | Meaning |
|---|---|
| `Running A   Next A` and a version | Two installations. A runs now and at the next start |
| `Running A   Next B` and a version | Two installations. A runs now, B at the next start |
| `unsupported layout or selector` | Not a pair that this image can switch. Nothing was changed |

## Switch

Use a cable and do not cut the power. **There is no automatic way back** if the other installation does not start.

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

Log in with the password of **that** installation. Wi-Fi, the address of the router and everything else are its own too.

If the Terminal says that the host identification has changed, that is the other SSH key. This forgets the old one:

```bash
ssh-keygen -R 192.168.1.1
```

## Updates

An [update](update.md) goes to the installation that is running. The other one stays as it is. Before you update, `dualboot status` must show the
same letter twice. If not, restart, or select the running one again.

## Do not

- **Run `one-disk setup`.** It takes part of the other installation.
- **Use the rescue mode if you can avoid it.** An upload there replaces an installation, and the switch may refuse to work afterwards.
