#!/usr/bin/env python3
"""Run the WPA3 additions of build.py in an emulator (Python package unicorn).

    test.py FIRMWARE.bin

The code of the firmware runs as it is. The ROM of the chip is in no file, so
its functions are written by hand here from how the firmware uses them: this
checks the additions and the way they are tied in, not the ROM or the radio."""
import struct, sys
from unicorn import *
from unicorn.arm_const import *
import build

fw, size, sym = build.patch(open(sys.argv[1], 'rb').read())
HEAP, STACK, END = 0x500000, 0x6f0000, 0x7ffff0
R = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
WPA2, SAE = 0x80, 0x40000
STA = bytes.fromhex('020000000001')
AP = bytes.fromhex('020000000099')
fails = 0

def check(name, got, want):
    global fails
    ok = got == want
    fails += not ok
    show = lambda v: v.hex(' ') if isinstance(v, (bytes, bytearray)) else v
    print('%-6s %s%s' % ('ok' if ok else 'FAILED', name, '' if ok else ': got %s, want %s' % (show(got), show(want))))

class Fw:
    def __init__(s):
        s.u = u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_R5)
        u.mem_map(0, 0x800000)
        u.mem_write(0, b'\x70\x47' * 0x100000)	# bx lr
        u.mem_write(0x200000, fw)
        s.top, s.log, s.unknown, s.bip = HEAP, [], set(), False
        u.hook_add(UC_HOOK_CODE, s.rom, begin=0, end=0x1fffff)
        s.stub = {}
        for name, a in (('memcpy', 0x45d8), ('memcmp', 0x45b4), ('memset', 0x4678), ('memmove', 0x4634),
                        ('printf', 0x46c0), ('is_rsn', 0x61b0), ('akm', 0x6058), ('suite', 0x6138),
                        ('one', 0x306d0), ('caps', 0x301c4), ('group', 0x2d518), ('bip', 0x5e53c),
                        ('mfp', 0x5ea00), ('zero', 0x972ac), ('event', 0x24310), ('alloc', 0x288f0),
                        ('send', 0x2b870), ('clear', 0x7bf30), ('set', 0x7c5dc), ('authed', 0x7c634),
                        ('scbget', 0x7cbc4), ('cfg0', 0x45a60), ('eastr', 0x4cf8), ('strncpy', 0x4800)):
            s.stub[a] = name
        # Firmware functions that only touch state this test does not have.
        for name, a in (('cleanup', 0x2309f8), ('scbfree', 0x26f4d6), ('scbfind', 0x26f6cc)):
            s.replace(a, s.ram, name)
        s.scbs = {}
        s.wlc, s.pub, s.cfg, s.iem = s.new(0x800), s.new(0x200), s.new(0x400), s.new(0x4000)
        s.w32(s.wlc, s.pub); s.w32(s.wlc + 0x650, s.iem)
        cfgs = s.new(32); s.w32(s.wlc + 0x2b8, cfgs); s.w32(cfgs, s.cfg)
        s.w32(s.cfg, s.wlc)
        u.mem_write(s.cfg + 4, b'\1\0\1')
        u.mem_write(s.cfg + 0x70, AP + AP)
        wlcif = s.new(0x20); s.w32(s.cfg + 0xc, wlcif); s.w32(wlcif + 0xc, 0x1234)
        s.w32(s.cfg + 0x50, 4)		# AES
    def replace(s, a, fn, name=None):
        s.u.mem_write(a, b'\x70\x47')
        s.u.hook_add(UC_HOOK_CODE, fn, begin=a, end=a, user_data=name)
    def new(s, n, data=b''):
        a, s.top = s.top, s.top + (n + 15 & ~15)
        s.u.mem_write(a, data)
        return a
    def w32(s, a, v): s.u.mem_write(a, struct.pack('<I', v))
    def r32(s, a): return struct.unpack('<I', s.u.mem_read(a, 4))[0]
    def rd(s, a, n): return bytes(s.u.mem_read(a, n))
    def arg(s, i): return s.u.reg_read(R[i]) if i < 4 else s.r32(s.u.reg_read(UC_ARM_REG_SP) + 4 * (i - 4))
    def ret(s, v):
        s.u.reg_write(UC_ARM_REG_R0, v & 0xffffffff)
    def scb(s, ea):
        if ea not in s.scbs:
            a = s.scbs[ea] = s.new(0x200)
            s.w32(a + 0xc, s.cfg); s.u.mem_write(a + 0x10, ea)
        return s.scbs[ea]
    def ram(s, u, a, n, name):
        x = [s.arg(i) for i in range(4)]
        if name == 'scbfind':
            return s.ret(s.scbs.get(s.rd(x[2], 6), 0))
        if name == 'scbfree':
            s.scbs = {k: v for k, v in s.scbs.items() if v != x[1]}
        s.log.append(name)
        s.ret(0)
    def rom(s, u, a, n, _):
        x = [s.arg(i) for i in range(9)]
        name = s.stub.get(a)
        r = 0
        if name in ('memcpy', 'memmove'): u.mem_write(x[0], s.rd(x[1], x[2])); r = x[0]
        elif name == 'memset': u.mem_write(x[0], bytes([x[1] & 255]) * x[2]); r = x[0]
        elif name == 'memcmp': r = int(s.rd(x[0], x[2]) != s.rd(x[1], x[2]))
        elif name == 'printf': s.log.append('printf')
        elif name == 'is_rsn': r = int(bool(x[0] & 0x91d0))
        elif name == 'akm':
            t = s.rd(x[0], 4)
            v = {2: 0x80, 6: 0x8000, 1: 0x40, 5: 0x1000}.get(t[3], 0) if t[:3] == b'\0\x0f\xac' else 0
            if v: s.w32(x[1], v); r = 1
        elif name == 'suite': s.w32(x[1], s.rd(x[0], 4)[3])
        elif name == 'one': r = 1
        elif name == 'caps':
            m = s.r32(x[1] + 0x32c)
            u.mem_write(x[2], bytes([0x0c | (m & 0x20) << 2 | m & 0x40, 0]))
        elif name == 'group': r = 4
        elif name == 'bip':
            if s.bip: u.mem_write(x[2], b'\0\x0f\xac\6'); r = 1
        elif name == 'mfp': u.mem_write(x[3], bytes([x[2] >> 7 & 1])); r = 1
        elif name == 'event':
            s.log.append(('event', x[2], s.rd(x[3], 6), x[4], x[5], x[6], s.rd(x[7], x[8])))
        elif name == 'alloc':
            s.body = s.new(x[5] + 0x40); s.blen = x[5]; s.w32(x[6], s.body)
            s.log.append(('alloc', x[1], s.rd(x[2], 6), s.rd(x[3], 6), s.rd(x[4], 6))); r = s.new(16)
        elif name == 'send': s.log.append(('send', x[2], x[3] in s.scbs.values(), s.rd(s.body, s.blen))); r = 1
        elif name in ('set', 'clear', 'authed'): s.log.append((name, x[1]))
        elif name == 'scbget': r = s.scb(s.rd(x[2], 6))
        elif name == 'cfg0': r = s.cfg
        elif name not in ('zero', 'eastr', 'strncpy'): s.unknown.add(a)
        s.ret(r)
    def call(s, addr, *args):
        s.log = []
        for i, v in enumerate(args[:4]): s.u.reg_write(R[i], v)
        s.u.reg_write(UC_ARM_REG_SP, STACK)
        s.u.mem_write(STACK, b''.join(struct.pack('<I', v) for v in args[4:]))
        saved = [UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11]
        for i, r in enumerate(saved): s.u.reg_write(r, 0xa0 + i)
        s.u.reg_write(UC_ARM_REG_LR, END | 1)
        s.u.emu_start(addr | 1, END, count=200000)
        assert s.u.reg_read(UC_ARM_REG_PC) == END, 'did not return'
        assert [s.u.reg_read(r) for r in saved] == [0xa0 + i for i in range(8)] and s.u.reg_read(UC_ARM_REG_SP) == STACK, 'registers lost'
        assert not s.unknown, 'ROM functions without stand-in: %s' % [hex(a) for a in s.unknown]
        r = s.u.reg_read(UC_ARM_REG_R0)
        return r - (1 << 32) if r >> 31 else r

