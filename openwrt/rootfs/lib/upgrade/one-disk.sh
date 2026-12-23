# One disk: settings and packages on all the flash the system does not need, see /usr/sbin/one-disk.
#
# The kernel (patch 0049) always offers these partitions. "ubi" ends after 32 MiB once disk_mark is
# written, and goes on to the end of the firmware slot otherwise.
#
#   ubi_boot    the same 32 MiB: the system alone
#   disk        the rest of the slot, most of the slot not in use, and misc2, joined
#
# If the disk cannot be used, the router still starts, with default settings kept in memory only.

ONE_DISK_BOOT=$((0x2000000))
# 256 blocks, less those UBI keeps for itself and for bad ones
ONE_DISK_MAX_SYSTEM=$((24 * 1024 * 1024))
ONE_DISK_MARK="RT-AC86U ONEDISK"
ONE_DISK=

one_disk_size() { # partition
	local s="$(sed -n "s/^mtd[0-9]*: \([0-9a-f]*\) .* \"$1\"$/\1/p" /proc/mtd)"
	echo $((0x${s:-0}))
}

one_disk_active() {
	local s="$(one_disk_size ubi)"
	[ "$s" -gt 0 ] && [ "$s" -le $ONE_DISK_BOOT ] && [ "$(one_disk_size disk)" -gt 0 ]
}

one_disk_ubi() { # partition -> ubi device
	local d m="$(find_mtd_index "$1")"
	[ -n "$m" ] || return
	for d in /sys/class/ubi/ubi*; do
		[ "$(cat "$d/mtd_num" 2>/dev/null)" = "$m" ] && { echo "${d##*/}"; return; }
	done
}

one_disk_has() { # ubi device, volume name
	grep -qx "$2" /sys/class/ubi/"$1"_*/name 2>/dev/null
}

# Nobody makes the device files early in the start and late in an update
one_disk_nodes() { # ubi device
	local d v
	for d in /sys/class/ubi/"$1" /sys/class/ubi/"$1"_*; do
		[ -e "$d/dev" ] || continue
		v="$(cat "$d/dev")"
		rm -f "/dev/${d##*/}"
		mknod -m 0600 "/dev/${d##*/}" c "${v%:*}" "${v#*:}"
	done
}

one_disk_image_ok() { # image
	# In its device tree, which is not packed. The byte before it can be anything
	bcm4908img extract -i "$1" -t bootfs 2>/dev/null | tr '\0' '\n' | grep "rt-ac86u-one-disk$" >/dev/null
}

one_disk_check_image() { # image
	one_disk_active || return 0
	one_disk_image_ok "$1" && return 0
	echo "This image is from before the one-disk layout and would not start. To go back to it, use the rescue mode."
	return 1
}

# Everything that can go wrong before something is erased
one_disk_prepare() { # image, system
	local p
	if one_disk_active; then ONE_DISK=yes; CI_UBIPART=ubi
	elif [ -e /tmp/one-disk ] && [ "$(one_disk_size disk)" -gt 0 ]; then ONE_DISK=switch; CI_UBIPART=ubi_boot
	else return 0; fi

	one_disk_image_ok "$1" || { echo "The image does not know the one-disk layout"; return 1; }
	[ "$(wc -c < "$2")" -le $ONE_DISK_MAX_SYSTEM ] || { echo "The system is too large for the one-disk layout"; return 1; }
	for p in ubi storage misc2; do
		[ -z "$(one_disk_ubi $p)" ] || nand_detach_ubi $p || return 1
	done
}

# Instead of nand_do_upgrade
one_disk_upgrade() { # system
	local boot disk m="$(find_mtd_index disk)"

	nand_upgrade_ubinized "$1" cat || nand_do_upgrade_failed
	[ $ONE_DISK = yes ] || printf "$ONE_DISK_MARK" | mtd write - disk_mark
	boot="$(one_disk_ubi $CI_UBIPART)"
	one_disk_nodes "$boot"

	disk="$(one_disk_ubi disk)"
	if [ -z "$disk" ]; then
		[ $ONE_DISK = yes ] && ubiattach -m "$m"
		disk="$(one_disk_ubi disk)"
		if [ -z "$disk" ]; then
			ubiformat "/dev/mtd$m" -y -q
			ubiattach -m "$m"
			disk="$(one_disk_ubi disk)"
		fi
	fi
	if [ -n "$disk" ]; then
		one_disk_nodes "$disk"
		one_disk_has "$disk" rootfs_data && ubirmvol "/dev/$disk" -N rootfs_data
		if ubimkvol "/dev/$disk" -N rootfs_data -m; then
			one_disk_nodes "$disk"
			# The image brings a small one of its own. While that is there, the disk is not used
			ubirmvol "/dev/$boot" -N rootfs_data
			CI_DATA_UBIPART=disk
		fi
	fi
	nand_do_upgrade_success
}
