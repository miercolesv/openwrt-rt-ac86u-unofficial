# RT-AC86U only. Reserve ID 2 for a small, static settings archive. Its name
# commits the request only after readback. IDs 0 and 1 are rootfs and rootfs_data.
# All destructive work happens in preinit, before anyone attaches "disk".
# The running kernel still sees a 32 MiB "ubi" until the second restart.

od_part() { # partition, byte offset relative to parent, size
	local n d
	n="$(find_mtd_index "$1")"
	case "$n" in ''|*[!0-9]*) return 1;; esac
	d=/sys/class/mtd/mtd$n
	[ "$(cat "$d/name")" = "$1" ] && [ "$(cat "$d/offset")" = "$2" ] &&
		[ "$(cat "$d/size")" = "$3" ] && [ "$(cat "$d/erasesize")" = 131072 ]
}

od_geometry() { # expected ubi length
	local active other
	tr '\000' '\n' < /proc/device-tree/compatible | grep -qx 'asus,rt-ac86u' || return 1
	active="$(cat /sys/class/mtd/mtd$(find_mtd_index firmware)/offset)" || return 1
	case "$active" in
		1048576) other=100663296 ;;
		100663296) other=1048576 ;;
		*) return 1 ;;
	esac
	od_part firmware "$active" 99614720 && od_part backup "$other" 99614720 &&
		od_part bootfs 0 8388608 && od_part ubi 8388608 "$1" &&
		od_part ubi_boot 8388608 33554432 && od_part disk_mark 41943040 524288 &&
		od_part disk_rest 42467328 57147392 && od_part storage 8388608 91226112 &&
		od_part misc2 208666624 49283072 && [ "$(one_disk_size disk)" = 197656576 ] &&
		[ "$(cat /sys/class/mtd/mtd$(find_mtd_index disk_mark)/bad_blocks)" = 0 ] &&
		[ "$(cat /sys/class/ubi/${OD_BOOT}_0/name)" = rootfs ] &&
		[ "$(cat /sys/class/ubi/$OD_BOOT/ro_mode)" = 0 ]
}

od_marker() {
	local n="$(find_mtd_index disk_mark)"
	[ "$(dd if="/dev/mtd${n}ro" bs=16 count=1 2>/dev/null)" = "$ONE_DISK_MARK" ]
}

od_sum() {
	local sum
	sum="$(sha256sum "$1")" || return 1
	printf '%s\n' "${sum%% *}"
}

od_archive() {
	local n
	n="$(wc -c < "$1")" || return 1
	[ "$n" -gt 0 ] && [ "$n" -le 4194304 ] &&
		gunzip -t "$1" && tar -tzf "$1" > "$OD_DIR/list" &&
		grep -Eq '^(\./)?etc/config/network$' "$OD_DIR/list"
}

od_check() {
	local disk tool
	# A script copied to the writable overlay cannot change early boot.
	[ -f /rom/lib/upgrade/one-disk-undo.sh ] && grep -q od_resume /rom/lib/preinit/25_one_disk || {
		echo "Install an image containing the undo preinit hook first." >&2
		return 1
	}
	OD_BOOT="$(one_disk_ubi ubi)"
	disk="$(one_disk_ubi disk)"
	[ -n "$OD_BOOT" ] && [ -n "$disk" ] &&
		od_geometry 33554432 && od_marker &&
		[ "$(cat /sys/class/ubi/$OD_BOOT/volumes_count)" = 1 ] &&
		[ "$(cat /sys/class/ubi/$disk/volumes_count)" = 1 ] &&
		[ "$(cat /sys/class/ubi/${disk}_0/name)" = rootfs_data ] &&
		grep -q "^/dev/${disk}_0 /overlay ubifs rw," /proc/mounts &&
		[ "$(readlink /overlay/.fs_state)" = 2 ] || {
		echo "Expected a healthy RT-AC86U one-disk overlay after startup." >&2
		return 1
	}
	for tool in sysupgrade ubimkvol ubiupdatevol ubirename ubirmvol sha256sum mtd gunzip tar; do
		command -v "$tool" >/dev/null || return 1
	done
}