def rsne(akms, caps, tail=b''):
    b = bytes.fromhex('0100000fac040100000fac04') + struct.pack('<H', len(akms))
    b += b''.join(b'\0\x0f\xac' + bytes([a]) for a in akms) + bytes([caps, 0]) + tail
    return bytes([48, len(b)]) + b

# The element the access point offers. With WPA3 it has to be the one of hostapd.
BIP = bytes.fromhex('0000000fac06')
for bip in (False, True):
    for name, auth, mfp, room, want in (
            ('beacon, WPA2 only', WPA2, 0, 200, rsne([2], 0x0c)),
            ('beacon, WPA2 and WPA3', WPA2 | SAE, 0x20, 200, rsne([2, 8], 0x8c, BIP)),
            ('beacon, WPA2 and WPA3, frame protection not set', WPA2 | SAE, 0, 200, rsne([2, 8], 0x8c, BIP)),
            ('beacon, WPA3 only', SAE, 0x60, 200, rsne([8], 0xcc, BIP)),
            ('beacon, no room for WPA3', WPA2 | SAE, 0x20, 31, rsne([2], 0x8c, BIP if bip else b'\0\0'))):
        f = Fw(); f.bip = bip
        buf = f.new(0x200, b'\xee' * 0x200)
        f.w32(f.cfg + 0x5c, auth); f.w32(f.cfg + 0x32c, mfp)
        end = f.call(0x2375f4, f.wlc, f.cfg, buf, room)
        check(name, f.rd(buf, end - buf), want)
        check(name + ': rest', (f.rd(end, 4), f.r32(f.cfg + 0x5c)), (b'\xee' * 4, auth))

