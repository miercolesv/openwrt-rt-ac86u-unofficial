"""The built-in dual boot on a host: any pair of numbers, one installation only, and "dualboot setup".

Boot areas, UBI blocks and the saved choice are made here byte by byte. The tools that write flash are
stand-ins which write files, and can be told to stop after a number of steps, as if the power failed."""
import json, lzma, random, struct, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

src = Path(__file__).resolve().parents[2] / 'openwrt/files/package/kernel/ac86u-dualboot/src'
M, BLOCK, PAGE = 1 << 20, 0x20000, 2048
LEB = BLOCK - 2 * PAGE
FF = b'\xff'
jcrc = lambda b: zlib.crc32(b, 0xffffffff) ^ 0xffffffff
ucrc = lambda b: zlib.crc32(b) ^ 0xffffffff
pad = lambda b, n: b.ljust(n, FF)

def dirent(name, ino, version=1, parent=1):
    h = struct.pack('<HHI', 0x1985, 0xe001, 40 + len(name))
    h += struct.pack('<IIIIIBBxx', jcrc(h), parent, version, ino, 0, len(name), 8)
    return pad(h + struct.pack('<II', jcrc(h), jcrc(name)) + name, (40 + len(name) + 3) & ~3)

def data(ino, content, offset, size, version):
    h = struct.pack('<HHI', 0x1985, 0xe002, 68 + len(content))
    h += struct.pack('<IIIIHHIIIIIII', jcrc(h), ino, version, 0o100644, 0, 0, size, 0, 0, 0, offset, len(content), len(content))
    h += bytes(4)
    return pad(h + struct.pack('<II', jcrc(content), jcrc(h)) + content, (68 + len(content) + 3) & ~3)

