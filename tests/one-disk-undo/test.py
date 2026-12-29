#!/usr/bin/env python3
"""Exercise the actual shell scripts with fake proc/sysfs, UBI and erase commands.
Does not emulate a kernel. No root needed. Run on a Linux host, never on a router.
"""
from pathlib import Path
import re, shutil, subprocess, tempfile, unittest

ROOT = Path(__file__).resolve().parents[2] / 'openwrt/rootfs'
M = 1024**2
STUBS = r"""
find_mtd_index() { sed -n 's/^mtd\([0-9]*\):.*"'"$1"'"$/\1/p' "$T/proc/mtd"; }
one_disk_nodes() { :; }
boot_hook_add() { :; }
sysupgrade() { [ "$1" = -b ] && tar czf "$2" -C "$T" etc; }
sync() { :; }
reboot() { echo reboot >> "$T/log"; exit 0; }
mtd() {
    [ "$1 $2" = '-qq erase' ] || exit 2
    echo "$3" >> "$T/log"
    if [ "$3" = "$FAIL" ]; then echo "Failed to erase block" >&2; return 0; fi
    case "$3" in
      disk_rest) : > "$T/dev/mtd8ro" ;;
      disk_mark) if [ "$FAIL" != silent ]; then printf "%016d" 0 > "$T/dev/mtd7ro"; fi ;;
      *) exit 2 ;;
    esac
}
ubimkvol() {
    [ "$2" = -n ] && [ "$4" = -N ] || return 1
    d="$T/sys/class/ubi/ubi0_$3"
    mkdir "$d" || return 1
    : > "$T/dev/ubi0_$3"
    echo "$5" > "$d/name"
    echo "$7" > "$d/type"
    echo "$9" > "$d/data_bytes"
    echo 2 > "$T/sys/class/ubi/ubi0/volumes_count"
}
ubiupdatevol() { cp "$2" "$1"; [ "$FAIL" != update ]; }
ubirename() {
    for f in "$T"/sys/class/ubi/ubi0_*/name; do
        if [ "$(cat "$f")" = "$2" ]; then echo "$3" > "$f"; return 0; fi
    done
    return 1
}
ubirmvol() { rm -rf "$T/sys/class/ubi/ubi0_2"; rm -f "$T/dev/ubi0_2"; }
mount() { [ "$FAIL" != mount ]; }
umount() { mv "$1/sysupgrade.tgz" "$T/restored.tgz"; }
ubiattach() { echo attached >> "$T/log"; return 1; }
"""
class Undo(unittest.TestCase):
    def write(self, name, value):
        p = self.d/name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(str(value)+'\n')

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)
        for path in ('sys/class/ubi','dev','overlay','tmp','lib/functions'):
            (self.d/path).mkdir(parents=True, exist_ok=True)
        for name in ('lib/functions.sh','lib/functions/system.sh'):
            self.write(name, '')
        for name in ('lib/upgrade/one-disk.sh', 'lib/upgrade/one-disk-undo.sh',
                     'lib/preinit/25_one_disk', 'usr/sbin/one-disk'):
            s = (ROOT/name).read_text()
            s = re.sub(r'/(?:tmp|proc|sys|dev|overlay|lib|rom)/', lambda m: str(self.d)+m[0], s)
            s = s.replace(str(self.d)+'/dev/null','/dev/null')
            # Keep the /dev source in the simulated mount table consistent.
            self.write(name, s + ('\none_disk_nodes() { :; }' if name.endswith('one-disk.sh') else ''))
        (self.d/'rom').symlink_to(self.d)
        self.write('lib/functions.sh', STUBS)
        self.write('stubs', STUBS)
        self.write('proc/device-tree/compatible', 'asus,rt-ac86u\0linux,dummy-virt')
        self.write('proc/mounts', f'{self.d}/dev/ubi1_0 /overlay ubifs rw,noatime 0 0')
        (self.d/'overlay/.fs_state').symlink_to('2')
        self.write('etc/config/network','test-setting')
        self.write('dev/mtd7ro','RT-AC86U ONEDISK')
        self.write('dev/mtd8ro','UBI#')
        self.write('log','')
        self.table(32)
        for name, val in {'ubi0/mtd_num':5,'ubi1/mtd_num':13,'ubi0/volumes_count':1,
                          'ubi0/avail_eraseblocks':151,'ubi0/ro_mode':0,'ubi0_0/name':'rootfs',
                          'ubi1/volumes_count':1,'ubi1_0/name':'rootfs_data'}.items():
            self.write('sys/class/ubi/'+name,val)

    def table(self, length):
        names = 'cferom backup storage firmware bootfs ubi ubi_boot disk_mark disk_rest misc1 misc2 misc3 data disk'.split()
        sizes = [1,95,87,95,8,length,32,.5,54.5,8,47,1,8,188.5]
        offsets = [0,1,8,96,0,8,8,40,40.5,191,199,246,247,0]
        rows = []
        for i,(name,sz,ofs) in enumerate(zip(names,sizes,offsets)):
            rows.append(f'mtd{i}: {int(sz*M):08x} 00020000 "{name}"')
            for attr,val in dict(name=name,size=int(sz*M),offset=int(ofs*M),bad_blocks=0,erasesize=131072).items():
                self.write(f'sys/class/mtd/mtd{i}/{attr}',val)
        self.write('proc/mtd','\n'.join(rows))

    def shell(self, args='', fail='', ok=True):
        if args == 'boot':
            cmd = '. ./stubs; . ./lib/preinit/25_one_disk; one_disk_start'
        else:
            cmd = 'set -- undo '+args+'; . ./usr/sbin/one-disk'
        r = subprocess.run(['/bin/sh','-c',cmd], cwd=self.d, text=True, capture_output=True,
                           env=dict(T=str(self.d),FAIL=fail,PATH='/usr/bin:/bin',INITRAMFS='1'))
        self.assertEqual(r.returncode==0,ok,r.stdout+r.stderr)
        return r.stdout

    def log(self):
        return (self.d/'log').read_text().split()

    def arm(self):
        self.shell('--confirm')
        self.assertEqual(self.log(), ['reboot'])
        shutil.rmtree(self.d/'sys/class/ubi/ubi1')
        shutil.rmtree(self.d/'sys/class/ubi/ubi1_0')
        self.write('proc/mounts','')

    def test_roundtrip(self):
        self.assertIn('Ready',self.shell('--check'))
        self.assertFalse((self.d/'sys/class/ubi/ubi0_2').exists())
        self.arm()
        self.shell('boot')
        self.assertEqual(self.log(),['reboot','disk_rest','disk_mark','reboot'])
        self.table(87)
        self.assertIn('plain overlay ready', self.shell('boot'))
        self.assertEqual((self.d/'sys/class/ubi/ubi0_1/name').read_text().strip(),'rootfs_data')
        self.assertFalse((self.d/'sys/class/ubi/ubi0_2').exists())
        data = subprocess.check_output(['tar','xOf',self.d/'restored.tgz','etc/config/network'])
        self.assertEqual(data,b'test-setting\n')
        self.shell('boot')
        self.assertEqual(len(self.log()),4)

    def test_reject(self):
        for arg in ('', '--force','--check extra'):
            self.shell(arg,ok=False)
        for path,value in [('proc/device-tree/compatible','other'),('sys/class/mtd/mtd7/bad_blocks',1),
                           ('sys/class/mtd/mtd8/offset',0),('sys/class/ubi/ubi0/avail_eraseblocks',1),
                           ('sys/class/ubi/ubi0/ro_mode',1),('dev/mtd7ro','other'),('proc/mounts','')]:
            with self.subTest(path=path):
                path_obj = self.d/path
                old = path_obj.read_bytes()
                self.write(path,value)
                self.shell('--confirm',ok=False)
                path_obj.write_bytes(old)
        self.assertEqual(self.log(),[])

    def test_no_rom_hook(self):
        (self.d/'rom').unlink()
        self.shell('--confirm',ok=False)
        self.assertEqual(self.log(),[])

    def test_silent_erase_failure(self):
        self.arm()
        self.shell('boot','silent')
        self.assertEqual(self.log(),['reboot','disk_rest','disk_mark'])
        self.assertTrue((self.d/'dev/ubi0_2').exists())

    def test_reverse_slots(self):
        self.write('sys/class/mtd/mtd1/offset',96*M)
        self.write('sys/class/mtd/mtd3/offset',M)
        self.arm()
        self.shell('boot')
        self.assertEqual(self.log(),['reboot','disk_rest','disk_mark','reboot'])

    def test_no_network_config(self):
        (self.d/'etc/config/network').unlink()
        self.shell('--confirm',ok=False)
        self.assertEqual(self.log(),[])

    def test_incomplete_stage(self):
        self.shell('--confirm','update',ok=False)
        self.assertEqual(self.log(),[])
        self.assertFalse((self.d/'sys/class/ubi/ubi0_2').exists())

    def test_corruption(self):
        self.arm()
        self.write('dev/ubi0_2','broken')
        self.shell('boot')
        self.assertEqual(self.log(),['reboot'])

    def test_still_attached(self):
        self.arm()
        self.write('sys/class/ubi/ubi1/mtd_num',13)
        self.shell('boot')
        self.assertEqual(self.log(),['reboot'])

    def test_erase_error_and_resume(self):
        self.arm()
        self.shell('boot','disk_rest')
        self.assertEqual(self.log(),['reboot','disk_rest'])
        self.shell('boot','disk_mark')
        self.assertEqual(self.log()[-2:],['disk_rest','disk_mark'])
        self.shell('boot')
        self.assertEqual(self.log()[-3:],['disk_rest','disk_mark','reboot'])
        self.table(87)
        self.shell('boot','mount')
        self.assertTrue((self.d/'dev/ubi0_2').exists())
        self.assertIn('plain overlay ready',self.shell('boot'))

if __name__ == '__main__':
    unittest.main(verbosity=2)