# The element a station sends
for name, auth, mfp, ie, want, wpa in (
        ('WPA2 station, WPA2 network', WPA2, 0, rsne([2], 0), 0, 0x80),
        ('WPA2 station, mixed network', WPA2 | SAE, 0x20, rsne([2], 0), 0, 0x80),
        ('WPA3 station, mixed network', WPA2 | SAE, 0x20, rsne([8], 0x80), 0, 0x80),
        ('WPA3 station without frame protection', WPA2 | SAE, 0x20, rsne([8], 0), 31, 0),
        ('WPA3 station, WPA2 network', WPA2, 0, rsne([8], 0x80), 12, 0),
        ('WPA3 station, WPA3 network', SAE, 0x60, rsne([8], 0xc0), 0, 0x8000),
        ('WPA2 station, WPA3 network', SAE, 0x60, rsne([2], 0x80), 12, 0),
        ('station that names two key types', WPA2 | SAE, 0x20, rsne([2, 8], 0x80), None, None),
        ('truncated element', WPA2 | SAE, 0x20, bytes([48, 14]) + rsne([8], 0x80)[2:16], None, None),
        ('huge cipher count', WPA2 | SAE, 0x20, bytes([48, 20]) + bytes.fromhex('0100000fac04ffff') + b'\0' * 12, 12, 0),
        ('WPA3 station with a cached key', WPA2 | SAE, 0x20, bytes([48, 38]) + rsne([8], 0x80)[2:] + b'\1\0' + bytes(16), 0, 0x80)):
    f = Fw(); buf = f.new(0x200, ie); scb = f.new(0x400)
    f.w32(f.cfg + 0x5c, auth); f.w32(f.cfg + 0x32c, mfp); f.w32(f.wlc + 0x634, f.new(16))
    err = f.call(0x237b18, f.wlc, f.cfg, buf, scb)
    if want is not None:
        check(name, (err, f.r32(scb + 0x34) if not err else 0), (want, wpa))
    check(name + ': element and network unchanged', (f.rd(buf, len(ie)), f.r32(f.cfg + 0x5c)), (ie, auth))