od_request() (
	case "$1" in
		--check|--confirm) ;;
		*) echo "Use one-disk undo --check first. --confirm discards packages and files outside the settings backup and restarts twice."; return 1 ;;
	esac
	umask 077
	OD_DIR=/tmp/one-disk-undo
	mkdir "$OD_DIR" || return 1
	trap 'rm -rf "$OD_DIR"' EXIT
	od_check || return 1
	local file="$OD_DIR/settings.tgz" sum bytes free
	sysupgrade -b "$file" && od_archive "$file" || {
		echo "No valid settings archive under 4 MiB." >&2
		return 1
	}
	bytes="$(wc -c < "$file")"
	free="$(cat /sys/class/ubi/$OD_BOOT/avail_eraseblocks)" || return 1
	[ "$free" -ge $(((bytes + 126975) / 126976 + 4)) ] || return 1
	echo "Ready to undo. Settings archive: $bytes bytes. Only sysupgrade settings will be kept."
	[ "$1" = --confirm ] || return 0
	sum="$(od_sum "$file")" || return 1
	ubimkvol "/dev/$OD_BOOT" -n 2 -N undo_tmp -t static -s "$bytes" || return 1
	# Only the new node may lag behind hotplug. Leave the live root device alone.
	if [ ! -e "/dev/${OD_BOOT}_2" ]; then
		local dev="$(cat /sys/class/ubi/${OD_BOOT}_2/dev)"
		mknod -m 600 "/dev/${OD_BOOT}_2" c "${dev%:*}" "${dev#*:}" || [ -e "/dev/${OD_BOOT}_2" ] || {
			ubirmvol "/dev/$OD_BOOT" -N undo_tmp
			return 1
		}
	fi
	if ! ubiupdatevol "/dev/${OD_BOOT}_2" "$file" ||
	   [ "$(od_sum "/dev/${OD_BOOT}_2")" != "$sum" ] ||
	   ! ubirename "/dev/$OD_BOOT" undo_tmp "ac86u-undo-$sum"; then
		ubirmvol "/dev/$OD_BOOT" -N undo_tmp
		return 1
	fi
	echo "Settings verified. Undo armed. Keep power connected for both restarts."
	sync
	reboot
)

od_erase() {
	# OpenWrt mtd can return success even when MEMERASE failed. -qq leaves
	# only errors on stderr. Never clear the marker after an erase error.
	local msg
	case "$1" in disk_rest|disk_mark) ;; *) return 1 ;; esac
	msg="$(mtd -qq erase "$1" 2>&1)" || return 1
	[ -z "$msg" ] || { echo "$msg" >&2; return 1; }
}

od_restore() {
	local vol="$OD_DIR/mnt" name file="$OD_DIR/settings.tgz" rc=0
	# A power cut may have left the new volume partially populated.
	name="$(cat /sys/class/ubi/${OD_BOOT}_1/name 2>/dev/null)"
	case "$name" in
		'') ubimkvol "/dev/$OD_BOOT" -n 1 -N undo_new -m || return 1 ;;
		undo_new) ;;
		rootfs_data) # Rename succeeded on a previous attempt
			ubirmvol "/dev/$OD_BOOT" -n 2
			return $? ;;
		*) return 1 ;;
	esac
	one_disk_nodes "$OD_BOOT"
	mkdir "$vol" && mount -t ubifs "/dev/${OD_BOOT}_1" "$vol" || return 1
	cp "$file" "$vol/sysupgrade.tgz" && sync &&
		[ "$(od_sum "$vol/sysupgrade.tgz")" = "$OD_SUM" ] || rc=1
	umount "$vol" || return 1
	[ "$rc" = 0 ] && ubirename "/dev/$OD_BOOT" undo_new rootfs_data &&
		ubirmvol "/dev/$OD_BOOT" -n 2
}

od_resume() (
	local p
	umask 077
	OD_DIR=/tmp/one-disk-undo
	mkdir "$OD_DIR" || return 1
	trap 'rm -f "$OD_DIR/settings.tgz" "$OD_DIR/list" "$OD_DIR/mark"; rmdir "$OD_DIR/mnt" "$OD_DIR" 2>/dev/null || :' EXIT
	[ "$(cat /sys/class/ubi/${OD_BOOT}_2/type)" = static ] &&
		[ "$(cat /sys/class/ubi/${OD_BOOT}_2/data_bytes)" -le 4194304 ] || return 1
	for p in disk storage misc2 disk_rest disk_mark ubi_boot firmware backup; do
		[ -z "$(one_disk_ubi "$p")" ] || return 1
	done
	one_disk_nodes "$OD_BOOT"
	cat "/dev/${OD_BOOT}_2" > "$OD_DIR/settings.tgz" &&
		[ "$(od_sum "$OD_DIR/settings.tgz")" = "$OD_SUM" ] &&
		od_archive "$OD_DIR/settings.tgz" || return 1
	if one_disk_active; then
		od_geometry 33554432 && od_marker &&
			[ "$(cat /sys/class/ubi/$OD_BOOT/volumes_count)" = 2 ] || return 1
		# Stale UBI headers from "disk" must never join the system UBI.
		od_erase disk_rest && od_erase disk_mark || return 1
		# Verify the marker no longer matches before requesting a second restart.
		local marker="$(find_mtd_index disk_mark)"
		dd if="/dev/mtd${marker}ro" of="$OD_DIR/mark" bs=16 count=1 2>/dev/null &&
			[ "$(wc -c < "$OD_DIR/mark")" = 16 ] &&
			! grep -qF "$ONE_DISK_MARK" "$OD_DIR/mark" || return 1
		echo "one-disk: tail cleared, restarting for plain UBI"
		sync
		reboot -f
		return 1
	fi
	od_geometry 91226112 && od_restore || return 1
	echo "one-disk: plain overlay ready"
)
