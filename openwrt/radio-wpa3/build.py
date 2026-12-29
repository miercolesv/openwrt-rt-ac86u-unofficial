#!/usr/bin/env python3
"""Add WPA3 for the access point to the 160 MHz radio firmware (GT-AC2900
10.10.122.20 for the BCM4366c0).

    build.py FIRMWARE.bin OUT.bin

Compiles wpa3.c, writes it into an unused gap of the firmware and changes the
places that lead to it. Every place is compared with the original bytes first,
so another firmware is refused. Needs arm-none-eabi-gcc (Ubuntu package
gcc-arm-none-eabi). The file keeps its length. Test: test.py."""
import hashlib, os, struct, subprocess, sys, tempfile

BASE = 0x200000
GAP, GAP_END = 0x203090, 0x204000
SHA256 = '84f565d81d26aa8e531ce08a930cb5bf9eb754bd913790e6db3b823867a0d013'
HERE = os.path.dirname(os.path.abspath(__file__))
TAGS = 0x29d84c		# order of the elements per frame type: pointer, count

def branch(src, dst, link):
    off = dst - (src + 4)
    assert off % 2 == 0 and -(1 << 24) <= off < 1 << 24
    s = off < 0
    i1, i2 = off >> 23 & 1, off >> 22 & 1
    return struct.pack('<HH', 0xf000 | s << 10 | off >> 12 & 0x3ff,
                       (0xd000 if link else 0x9000) | (i1 ^ s ^ 1) << 13 | (i2 ^ s ^ 1) << 11 | off >> 1 & 0x7ff)

def compile_payload():
    with tempfile.TemporaryDirectory() as t:
        elf, raw = t + '/w.elf', t + '/w.bin'
        subprocess.run(['arm-none-eabi-gcc', '-mcpu=cortex-r4', '-mthumb', '-Os', '-ffreestanding',
                        '-fno-builtin', '-fno-jump-tables', '-Wall', '-Wextra', '-Wno-unused-parameter',
                        '-Werror', '-nostdlib', '-T', HERE + '/link.ld', '-Wl,-e,wpa3_ioctl', '-o', elf,
                        HERE + '/entry.S', HERE + '/wpa3.c'], check=True)
        subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '--set-section-flags',
                        '.wpa3=alloc,load,contents', elf, raw], check=True)
        nm = subprocess.run(['arm-none-eabi-nm', elf], check=True, capture_output=True, text=True).stdout
        # nm shows Thumb code without its bit 0, so an odd address is data that really is there.
        sym = {l.split()[2]: int(l.split()[0], 16) for l in nm.splitlines() if len(l.split()) == 3}
        assert not any(sym[n] & 1 for n in ('wpa3_ap_auth', 'wpa3_rsn_parse', 'wpa3_rsn_build', 'wpa3_ioctl', 'wpa3_akm_register', 'wpa3_auth_again'))
        return open(raw, 'rb').read(), sym

def patch(fw):
    code, sym = compile_payload()
    fw = bytearray(fw)
    def put(addr, old, new):
        o = addr - BASE
        assert len(old) == len(new) and fw[o:o + len(old)] == old, 'unexpected bytes at %#x' % addr
        fw[o:o + len(new)] = new
    w = lambda v: struct.pack('<I', v)
    # The gap goes to the memory pool at start; its end becomes its beginning.
    put(0x2ede10, w(GAP_END), w(GAP))
    put(GAP, bytes(GAP_END - GAP), code.ljust(GAP_END - GAP, b'\0'))
    push11, push10 = bytes.fromhex('2de9f04f'), bytes.fromhex('2de9f047')
    for addr, old, name in ((0x241000, push11, 'wpa3_ap_auth'), (0x237b18, push11, 'wpa3_rsn_parse'),
                            (0x2375f4, push11, 'wpa3_rsn_build'), (0x233950, push10, 'wpa3_ioctl')):
        put(addr, old, branch(addr, sym[name], False))
    # Authentication type 3 (SAE) is no longer refused as unknown.
    put(0x26dab2, bytes.fromhex('b8f1020f'), bytes.fromhex('b8f1030f'))
    # A station that starts again: entry.S.
    put(0x26dafa, bytes.fromhex('bef1000f'), branch(0x26dafa, sym['wpa3_auth_again'], False))
    # Key type module: also register the RSNXE.
    put(0x2fadc2, branch(0x2fadc2, 0x2f98d8, True), branch(0x2fadc2, sym['wpa3_akm_register'], True))
    # Capabilities: "cptlv-%d " becomes "cptlv-%d sae ".
    put(0x230668, w(0x289c80), w(sym['wpa3_cap']))
    put(TAGS + 8 * 5, struct.pack('<IH', 0x9eb2a, 50), struct.pack('<IH', sym['wpa3_probe_tags'], 51))
    put(TAGS + 8 * 8, struct.pack('<IH', 0x9eae7, 51), struct.pack('<IH', sym['wpa3_beacon_tags'], 52))
    return bytes(fw), len(code), sym

if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    fw = open(sys.argv[1], 'rb').read()
    if hashlib.sha256(fw).hexdigest() != SHA256:
        sys.exit('%s is not GT-AC2900 10.10.122.20' % sys.argv[1])
    out, size, _ = patch(fw)
    open(sys.argv[2], 'wb').write(out)
    print('%d of %d bytes used, sha256 %s' % (size, GAP_END - GAP, hashlib.sha256(out).hexdigest()))