# Authentication frames from a station
hdr = b'\xb0\0\0\0' + AP + STA + AP + b'\0\0'
commit = struct.pack('<HHH', 3, 1, 0) + bytes(range(98))
confirm = struct.pack('<HHH', 3, 2, 0) + bytes(34)
def rx(f, body, auth, h=hdr):
    f.w32(f.cfg + 0x5c, auth)
    ap = f.new(0x40); f.w32(ap + 0x2c, f.wlc)
    f.call(0x241000, ap, f.cfg, f.new(32, h), f.new(len(body), body), len(body), 0, 0, 0)
    return f.log
f = Fw()
check('SAE commit goes to the host', rx(f, commit, WPA2 | SAE), ['cleanup', ('set', 4), ('event', 3, STA, 0, 0, 3, commit)])
check('SAE commit: type noted', f.rd(f.scbs[STA] + 0xda, 1), b'\3')
answer = b'\xb0\0\0\0' + STA + AP + AP + b'\0\0' + commit
arg = f.new(len(answer), answer)
check('commit of the host: result', f.call(0x233950, f.wlc, 325, arg, len(answer), 0), 0)
check('commit of the host goes out', f.log, [('alloc', 0xb0, STA, AP, AP), ('send', 0x1234, True, commit)])
check('SAE confirm goes to the host', rx(f, confirm, WPA2 | SAE), [('set', 4), ('event', 3, STA, 0, 0, 3, confirm)])
answer = answer[:24] + confirm
arg = f.new(len(answer), answer)
check('confirm of the host: result', f.call(0x233950, f.wlc, 325, arg, len(answer), 0), 0)
check('confirm of the host authenticates the station', f.log[1:], [('send', 0x1234, True, confirm), ('clear', 4), ('set', 1), ('authed', 1)])
answer = answer[:24] + struct.pack('<HHH', 3, 2, 1)
f.call(0x233950, f.wlc, 325, f.new(30, answer), 30, 0)
check('refusal of the host does not', len(f.log), 2)
check('too short', f.call(0x233950, f.wlc, 325, arg, 29, 0), -14)
check('second commit replaces the station', rx(f, commit, WPA2 | SAE)[:2], ['scbfree', 'cleanup'])
f.scbs = {}
check('station gone', f.call(0x233950, f.wlc, 325, arg, 30, 0), -30)
check('confirm without commit', rx(Fw(), confirm, WPA2 | SAE), [])
check('SAE on a WPA2 network', rx(Fw(), commit, WPA2), [])
check('association answer', f.call(0x233950, f.wlc, 327, arg, 30, 0), 0)

# A station with frame protection that starts again, inside the firmware's receive function
for name, scb, alg, want in (('unknown station', 0, 0, 0x26db32), ('known station, SAE', 1, 3, 0x26db32), ('known station, open', 1, 0, 0x26db00)):
    f = Fw(); f.w32(STACK + 0x50, scb and f.scb(STA))
    f.u.reg_write(UC_ARM_REG_SP, STACK); f.u.reg_write(UC_ARM_REG_R8, alg)
    f.u.hook_add(UC_HOOK_CODE, lambda u, a, n, _: a in (0x26db00, 0x26db32) and u.emu_stop(), begin=0x26db00, end=0x26db32)
    f.u.emu_start(0x26daf6 | 1, END, count=50)
    check('starts again: ' + name, f.u.reg_read(UC_ARM_REG_PC), want)

# The RSN extension element, through the registration the firmware does at start
f = Fw(); akm = f.new(16); f.w32(akm, f.wlc)
seen = {}
def reg(u, a, n, _):
    sp = u.reg_read(UC_ARM_REG_SP)
    seen.update(args=[f.arg(i) for i in range(10)]); f.ret(0)
def add(u, a, n, _):
    seen.update(ie=[f.arg(i) for i in range(6)]); f.ret(0)