def linux(version, lc=1, lp=2, pb=2, size=3 * M):
    """A kernel as the build packs it: 20 bytes for the bootloader, then LZMA with these settings"""
    rnd = random.Random(version); words = [rnd.randbytes(rnd.randrange(2, 40)) for _ in range(400)]
    text = b''.join(rnd.choice(words) + bytes(rnd.randrange(3)) for _ in range(size // 20))
    text = text[:size // 3] + b'Linux version %s\0' + text[size // 3:] + b'\0Linux version ' + version.encode() + b' (builder@host) #0 SMP\n' + rnd.randbytes(9000)
    way = [dict(id=lzma.FILTER_LZMA1, lc=lc, lp=lp, pb=pb, dict_size=1 << 22)]
    return b'\0' * 20 + lzma.compress(text, lzma.FORMAT_ALONE, filters=way)

def boot(number, openwrt=True, fill=b'k', marker=True, kernel=None):
    """As mkfs.jffs2 writes it: names and pieces of the files one after the other, blocks filled up"""
    files = [(b'94908.dtb', b'dtb' + (b'\0rt-ac86u-dual-boot\0' if marker else b'') + (b'rt-ac86u-dual-boot-keeps\0' if marker == 'keeps' else b'') + b'-' * 9000),
             (b'cferam.' + number.encode(), b'c' * 200000), (b'vmlinux.lz', kernel or fill * 1500000)]
    if openwrt: files.insert(0, (b'1-openwrt', b''))
    out, version = b'', 0
    def add(node):
        nonlocal out
        room = BLOCK - len(out) % BLOCK
        if len(node) > room: out += FF * room
        out += node
    for i, (name, content) in enumerate(files):
        version += 1
        add(dirent(name, i + 2, version))
        for at in range(0, max(len(content), 1), 4096):
            add(data(i + 2, content[at:at + 4096], at, len(content), at // 4096 + 1))
    return pad(out, 4 * M)

def ubi(seq, text, leb=12, blocks=16):
    """A system of 12 blocks, the settings, and two blocks that UBI keeps for itself"""
    system = (b'hsqs' + bytes(36) + struct.pack('<Q', leb * LEB - 5000)).ljust(48, b'\0') + text * 10000
    out = b''
    for i in range(blocks):
        ec = struct.pack('>4sB3xQIII', b'UBI#', 1, 0, PAGE, 2 * PAGE, seq).ljust(60, b'\0')
        vol, lnum = (0x7fffefff, i) if i < 2 else (0, i - 2) if i < leb + 2 else (1, i - leb - 2)
        vid = struct.pack('>4s4BII', b'UBI!', 1, 1, 0, 0, vol, lnum).ljust(40, b'\0') + struct.pack('>Q', i + 1)
        vid = vid.ljust(60, b'\0')
        content = system[(i - 2) * LEB:(i - 1) * LEB] if vol == 0 else b'table'
        out += pad(ec + struct.pack('>I', ucrc(ec)), PAGE) + pad(vid + struct.pack('>I', ucrc(vid)), PAGE) + pad(content, LEB)
    return out

def choice(state, version=8242, ino=9):
    old = dirent(b'boot_try' if state == 2 else b'boot_state_%d' % (1 - state), ino, version - 2)
    return pad(old + dirent(b'boot_state_%d' % state, 0, version - 1) + dirent(b'boot_state_%d' % state, ino, version), 8 * M)

STANDINS = r'''set -eu
uname() { echo 6.18.68; }
logger() { :; }
sleep() { :; }
sync() { :; }
step() { # the power fails before step number CUT
    n=$(($(cat ROOT/steps) + 1)); echo $n > ROOT/steps
    if [ "$n" = "$(cat ROOT/cut)" ]; then kill -9 $$; fi
    if [ "$n" = "$(cat ROOT/fail)" ]; then return 1; fi
}
sysupgrade() { test "$1" = -T; head -c 4 "$2" | grep -q good; }
bcm4908img() {
    case "$1 $4 $5" in
     "extract -t rootfs") tail -c +$((4 * 1048576 + 5)) "$3" ;;
     "extract -t bootfs") tail -c +5 "$3" | head -c 4194304 ;;
     "bootfs mv cferam.000") python3 ROOT/rename "$3" "$6" ;;
     *) exit 99 ;;
    esac
}
mtd() {
    if [ "$1 $2 ${4-} ${6-}" = "-q -p write backup" ]; then      # one block, erased first
        step || return 1
        test "$(($3 % 131072))" = 0
        dd if="$5" of=ROOT/dev/mtdBACKUPro bs=131072 seek="$(($3 / 131072))" conv=notrunc 2>/dev/null
        return
    fi
    test "$1 $3" = "write backup"
    step || return 1
    dd if="$2" of=ROOT/dev/mtdBACKUPro bs=1048576 conv=notrunc 2>/dev/null
}
ubiformat() {
    test "$1 $2 $3 $4" = "ROOT/dev/mtdSTORAGE -y -q -f"
    python3 ROOT/format "$5" ROOT/dev/mtdSTORAGEro half
    step || return 1
    python3 ROOT/format "$5" ROOT/dev/mtdSTORAGEro all
}
insmod() {
    test "$2" = select_mode=1; mkdir -p ROOT/sys/module/ac86u_sel
    echo 'mtd14: 00800000 00020000 "ac86usel"' >> ROOT/proc/mtd
    cp ROOT/dev/mtd12ro ROOT/dev/mtd14ro
}
rmmod() { rmdir ROOT/sys/module/ac86u_sel; sed -i /ac86usel/d ROOT/proc/mtd; }
mount() {
    echo "mtd:ac86usel $6 jffs2 $4 0 0" >> ROOT/proc/mounts
    touch "$6/boot_state_$(cat ROOT/marker)"
}
umount() {
    if grep -q 'jffs2 rw' ROOT/proc/mounts; then
        test ! -e "$1/boot_try"
        for c in 0 1 2; do if [ -f "$1/boot_state_$c" ]; then echo $c > ROOT/marker; fi; done
        n=$(($(cat ROOT/changes) + 1)); echo $n > ROOT/changes
        cp "ROOT/choice$(cat ROOT/marker).$n" ROOT/dev/mtd12ro
    fi
    rm "$1"/boot_state_*
    sed -i '/jffs2/d' ROOT/proc/mounts
}
'''
RENAME = '''import sys
sys.path.insert(0, %r)
from test_setup import *
p = Path(sys.argv[1]); d = p.read_bytes(); old = dirent(b'cferam.000', 4, 3)
assert d.count(old) == 1
p.write_bytes(d.replace(old, dirent(sys.argv[2].encode(), 4, 3)))
''' % str(Path(__file__).resolve().parent)
FORMAT = '''import sys, struct
sys.path.insert(0, %r)
from test_setup import *
image, flash = Path(sys.argv[1]).read_bytes(), Path(sys.argv[2]); d = bytearray(flash.read_bytes())
seq = 777
for i in range(0, len(d) if sys.argv[3] == 'all' else len(image) // 2, BLOCK):
    ec = struct.pack('>4sB3xQIII', b'UBI#', 1, 40 + i, PAGE, 2 * PAGE, seq).ljust(60, b'\\0')
    b = image[i:i + BLOCK] if i < len(image) else FF * BLOCK
    d[i:i + BLOCK] = ec + struct.pack('>I', ucrc(ec)) + b[64:]
flash.write_bytes(d)
''' % str(Path(__file__).resolve().parent)

class Router:
    def __init__(s, slot, running, other, state, size=8, onedisk=False, bad=0):
        s.dir = tempfile.TemporaryDirectory(); s.root = Path(s.dir.name); s.slot = slot; s.to = 'B' if slot == 'A' else 'A'
        a = slot == 'A'; first, second = (1, 96) if a else (96, 1)
        s.n = dict(firmware=1, bootfs=2, ubi=3, backup=7, storage=8) if a else dict(backup=1, storage=2, firmware=3, bootfs=4, ubi=5)
        s.write('proc/mtd', '')
        for name, at, length in (('firmware', first, 95), ('backup', second, 95), ('bootfs', 0, size), ('storage', 8, 87),
                                 ('ubi', size, 32 if onedisk else 95 - size)): s.part(s.n[name], name, at, length)
        s.part(12, 'data', 247, 8, '0x0'); s.part(14, 'ac86usel', 247, 8, '0x400', table=False)
        s.write(f'sys/class/mtd/mtd{s.n["backup"]}/bad_blocks', bad)
        s.write('sys/class/ubi/ubi0/mtd_num', s.n['ubi']); s.write('tmp/sysinfo/board_name', 'asus,rt-ac86u')
        s.write('proc/mounts', '/dev/ubi0_1 /overlay ubifs rw,noatime 0 0\n')
        s.write('rom/native', 'x'); s.write('rom/lib/modules/6.18.68/ac86u_sel.ko', 'module')
        s.write(f'dev/mtd{s.n["bootfs"]}ro', pad(boot(running), 8 * M)); s.write(f'dev/mtd{s.n["ubi"]}ro', ubi(5, b'this') + FF * M)
        s.write(f'dev/mtd{s.n["backup"]}ro', other[0]); s.write(f'dev/mtd{s.n["storage"]}ro', other[1])
        s.write('changes', 0)
        s.write('etc/x', '')
        for c in (0, 1, 2):
            for n in range(1, 7): s.write(f'choice{c}.{n}', choice(c, 8242 + 3 * n))
        s.write('dev/mtd12ro', choice(state)); s.write('marker', state)
        s.write('steps', 0); s.write('cut', 0); s.write('fail', 0); s.write('rename', RENAME); s.write('format', FORMAT)
        s.image()
        for name in ('worker', 'setup', 'dualboot'):
            t = (src / name).read_text()
            t = t.replace('/rom/usr/lib/ac86u-boot/native', '/rom/native')
            for x in ('/tmp/', '/etc/', '/dev/mtd', '/sys/', '/proc/', '/rom/', '/usr/lib/ac86u-boot'):
                t = t.replace(x, str(s.root) + ('/base' if x.startswith('/usr') else x))
            t = t.replace('/sbin/reboot', 'touch rebooted').replace('test -c', 'test -f')
            if name == 'worker':
                t = t.replace('set -eu', STANDINS.replace('ROOT', str(s.root)).replace('BACKUP', str(s.n['backup'])).replace('STORAGE', str(s.n['storage'])), 1)
            s.write('base/' + name, t); (s.root / 'base' / name).chmod(0o755)
        s.write('base/state', (cc).read_bytes()); (s.root / 'base/state').chmod(0o755)
    def write(s, name, d):
        p = s.root / name; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(d if isinstance(d, bytes) else str(d).encode())
    def part(s, n, name, offset, size, flags='0x400', table=True):
        for k, v in dict(name=name, offset=offset * M, size=size * M, bad_blocks=0, erasesize=BLOCK, writesize=PAGE, flags=flags).items():
            s.write(f'sys/class/mtd/mtd{n}/{k}', v)
        if table:
            with open(s.root / 'proc/mtd', 'a') as f: f.write(f'mtd{n}: {size * M:08x} 00020000 "{name}"\n')
    def image(s, start=b'good', marker=True, cut=None):
        s.new = (boot('000', fill=b'n', marker=marker), ubi(6, b'new!')); s.write('tmp/i.bin', (start + s.new[0] + s.new[1])[:cut])
    def read(s, name): return (s.root / f'dev/mtd{s.n.get(name, name)}ro').read_bytes()
    def run(s, *a, shell='sh'):
        r = subprocess.run([shell, str(s.root / 'base/dualboot'), *a], cwd=s.root, text=True, capture_output=True); s.out = r.stdout + r.stderr; return r.returncode
    def setup(s, *a): return s.run('setup', str(s.root / 'tmp/i.bin'), *a)
    def status(s):
        r = subprocess.run(['sh', str(s.root / 'base/worker'), 'status'], cwd=s.root, text=True, capture_output=True); return json.loads(r.stdout) if r.returncode == 0 else r
    def flash(s): return {k: s.read(k) for k in ('bootfs', 'ubi', 'backup', 'storage', 12)}

EMPTY = (FF * 8 * M, FF * 24 * BLOCK)
def other(number, **k): return pad(boot(number, **k), 8 * M), ubi(9, b'old!') + FF * 4 * BLOCK
def newer(a, b): return {('000', '999'): True, ('999', '000'): False}.get((a, b), a > b)       # the bootloader's rule

def installs(slot, running, what, state, want):
    r = Router(slot, running, what, state); before = r.flash(); where = (slot, running, state)
    s = r.status(); assert s.get('current') == slot, (where, s)
    assert r.setup() == 0 and 'Nothing was changed yet' in r.out and r.flash() == before, (where, r.out)
    assert r.setup('--confirm') == 0 and 'second installation now' in r.out, (where, r.out)
    after = r.flash()
    assert all(after[k] == before[k] for k in ('bootfs', 'ubi', 12)), where                    # what runs is untouched
    assert after['backup'][:8 * M] == pad(boot(want, fill=b'n'), 8 * M), where
    assert not list((r.root / 'tmp').glob('ac86u*')), list((r.root / 'tmp').glob('ac86u*'))
    assert newer(running, want) == (state == 0), where                                          # it stays the one that starts
    s = r.status(); assert s['state'] == 'ready' and s['preferred'] == slot and s['numbers'] == {slot: running, r.to: want}, (where, s)
    assert r.run('verify') == 0, r.out
    assert r.run('next', r.to, '--keep') == 0 and 'selected persistently' in r.out, (where, r.out)    # and the switch works
    assert r.read(12) == (r.root / f'choice{1 - state}.1').read_bytes(), where
    assert r.status()['preferred'] == r.to
    assert r.setup('--confirm') == 1 and 'next start uses slot' in r.out, r.out                 # not while that one is chosen
    assert r.run('next', slot) == 0 and 'Kept slot' in r.out and r.status()['preferred'] == slot, r.out
    tries(r, running, want)
    return 'installs next to %s %s, choice %d, as %s; switch and back; try and back' % (slot, running, state, want)

def note(r): p = r.root / 'etc/ac86u-boot.try'; return p.read_text().split() if p.exists() else None
def tries(r, running, had):
    """The other one is started once: it must have the newer number, and only the block with the number may change"""
    before = r.flash(); slot = r.slot; assert r.run('next', r.to) == 0 and 'tried once' in r.out and 'selected for a try' in r.out, r.out
    after = r.flash(); s = r.status(); number = s['numbers'][r.to]
    assert s['once'] and s['preferred'] == r.to and newer(number, running) and s['numbers'][slot] == running, s
    assert all(after[k] == before[k] for k in ('bootfs', 'ubi', 'storage')) and (r.root / 'marker').read_text().strip() == '2'
    blocks = [i for i in range(0, 8 * M, BLOCK) if after['backup'][i:i + BLOCK] != before['backup'][i:i + BLOCK]]
    assert len(blocks) == (0 if newer(had, running) else 1) and (number == had) == (not blocks), (blocks, had, number)
    assert note(r) == [r.to, str(s['version'])] and not (r.root / 'etc/ac86u-boot.block').exists()
    assert r.run('next', r.to) == 0 and 'already selected' in r.out, r.out
    assert r.run('next', slot) == 0 and 'Kept slot' in r.out, r.out                              # changed my mind
    s = r.status(); assert s['preferred'] == slot and 'once' not in s and note(r) is None, s

def older_version():
    r = Router('A', '017', other('016'), 0); assert r.run('next', 'B') == 0 and 'cannot keep itself' in r.out, r.out
    assert r.status()['older'] and r.run('next', 'B', '--keep') == 0 and 'persistently' in r.out, r.out
    s = r.status(); assert s['preferred'] == 'B' and 'once' not in s and note(r) is None, s
    r = Router('A', '017', other('016', marker='keeps'), 0); assert r.run('next', 'B') == 0 and 'does not run well' in r.out and 'older' not in r.status(), r.out
    return 'a version that cannot keep itself: says so'

def started(r): return subprocess.run(['sh', str(r.root / 'base/worker'), 'started'], cwd=r.root, text=True, capture_output=True).stdout.strip()
def in_trial(slot):
    """What the bootloader leaves for the tried one: it has the newer number, and the choice is the older one"""
    def fresh(): return Router(slot, '018', other('017', marker='keeps'), 1)
    r = fresh(); before = r.flash(); s = r.status(); assert s['trial'] and s['preferred'] == r.to and started(r) == f'trial {r.to}', (s, started(r))
    assert r.setup('--confirm') == 1 and r.flash() == before, r.out
    assert r.run('keep') == 0 and 'stays from now on' in r.out, r.out
    s = r.status(); assert s['preferred'] == slot and 'trial' not in s and started(r) == 'default', s
    assert r.run('keep') == 0 and 'not a try' in r.out
    r = fresh(); assert r.run('next', slot) == 0 and r.status()['preferred'] == slot, r.out      # the same in other words
    r = fresh(); before = r.flash(); assert r.run('next', r.to) == 0, r.out                      # back: nothing to write
    s = r.status(); assert r.flash() == before and s['preferred'] == r.to and 'trial' not in s, s
    assert r.run('next', slot) == 0 and r.status()['preferred'] == slot, r.out
    b, u = other('017'); r = Router(slot, '018', (b, FF * len(u)), 1); assert started(r) == f'alone {r.to}', started(r)
    return f'a try in slot {slot}: keep, go back, and what the trial service is told'

def came_back(slot):
    r = Router(slot, '017', other('016', marker='keeps'), 0); assert r.run('next', r.to) == 0, r.out; v = r.status()['version']
    r.write('dev/mtd12ro', choice(1, v)); r.write('marker', 1); subprocess.run(f'rm -rf {r.root}/tmp/ac86u*', shell=True)      # as the bootloader
    assert started(r) == f'returned {r.to}', started(r)
    r.write('tmp/ac86u-boot.returned', r.to); assert r.status()['returned'] == r.to and r.run('status') == 0 and 'did not stay' in r.out, r.out
    r.write('dev/mtd12ro', choice(1, v + 3)); assert started(r) == 'forget'                      # kept, and later chosen again
    return f'back in slot {slot} after a try that failed: says so'

def try_cut(slot, step):
    r = Router(slot, '017', other('016', marker='keeps'), 0); before = r.flash(); r.write('cut', step); assert r.run('next', r.to) != 0
    r.write('cut', 0); after = r.flash(); assert all(after[k] == before[k] for k in ('bootfs', 'ubi', 'storage'))
    subprocess.run(['rm', '-rf', str(r.root / 'tmp/ac86u_sel')], check=True); (r.root / 'proc/mounts').write_text('/dev/ubi0_1 /overlay ubifs rw,noatime 0 0\n')
    s = r.status()
    if step == 1: assert after == before and s['state'] == 'ready' and s['preferred'] == slot, s
    else:
        assert s == dict(state='single', current=slot, preferred=slot, holds='interrupted'), s
        assert r.run('status') == 0 and f'To go on: dualboot next {r.to}' in r.out, r.out
    # The bootloader starts the only one there is and turns "once" into "older", as after every start with that choice
    if (r.root / 'marker').read_text().strip() == '2': r.write('marker', 1); r.write('dev/mtd12ro', choice(1, 8300)); [r.write(f'choice{c}.{n}', choice(c, 8300 + 3 * n)) for c in (0, 1, 2) for n in range(1, 7)]
    assert r.run('next', r.to) == 0 and 'tried once' in r.out, r.out
    s = r.status(); assert s['numbers'][r.to] == '018' and s['once'], s
    return f'power cut before write {step} of a try from {slot}: the running one stays, a second "next" works'

def try_fails(step):
    r = Router('A', '017', other('016', marker='keeps'), 0); r.write('fail', step); assert r.run('next', 'B') == 0, r.out
    s = r.status(); assert s['numbers']['B'] == '018' and s['once'], s
    return f'write {step} of a try fails once: written again'

def refuses(name, text, change=None, args=('--confirm',), state=0, **k):
    r = Router('A', '008', other('007'), state, **k)
    if change: change(r)
    before = r.flash(); code = r.setup(*args)
    assert code != 0 and text in r.out and r.flash() == before, (name, code, r.out)
    assert not (r.root / 'tmp/ac86u_sel').exists() and (r.root / 'steps').read_text() == '0', name
    return 'refuses ' + name

def cut(slot, step, what):
    r = Router(slot, '016', what, 1); before = r.flash(); r.write('cut', step)
    assert r.setup('--confirm') != 0; after = r.flash()
    assert all(after[k] == before[k] for k in ('bootfs', 'ubi', 12))
    r.write('cut', 0); subprocess.run(['rm', '-rf', str(r.root / 'tmp/ac86u_sel')], check=True)    # /tmp is empty after a restart
    s = r.status()
    if step == 1: assert s['state'] == ('ready' if what is not EMPTY else 'single') and s['preferred'] == slot, s
    else:
        assert s == dict(state='single', current=slot, preferred=slot, holds='empty'), s
        assert r.run('next', r.to) == 1 and 'dualboot setup' in r.out and r.read(12) == before[12], r.out
    assert r.setup('--confirm') == 0 and r.status()['state'] == 'ready', r.out
    return f'power cut before write {step} next to {slot}: {s["state"]}, a second try works'

def fails(step):
    r = Router('B', '017', other('016'), 0); before = r.flash(); r.write('fail', step); assert r.setup('--confirm') == 1 and 'still starts' in r.out, r.out
    after = r.flash(); assert all(after[k] == before[k] for k in ('bootfs', 'ubi', 12)) and not (r.root / 'tmp/ac86u-boot.failed').exists()
    s = r.status(); assert s['state'] == 'single' and s['holds'] == 'empty', s
    r.write('fail', 0); assert r.setup('--confirm') == 0 and r.status()['state'] == 'ready', r.out
    return f'write {step} fails: says so, a second try works'

def damaged(name, spoil, holds):
    b, u = other('017'); r = Router('A', '016', spoil(b, u), 1); s = r.status()
    assert s['state'] == 'single' and s['holds'] == holds and s['preferred'] == 'A', (name, s)
    assert r.run('next', 'B') == 1 and r.run('verify') == 1 and r.run('status') == 0 and 'dualboot setup IMAGE' in r.out, r.out
    return f'{name}: {holds}, no switch'

def next_is_other():
    r = Router('A', '016', other('015', openwrt=False), 1); assert r.status()['preferred'] == 'B' and r.run('status') == 0 and 'next start uses slot B' in r.out, r.out
    return 'ASUS firmware that starts next: says so'

def onedisk():
    r = Router('A', '016', other('017'), 1, onedisk=True); assert r.status() == dict(state='onedisk', current='A')
    assert r.setup('--confirm') == 1 and 'one-disk layout' in r.out and (r.root / 'steps').read_text() == '0', r.out
    assert r.run('next', 'B') == 1
    return 'one-disk layout: says so, writes nothing'

def m_pair():
    """The router this was made on: 016 in A, 017 in B, choice 1 is A"""
    for slot, state in (('A', 1), ('B', 0)):
        r = Router(slot, '016' if slot == 'A' else '017', other('017' if slot == 'A' else '016'), state); s = r.status()
        assert s == dict(state='ready', current=slot, preferred=slot, version=8242, numbers=dict(A='016', B='017'),
                         kernels={slot: '6.18.68', r.to: 'unknown'}), s
        assert r.run('status') == 0 and r.out == f'Running {slot}   Next {slot}   Selector version 8242\n', r.out
        assert r.run('list') == 0 and r.run('verify') == 0 and r.run('next', r.to, '--keep') == 0 and r.status()['preferred'] == r.to
        assert r.read(12) == (r.root / f'choice{1 - state}.1').read_bytes()
    return '016 and 017 as before, both directions'

def rescue():
    """After an upload in rescue mode the system starts 1 MiB further back, in either half"""
    r = Router('B', '008', other('007'), 0, size=9); r.write(f'dev/mtd{r.n["ubi"]}ro', ubi(5, b'this')); assert r.status()['state'] == 'ready', r.status()
    assert r.setup('--confirm') == 0 and r.status()['numbers'] == dict(A='007', B='008'), r.out
    b, u = other('009'); r = Router('A', '008', (b, FF * M + u), 1); s = r.status(); assert s['state'] == 'ready' and s['preferred'] == 'A', s
    return 'layout after a rescue upload'

def cli():
    r = Router('A', '016', other('017'), 1)
    for a in ([], ['setup'], ['setup', '--confirm'], ['setup', 'x', '--force'], ['next', 'C'], ['next', 'B', '--now'], ['keep', 'B'], ['setup', 'x', '--confirm', 'y']): assert r.run(*a) == 2, a
    return 'wrong arguments'

def kernels(slot):
    r = Router(slot, '016', other('017', kernel=linux('6.12.5-rc1')), 1); s = r.status(); assert s['kernels'] == {slot: '6.18.68', r.to: '6.12.5-rc1'}, s
    assert r.run('list') == 0 and [l.split()[-1] for l in r.out.splitlines()[1:]] == [s['kernels'][x] for x in 'AB'], r.out
    assert r.run('next', r.to, '--keep') == 0 and r.run('next', slot) == 0 and r.setup('--confirm') == 0, r.out
    s = r.status(); assert s['kernels'][r.to] == 'unknown', s                                     # not the one from before
    return f'the kernel of each slot, read from {slot}'

def unpacks():
    def ask(kernel): return subprocess.run([cc, 'kernel'], input=boot('016', kernel=kernel), capture_output=True, timeout=60)
    for i, way in enumerate(((1, 2, 2), (3, 0, 2), (0, 0, 0), (0, 4, 4), (4, 0, 1))):
        a = ask(linux(f'6.{i}.7', *way)); assert (a.returncode, a.stdout) == (0, b'6.%d.7\n' % i), (way, a)
    good = linux('6.1.7', size=M); rnd = random.Random(1)
    for i in range(40):
        bad = bytearray(good[:rnd.randrange(20, len(good))] if i % 2 else good)
        for _ in range(3): bad[rnd.randrange(20, len(bad))] ^= 1 << rnd.randrange(8)
        a = ask(bytes(bad)); assert a.returncode in (0, 1) and (a.returncode or a.stdout.count(b'\n') == 1), a
    return 'kernels packed in five ways, and 40 damaged ones'

def none(b, u): return b, u
jobs = [(installs, a) for a in (
    ('A', '016', other('017'), 1, '017'), ('B', '017', other('016'), 0, '016'),            # the pair of the first router
    ('B', '008', other('007', openwrt=False), 0, '007'), ('A', '008', other('007', openwrt=False), 0, '007'),    # next to the ASUS firmware
    ('B', '008', EMPTY, 1, '009'), ('A', '000', EMPTY, 0, '999'), ('B', '999', EMPTY, 1, '000'), ('A', '001', EMPTY, 0, '000'))]
jobs += [(cut, (s, n, w)) for s, w in (('A', other('017')), ('B', EMPTY)) for n in (1, 2, 3)] + [(fails, (n,)) for n in (1, 2, 3)]
half = lambda b, u: (b[:M] + FF * 7 * M, u)
def mixed(b, u): return b, ubi(6, b'new!')[:6 * BLOCK] + u[6 * BLOCK:]
def short(b, u): return b, u[:8 * BLOCK] + FF * 20 * BLOCK
def flip(b, u):
    i = b.index(b'k' * 100) + 50; return b[:i] + b'x' + b[i + 1:], u
jobs += [(damaged, a) for a in (('boot files cut off', half, 'damaged'), ('system cut off over an older one', mixed, 'damaged'), ('system cut off', short, 'damaged'),
    ('one wrong byte in the kernel', flip, 'damaged'), ('ASUS firmware', lambda b, u: (pad(boot('018', openwrt=False), 8 * M), u), 'other'), ('empty half', lambda b, u: EMPTY, 'empty'))]
W = lambda name, d: (lambda r: r.write(name, d))
jobs += [(lambda k: refuses(**k), (k,)) for k in (
    dict(name='a damaged image', text='not an image', change=lambda r: r.image(start=b'evil')),
    dict(name='an image from before', text='too old', change=lambda r: r.image(marker=False)),
    dict(name='a system that is not complete', text='could not be read', change=lambda r: r.image(cut=5 * M)),
    dict(name='a missing file', text='not found', change=lambda r: (r.root / 'tmp/i.bin').unlink()),
    dict(name='a bad block in the other boot area', text='bad block', bad=1),
    dict(name='without a saved choice', text='saved choice', change=W('dev/mtd12ro', FF * 8 * M)),
    dict(name='two halves with the same number', text='same number', change=lambda r: r.write('dev/mtd7ro', other('008')[0])),
    dict(name='a second disk in use', text='in use as a disk', change=W('sys/class/ubi/ubi1/mtd_num', 8)),
    dict(name='while the other half starts next', text='next start uses slot B', state=1),
    dict(name='during another operation', text='busy', change=lambda r: r.write('tmp/ac86u-boot.reboot', '') or r.write('tmp/ac86u-boot.failed', '') or (r.root / 'tmp/ac86u-boot.failed').unlink() or (r.root / 'tmp/ac86u-boot.reboot').rename(r.root / 'tmp/ac86u_sel')))[:-1]]
jobs += [(onedisk, ()), (m_pair, ()), (rescue, ()), (cli, ()), (next_is_other, ()), (older_version, ())]
jobs += [(unpacks, ())] + [(f, (s,)) for f in (in_trial, came_back, kernels) for s in 'AB'] + [(try_cut, (s, n)) for s in 'AB' for n in (1, 2)] + [(try_fails, (n,)) for n in (1, 2)]

def one(job):
    try: return True, job[0](*job[1])
    except Exception as e: return False, f'{job[0].__name__} {str(job[1])[:80]!r}: {type(e).__name__} {str(e)[:900]}'
if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as d:
        cc = Path(d) / 'state'
        subprocess.run(['cc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-o', cc, src / 'state.c'], check=True)
        good = True
        with ThreadPoolExecutor(4) as pool:
            for ok, text in pool.map(one, jobs): good &= ok; print('ok  ' if ok else 'BAD ', text, flush=True)
    print('ALL OK' if good else 'FAILED'); sys.exit(not good)
