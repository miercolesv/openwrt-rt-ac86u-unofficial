#!/usr/bin/env python3
"""Device trees for the virtual router, called by run.sh.

    device-tree.py ROUTER.dts VIRT.dts FOLDER

Takes QEMU's own device tree, gives it the router's name and its flash chip with the partitions from
ROUTER.dts, and writes FOLDER/slot1.dtb and slot2.dtb. They differ in what the bootloader tells the
kernel: which firmware slot it has started.
"""

import re
import subprocess
import sys

# "brcm_blparms" holds the start of the system's slot in KiB
SLOTS = {1: 0x100000, 2: 0x6000000}


def block(text, start):
    """The device tree node that begins at START, up to its closing brace."""
    depth = 0
    for i in range(start, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if text[i] == "}" and depth == 0:
            return text[start:i + 1] + ";"
    raise ValueError("no end")


def replace(text, old, new):
    if old not in text:
        sys.exit(f"not in QEMU's device tree: {old}")
    return text.replace(old, new, 1)


router_dts, virt_dts, folder = sys.argv[1:]
router = open(router_dts).read()
partitions = block(router, re.search(r'partitions \{\s*compatible = "brcm,bcm4908-partitions"', router).start())

virt = open(virt_dts).read()
virt = replace(virt, 'compatible = "linux,dummy-virt";', 'compatible = "asus,rt-ac86u", "linux,dummy-virt";')
virt = virt[:virt.rindex("};")]

for slot, start in SLOTS.items():
    # The addresses are in memory, vm.py knows them too. The second chip brings files into the router
    tree = replace(virt, 'model = "linux,dummy-virt";',
                   f'model = "Asus RT-AC86U"; brcm_blparms = "NAND_RFS_OFS={start >> 10}";') + f"""
	reserved-memory {{
		#address-cells = <2>;
		#size-cells = <2>;
		ranges;
		flash-memory@60000000 {{ reg = <0 0x60000000 0 0x14000000>; no-map; }};
	}};
	flash@60000000 {{
		compatible = "mtd-ram";
		reg = <0 0x60000000 0 0x10000000>;
		bank-width = <4>;
		erase-size = <0x20000>;
		{partitions}
	}};
	flash@70000000 {{
		compatible = "mtd-ram";
		reg = <0 0x70000000 0 0x4000000>;
		bank-width = <4>;
		erase-size = <0x20000>;
		linux,mtd-name = "image";
	}};
}};
"""
    subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", f"{folder}/slot{slot}.dtb"],
                   input=tree.encode(), check=True)