f.replace(0x2f98d8, reg)
f.replace(0x2fecc0, add)
f.call(sym['wpa3_akm_register'], f.pub, 0x9de04, 0x315d61, akm, 0x2f349, 0, 0, 0, 0, 0)
check('key type module', seen['args'][:8], [f.pub, 0x9de04, 0x315d61, akm, 0x2f349, 0, 0, 0])
check('RSNXE in beacons and probe responses', (seen['ie'][1] >> 4, seen['ie'][2]), (8, 244))
table, handler = seen['args'][8:]
name, ident, flags, typ = struct.unpack('<IHHH', f.rd(table, 10))
check('rsnxe iovar', (f.rd(name, 6), ident, flags, typ), (b'rsnxe\0', 2, 0x4000, 8))
length, make = seen['ie'][3], seen['ie'][4]
out = f.new(16); data = f.new(0x20); f.w32(data + 4, f.cfg); f.w32(data + 0x18, out)
f.w32(f.cfg + 0x5c, WPA2 | SAE)
def iov(p, action=5):
    return f.call(handler, akm, 0, action, 0, f.new(16, p), len(p), 0, 0, 0, 0)
check('no RSNXE at first', f.call(length, akm, data), 0)
check('RSNXE set', (iov(b'\xf4\1\x20'), f.call(length, akm, data)), (0, 3))
f.call(make, akm, data)
check('RSNXE written', f.rd(out, 4), b'\xf4\1\x20\0')
check('RSNXE damaged', iov(b'\xf4\5\x20'), -2)
f.w32(f.cfg + 0x5c, WPA2)
check('no RSNXE on a WPA2 network', f.call(length, akm, data), 0)
f.w32(f.cfg + 0x5c, SAE)
check('RSNXE removed', (iov(b''), f.call(length, akm, data)), (0, 0))
check('rsnxe cannot be read', iov(b'', 4), -23)

# The order of the elements: the firmware's own lists with the RSNXE added.
old = open(sys.argv[1], 'rb').read()
for name, entry in (('probe responses', build.TAGS + 8 * 5), ('beacons', build.TAGS + 8 * 8)):
    ptr, n = struct.unpack_from('<IH', fw, entry - build.BASE)
    tags = f.rd(ptr, n)
    check('element order in ' + name, (n, len(set(tags)), tags[:1], tags[-3:]), (struct.unpack_from('<IH', old, entry - build.BASE)[1] + 1, n, b'\0', bytes([68, 244, 221])))
# The features the radio reports, read the way the driver does (brcmf_feat_firmware_capabilities): the first "sae " only counts
# with a space or the start in front of it and a space or the end behind it.
def driver_finds(caps, word):
    i = caps.find(word)
    return i >= 0 and (i == 0 or caps[i - 1:i] == b' ') and caps[i + len(word):][:1] in (b'', b' ')
f = Fw(); words = []
def bprintf(u, a, n, _):
    fmt = bytearray()
    while (c := f.rd(f.arg(1) + len(fmt), 1)) != b'\0': fmt += c
    words.append(bytes(fmt).replace(b'%d', b'%d' % f.arg(2)))
f.u.hook_add(UC_HOOK_CODE, bprintf, begin=0x4bc4, end=0x4bc4)
f.w32(f.wlc + 0x28, f.new(0x200))
try: f.call(0x230378, f.wlc, 0x1000)
except AssertionError as e: assert 'without stand-in' in str(e), e	# the values they return do not matter here
caps = b''.join(words)
check('features complete', (caps[:7], b' mfp wnm ' in caps, b' cptlv-' in caps, all(32 <= c < 127 for c in caps)), (b'ap sta ', True, True, True))
check('driver finds WPA3', driver_finds(caps, b'sae '), True)
check('the driver would not find it in the middle', driver_finds(caps.replace(b'mfp ', b'mfp sae '), b'sae '), False)

print('%d failed' % fails)
sys.exit(fails > 0)
