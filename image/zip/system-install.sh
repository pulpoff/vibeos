#!/system/bin/sh
# install.sh choose|auto|prepare|chunks|flush|finish: the VibeOS system zip (one root file system for every device), run by
# updater-script in LineageOS recovery. The device's own zip comes right after it, in the same recovery session.
# The one-zip install (vibeos-VERSION-DEVICE.zip, 0.1.8: this system and one device's zip in a single zip, for a new
# user) runs auto instead of choose, then the same steps, then the device zip's in the same updater-script.
#
#   choose   two questions, each a short menu (Volume Down / Up move the ">", Power chooses), answers to /tmp/vibeos.prop:
#            1. where:  existing  the partition named "linux" (or "vibeos") an earlier install made: only the system
#                                 in it is replaced (its users' files too); Android and its data stay
#                       new       a NEW partition "linux" carved from the end of userdata; Android stays, its data
#                                 is erased (a shrunk userdata cannot be kept)
#                       image     a file in Android's data, /data/lost+found/vibeos/rootfs.img; Android and its
#                                 data stay (an earlier Linux image file there is replaced)
#                       whole     all of userdata becomes "linux": Android's data is gone (asks for a second Power)
#            The S20 FE's partition is named "vibeos" instead (its boot looks for that name): existing and whole,
#            whole only after its device zip has checked the phone in this recovery session (see S20READY).
#            2. size:   new and image only (GB)
#            Only what this device's zip can boot is offered (devices this zip knows; any other: everything).
#            Nothing pressed for two minutes: cancel, nothing written.
#   auto system  the system zip alone, part 1 of a 2-part install (0.1.8, owner, 2026-12-09: "it should format all
#            of phone data and install on it as linux filesystem" and "expect second part (bootloader + kernel)"):
#            auto's choice below on any device, no question. On a device the one-zips do not know, the partition
#            is "linux" (kind part, the root ext4 labelled vibeos, as 0.1.6's "whole" left it): userdata becomes
#            it, to the end of its disk, or an earlier "linux" or "vibeos" is used again. Before anything is
#            written it stops, changing nothing, when the package is read from the internal storage (zip_on_data),
#            when recovery's dd cannot read the storage the way the zip writes it (dio_check: the S10e and S20 FE
#            need O_DIRECT; any other device writes through the page cache where its dd has none), when the
#            partition table cannot be read whole (gpt_save, vibeos-part), and with no userdata and no earlier
#            VibeOS partition. The table from before is kept (gpt-before.bin and .txt, see gpt_save): 4 MiB into
#            the partition until the root is written (a run after a restart finds it there), then in the root,
#            /var/lib/vibeos/install/; an install again takes the earlier root's copy. finish leaves the marker
#            (installed-to and /tmp/vibeos.prop: the partition's name, number and disk, the root's label and UUID)
#            and the updater-script says that part 2, the device's zip (its kernel and boot), has to follow now
#   auto     the one-zip install's choice, made without a question (owner, 2026-12-06: "no questions asked",
#            "automatic creating of linux partition for complete storage on device"): VibeOS takes the whole phone.
#            With userdata, it and an earlier partition of VibeOS's name behind it (a dual-boot install's) become that
#            partition up to the end of the disk (whole: Android, its data and the earlier Linux are erased). With no
#            userdata but that partition (an earlier whole install, or one a restart cut short after the table was
#            written), it is used again, all it holds erased (existing). Anything else: refused, nothing written. The
#            name is the device's (PNAME: linux, the S20 FE's vibeos). Only on the devices one-zip installs exist for.
#            The POCO X3 NFC's partition is "linux" with a GPT of its own inside (kind nested: the ESP, then the root),
#            made new in all of it: an earlier "linux" with that GPT, or one without (a restart cut the install short
#            after the table was written), is used again, all it holds erased.
#            The Galaxy Tab S5e's root goes into userdata itself, under its own name (inplace): the partition table is
#            never written there. Its eMMC ignores writes to the primary table: r3's rename of userdata to "linux"
#            (2026-12-08) reached the backup table only, the tablet started with the old one, and its initramfs never
#            found a "linux". That initramfs also boots a userdata whose ext4 label is gts4lv_root: finish gives the
#            root that label, last, after pointing its /etc/fstab at it. A "linux" there and no userdata (an install
#            whose rename did stick) is used again (existing)
#   The POCO X3 NFC asks nothing: a partition "linux" that carries its own GPT (an earlier install's) is used
#            as it is (existing: only the root in it is replaced, the table and Android's data are not touched); with
#            none, all of userdata becomes "linux" (whole) and gets that GPT, as the POCO's U-Boot boots it: Android
#            and its data are gone. A "linux" without a GPT of its own (an install cut short between the two) gets it.
#   prepare  new, whole, inplace: unmount Android's data (refused while something reads from it, such as this zip on
#            the internal storage), then carve or take over the partition (inplace: userdata as it is, a map or mount
#            over it let go of first); image: make room for the file, the Tab S5e's
#            extent list at the end of recovery cleared first (clear_extents: it names the old file's blocks). Points
#            /tmp/vibeos-root at where the root goes (a partition, or the root partition inside a "linux" that
#            carries its own GPT, through a loop device) and clears its first and last MiB (wipe_ends: an earlier
#            system's GPT or file system there must not outlive the install). The POCO's whole: the GPT tool writes
#            the partition's own GPT (nest: the ESP of ESP_MIB, the root behind it to the end) first
#   chunks   the write path for the parts of rootfs.img (rootfs.img.0, .1, ...: LineageOS's updater cannot extract
#            a zip entry of 4 GiB or more): the device the root goes to and where on it (a partition from its
#            start; the root partition inside a "linux" that carries its own GPT at that root's place in the
#            "linux"; or the image file, made to the root's size first), and that recovery's unzip reads the package
#   write N  part N (0 the first; updater-script runs it for each): unzipped from the package itself (deflated:
#            recovery's unzip -p, its CRC checked) straight into dd, written at N * the part size into the root's
#            device with O_DIRECT (no page cache, no loop device), then read back the same way against the part's
#            sum. package_extract_file into loop devices over the root ran a 5.5 GB Galaxy S10e's recovery (no swap)
#            out of memory into a kernel panic twice (2026-12-06); a stored 5.2 GB zip, read once, did too, as its
#            adb sideload (minadbd) keeps every byte it has served in memory (2026-12-07)
#   flush N  after part N: the root's device written out and its pages dropped, then every clean page cache
#            (vm_drop); never fails the install. A backstop, as is prepare's cap on the dirty pages (vm_tame)
#   abort    SELinux, the vm settings and the memory log as prepare found them
#   finish   every part read back right (write), e2fsck the root, record where it went (/etc/vibeos/installed-to
#            in it, /tmp/vibeos.prop for the device zip); image: the file grown to its size and pinned (chattr +i);
#            new: Android's data and /metadata formatted as LineageOS's "Format data" does; inplace: the root's fstab
#            and then its label gts4lv_root, read back.
#
# Writes nothing to efs, sec_efs, cpefs, radio, modem or persist, and prints no IMEI, serial, MAC or BD address.
ACTION=${1:-} PART=${2:-}
. /tmp/vibeos-lib.sh
set -u
SUMS=$T-sums.txt
ROOT=$T-mnt
SIZES_NEW="10 20 30 50"
SIZES_IMG="10 20 30 40 50 100"
DEVICE=$(getprop ro.product.device); [ -n "$DEVICE" ] || DEVICE=$(getprop ro.build.product)
# what each device's zip boots: the S10e's, S10's and S10+'s U-Boot a partition named linux; the POCO's U-Boot the GPT inside a
# linux partition (which only the POCO's own zip makes); the Tab S5e's initramfs a file in Android's data, mapped
# by its extents; the S20 FE's initramfs (in its kernel, which U-Boot starts from BOOT) the partition named vibeos:
# the whole phone (owner, 2026-11-24), LineageOS Recovery staying in RECOVERY as the way back. Any other device:
# everything is offered. PNAME: the name new and whole give the partition
AUTO= PNAME=linux
case $DEVICE in
beyond0lte|beyond0|beyond1lte|beyond1|beyond2lte|beyond2) KINDS="existing new whole" ;;
surya|karna)        KINDS="nested"; AUTO=1; DIO_CACHED=1 ;;	# no questions (owner, 2026-11-23): see choose. LineageOS 22.2's recovery: dio
gts4lvwifi|gts4lv)  KINDS="image"; DIO_CACHED=1 ;;	# LineageOS 22.2's recovery: dio. The one-zip: inplace (auto)
r8s|r8sxx)          KINDS="existing whole"; PNAME=vibeos ;;
# the Xiaomi Pad 5: its initramfs (in the active slot's boot, boot$NSL) boots the partition named linux; dio. Never
# written besides the per-unit ones: persistbak, the other slot's boot and dtbo, vendor_boot, vbmeta, super
nabu)               KINDS="existing whole"; DIO_CACHED=1
                    NEVER="$NEVER persistbak boot$NOT dtbo$NOT vendor_boot_a vendor_boot_b vbmeta_a vbmeta_b vbmeta_system_a vbmeta_system_b super" ;;
# any other device: O_DIRECT where its recovery's dd has it, else through the page cache (dio, DIO_CACHED), as on the
# devices whose own recoveries lack it; never the stop after the table is written that a dd without it would cause
*)                  KINDS="existing nested new image whole"; DIO_CACHED=1 ;;
esac
# ALONE: the system zip on its own, part 1 of 2 (auto system leaves alone=1 for the steps after it; auto itself
# starts the session's record again, so an earlier zip's alone=1 is not taken)
ALONE=; [ "$ACTION" = auto ] || ALONE=$(get alone)
# the system zip alone on any other device: the name auto took (an earlier "vibeos" keeps its own)
[ -z "$ALONE" ] || { _pn=$(get pname); [ -z "$_pn" ] || PNAME=$_pn; }
# the GPT tool's --name only where the name is not its own default (every call as before elsewhere)
NAMEOPT=; [ $PNAME = linux ] || NAMEOPT="--name $PNAME"
# The S20 FE's whole phone erases Android's data, and only the S20's own device zip makes the phone start again (it
# writes BOOT); without it the phone would be left with nothing to start but recovery. So whole is offered there
# only when that zip has run once in this recovery session before this one: with no VibeOS system on the phone it
# checks the phone, writes nothing to it, and leaves S20READY (/tmp is this session's). Then this zip, then the
# device zip again
S20READY=/tmp/vibeos-ready-s20
S20WAIT=
case $DEVICE in r8s|r8sxx) grep -qx device=s20 $S20READY 2>/dev/null || S20WAIT=1 ;; esac
can() { case " $KINDS " in *" $1 "*) return 0 ;; esac; return 1; }
# A one-zip install that keeps the partition table from before it, for the way back (gpt_save): the POCO's, the
# Tab S5e's and the Xiaomi Pad 5's, whose makers' firmware is not known to put it back. GPTDOC: the zip's INSTALL file
# that says how. gpt_where: the place of that copy, GSP (partition) and GSA (4 KiB block): the POCO's 4 MiB into the
# partition the root goes into (NAME, or $BY/userdata before the table changes), the Tab S5e's the last 512 KiB of
# recovery, the Xiaomi Pad 5's the last 512 KiB of boot$NSL (the active slot's boot, which the zip writes)
GPTDOC=
# GPT_AGAIN (gpt-before.txt): how to start recovery again; the Tab S5e's "Reboot to recovery" starts Android's BOOT
case $DEVICE in
surya|karna) GPTDOC=INSTALL-poco.txt ;;
gts4lvwifi|gts4lv) GPTDOC=INSTALL-s5e.txt GPT_AGAIN="Advanced, Power off, LineageOS recovery from the boot menu (Volume Down at power-on)" ;;
nabu) GPTDOC=INSTALL-nabu.txt ;;
esac
# the system zip alone keeps the table on every device (its copy is the way back, and gpt_save's read is its check)
[ -z "$ALONE" ] || [ -n "$GPTDOC" ] || GPTDOC=INSTALL-system.txt
gpt_where() {
	case $DEVICE in
	gts4lvwifi|gts4lv) GSP=$(part recovery) || die "no recovery partition"; guard "$GSP"; GSA=$(gpt_tail_at "$GSP") ;;
	nabu) GSP=$(part boot$NSL) || die "no boot$NSL partition"; guard "$GSP"; GSA=$(gpt_tail_at "$GSP") ;;
	*) GSP=$1 GSA=$GPT_AT ;;
	esac
}
# again2 WHY: the Xiaomi Pad 5's one-zip, where the kernel could not take the new partition table in this run
# (something still holds Android's data: drop_maps could not take TWRP's map over it down). The table is written,
# and the second run, after a restart, finishes the install in the partition linux. Its message comes without
# "ERROR" (again=1: see build-zips.sh)
again2() {
	put again 1
	pmsg "prepare: stop for the restart: $1"
	die "Step 1 of 2 is done (not an error): the partition table is written, and the tablet must restart before the rest. In TWRP tap Reboot, then Bootloader; on the computer start TWRP again (fastboot boot with the TWRP image), tap Advanced, ADB Sideload, and sideload the same zip. The second run installs VibeOS."
}
# drop_maps DEV: the device-mapper maps over DEV taken down (TWRP's decryption of Android's data on the Xiaomi Pad 5),
# a map over a map first, each one's mounts first (prepare has unmounted Android's data already), so that the kernel
# takes the new partition table in this same run; 0 when nothing holds DEV any more
# umount_mm MAJ:MIN: every mount of that device (the deepest first), by its number in /proc/self/mountinfo
umount_mm() {
	for _m in $(while read -r _x _y _d _r _p _z; do [ "$_d" != "$1" ] || echo "$_p"; done < /proc/self/mountinfo | sort -r); do
		umount $_m 2> /dev/null || umount -l $_m 2> /dev/null
	done
}
drop_maps() {
	_dn=$(sysname "$1") _i=0
	# the partition itself mounted: ArKT-7's TWRP mounts an existing "linux" at /linux (2026-12-08: BLKPG could not
	# delete it, "Device or resource busy", and the install needed Step 1 of 2)
	umount_mm "$(cat /sys/class/block/$_dn/dev 2> /dev/null)"
	while [ $_i -lt 4 ]; do
		_l=$(ls /sys/class/block/$_dn/holders 2> /dev/null)
		[ -n "$_l" ] || return 0
		for _h in $_l; do
			_t=$_h
			while _u=$(ls /sys/class/block/$_t/holders 2> /dev/null | head -n 1) && [ -n "$_u" ]; do _t=$_u; done
			umount_mm "$(cat /sys/class/block/$_t/dev 2> /dev/null)"
			_nm=$(cat /sys/class/block/$_t/dm/name 2> /dev/null) && dmsetup remove "$_nm" >> $T-dm.err 2>&1 &&
				pmsg "prepare: device-mapper map $_nm ($_t) over $_dn taken down"
		done
		_i=$((_i + 1))
	done
	[ -z "$(ls /sys/class/block/$_dn/holders 2> /dev/null)" ]
}
ESP_MIB=480	# the POCO's ESP, as its k22 image has it (blocks 2048-124927 of 4 KiB): the device zip writes esp.img there
VP=$T-part
# the root file system's size in the zip, as a string (over 2 GiB)
RB=$(grep '^rootfs ' $SUMS 2>/dev/null | cut -d' ' -f2)
# fits BYTES: compared in MiB (BYTES rounded down, the root up), never in bytes: mksh's arithmetic and test are
# 32-bit, and TWRP's toybox expr (2020) compares two numbers by their difference cut to 32 bits, so there
# 114712231936 \>= 4965000000 is 0 (the Xiaomi Pad 5, 2026-12-08: "has room for 109399 MiB, the system needs 4735")
fits() { [ "$(expr "$1" / 1048576)" -ge "$(expr \( "$RB" + 1048575 \) / 1048576)" ]; }
# partition N of DISK: sda31, mmcblk0p31, loop0p31
pdev() { case $DISK in *[0-9]) echo ${DISK}p$1 ;; *) echo $DISK$1 ;; esac; }
unmount_android() {
	for m in $(cut -d' ' -f2 /proc/mounts | grep -E '^/(data|sdcard|storage|metadata)(/|$)' | sort -r); do
		umount $m 2>/dev/null && continue
		case $m in /metadata) umount -l $m 2>/dev/null && continue ;; esac
		die "cannot unmount $m: something reads from it. Is this zip on the internal storage ($ZIP)? This install erases it: use adb sideload"
	done
	! cut -d' ' -f2 /proc/mounts | grep -q -E '^/(data|metadata)(/|$)' || die "Android's data is still mounted"
}
# an existing linux/vibeos partition: EX=name, EXK=part|nested, EXB=bytes the root gets there
existing() {
	EX= EXK= EXB=
	for n in linux vibeos; do
		d=$(part $n) || continue
		EX=$n
		set -- $(nested "$d")
		if [ $# = 3 ]; then EXK=nested EXB=$(expr \( $3 - $2 + 1 \) \* $1)
		else EXK=part EXB=$(expr $(sectors512 "$d") \* 512); fi
		return 0
	done
}
# Android's data free for an image file, in GB (an earlier image counts as free: it is replaced)
image_room() {
	FREE=0 OLDIMG=
	mount_data && data_ext4 && [ -d /data/lost+found ] || return 1
	FREE=$(($(stat -f -c %a /data) / (1073741824 / $(stat -f -c %S /data))))
	for f in $OLD_IMGS; do [ -f $f ] && { OLDIMG="$OLDIMG $f"; FREE=$((FREE + $(stat -c %b $f) / 2097152)); }; done
	return 0
}
# clear_extents: the Tab S5e's device zip writes where the image file lies on userdata (its extents) into the last
# 512 KiB of the recovery partition, after a "GTS4LV-EXTENTS 1" line, and the tablet's initramfs maps its root by that
# list. The new image file lies elsewhere, and the old one's blocks go back to Android: the list goes first, before
# the old file, so that until the device zip writes the new one the initramfs finds no list and stays, instead of
# mounting (or checking with e2fsck -fy) blocks that are now Android's. A recovery partition without the list (any
# other device) is not touched.
clear_extents() {
	# ce_*: guard and sysname set n, x and d in this shell, as every function here shares its variables
	ce_r=$(part recovery) || return 0
	guard $ce_r
	ce_n=$(sectors512 $ce_r) && [ "$ce_n" -gt 1024 ] || return 0
	ce_at=$((ce_n - 1024))
	[ "$(dd if=$ce_r bs=512 skip=$ce_at count=1 2>/dev/null | head -c 14)" = GTS4LV-EXTENTS ] || return 0
	dd if=/dev/zero of=$ce_r bs=512 seek=$ce_at count=1024 conv=notrunc 2>$T-ce.err ||
		die "cannot clear the old extent list at the end of recovery ($(cat $T-ce.err))"
	sync
	[ -z "$(dd if=$ce_r bs=512 skip=$ce_at count=1024 2>/dev/null | tr -d '\000' | head -c 1)" ] ||
		die "the old extent list at the end of recovery was not cleared"
	say "  the old image's extent list cleared: VibeOS starts again once the device zip has run"
}
# auto_choose: the POCO's choice, made without a question (see the top)
other() { if [ -e $BY/userdata ]; then say "No other partition is changed: Android's data stays as it is."; else say "No other partition is changed."; fi; }
auto_choose() {
	existing
	[ -z "$EX" ] || [ $EX = linux ] || die "a partition named '$EX' is there: the POCO boots only one named linux. Nothing was changed"
	if [ -n "$EX" ] && [ $EXK = nested ]; then
		fits $EXB || die "the partition $EX has room for $(expr $EXB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB"
		printf 'mode=existing\nkind=nested\nname=%s\n' $EX >> $P
		say "VibeOS goes into the partition '$EX' of an earlier install ($(expr $EXB / 1073741824) GB): its system is replaced."
		other
	elif [ -n "$EX" ]; then
		fits $(expr $EXB - 536870912) || die "the partition $EX has room for $(expr $EXB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB and the boot partition 480"
		printf 'mode=existing\nkind=nested\nname=%s\nnest=1\n' $EX >> $P
		say "VibeOS goes into the partition '$EX' of an earlier install: what it holds is ERASED."
		other
	else
		[ -e $BY/userdata ] || die "no userdata and no linux partition"
		DISK=$(disk_of $BY/userdata)
		$VP plan-whole $DISK > $T-whole.txt 2> $T-whole.err || die "VibeOS cannot take this phone's userdata: $(cat $T-whole.err | tr '\n' ' ')"
		printf 'mode=whole\nkind=nested\nname=linux\n' >> $P
		say "VibeOS takes all of Android's data partition, as a new partition 'linux'."
		say "Android, its apps and its data are ERASED. With the device zip, every power-on starts VibeOS."
	fi
	say "$SEP"
}
# nest_root PARTITION: the POCO's layout in PARTITION (a GPT of its own: the ESP, then the root to its end, as the k22
# image has it), its old start and end cleared first; RDEV the root inside it (a loop device), ODEV the partition
nest_root() {
	wipe_ends "$1"
	OUT=$($VP nest "$1" $ESP_MIB 2> $T-nest.err) || die "cannot write the partition table inside '$NAME': $(cat $T-nest.err)"
	set -- $1 $OUT
	[ "${2:-}" = nest ] || die "the partition tool said: $OUT"
	blockdev --flushbufs "$1" 2>/dev/null
	KIND=nested DEVP=$1
	open_root
}
# part_45 RC: the GPT tool found, reading the table back from the storage, that its primary half did not take the write
# (4: it put the backup back, the table is as it was) or is neither table (5)
part_45() {
	[ "$1" != 4 ] || die "$(sed 's/^error: //' $T-part.err)"
	[ "$1" != 5 ] || die "the partition table is damaged: $(sed 's/^error: //' $T-part.err). Do not restart before it is put back$( [ -z "$GPTDOC" ] || [ ! -s $GPTB.txt ] || echo " from the copy taken before ($GPTDOC, GOING BACK)")"
}
# gpt_primary_is DISK: DISK's protective MBR, primary header and entries are the ones in $GPTB.bin
gpt_primary_is() {
	set -- "$1" "$(sed -n 's/^sector //p' $GPTB.txt)" "$(sed -n 's/^primary 0 //p' $GPTB.txt)"
	[ -n "$2" ] && [ -n "$3" ] &&
		[ "$(dd if="$1" bs=$2 count=$3 2>/dev/null | sha256sum | cut -d' ' -f1)" = "$(head -c $(($2 * $3)) $GPTB.bin | sha256sum | cut -d' ' -f1)" ]
}
gbytes() {	# literal byte counts (mksh math is 32-bit)
	case $1 in
	10) echo 10737418240 ;; 20) echo 21474836480 ;; 30) echo 32212254720 ;; 40) echo 42949672960 ;;
	50) echo 53687091200 ;; 100) echo 107374182400 ;; *) die "bad size $1" ;;
	esac
}
# zip_on_data: 0 when the package is read from Android's data (the internal storage), which this install erases:
# by its path (under /data or /sdcard, or a block map, "@/cache/recovery/block.map", which reads it from userdata's
# blocks), or by what the updater has open (such a zip, or userdata's block device or a map over it). adb sideload
# (/sideload/package.zip, served by minadbd) and a microSD card are neither
zip_on_data() {
	case $ZIP in @*|/data/*|/sdcard/*|/storage/emulated/*|/storage/self/*|/mnt/user/*|/mnt/runtime/*|/mnt/pass_through/*) return 0 ;; esac
	_zu=$(part userdata) || return 1
	_zh=" $_zu "; for _x in /sys/class/block/$(sysname "$_zu")/holders/*; do [ -e "$_x" ] && _zh="$_zh/dev/block/${_x##*/} /dev/${_x##*/} "; done
	for _zf in /proc/$PPID/fd/*; do
		_zl=$(readlink "$_zf" 2>/dev/null) || continue
		case $_zl in /data/*.zip|/sdcard/*.zip|/storage/emulated/*.zip|/storage/self/*.zip|/mnt/*/emulated/*.zip) return 0 ;; esac
		case $_zh in *" $(readlink -f "$_zl" 2>/dev/null) "*) return 0 ;; esac
	done
	return 1
}
# gpt_from_root DEV: the copy of the partition table from before VibeOS that an earlier install left in its root on DEV
# (/var/lib/vibeos/install/gpt-before.bin and .txt), as $GPTB.bin and .txt; mounted read-only (no journal replay), 0
# when both are there and agree (gpt_check)
gpt_from_root() {
	rm -f $GPTB.bin $GPTB.txt
	mkdir -p $T-old
	mount -t ext4 -o ro,noload "$1" $T-old 2> /dev/null || return 1
	cp $T-old/var/lib/vibeos/install/gpt-before.bin $GPTB.bin 2> /dev/null && cp $T-old/var/lib/vibeos/install/gpt-before.txt $GPTB.txt 2> /dev/null
	umount -D $T-old 2> /dev/null || umount $T-old 2> /dev/null
	gpt_check || { rm -f $GPTB.bin $GPTB.txt; return 1; }
}

case "$ACTION" in
auto)
	: > $P
	ALONE=; if [ "$PART" = system ]; then ALONE=1; put alone 1; [ -n "$GPTDOC" ] || GPTDOC=INSTALL-system.txt; fi
	chmod 755 $VP
	[ -n "$BY" ] || die "no partitions by name (no userdata, linux or recovery). Nothing was changed"
	[ -s $SUMS ] && [ -n "$RB" ] || die "the zip's sums are missing"
	INPLACE= GENERIC=
	case $DEVICE in
	beyond0lte|beyond0|beyond1lte|beyond1|beyond2lte|beyond2|r8s|r8sxx|nabu) FK=part ;;
	gts4lvwifi|gts4lv) FK=part INPLACE=1 ;;	# userdata itself (see the top)
	surya|karna) FK=nested ;;
	*) [ -n "$ALONE" ] || die "the one-zip install is for the Galaxy S10e, S10 and S10+, the Galaxy S20 FE, the Galaxy Tab S5e, the POCO X3 NFC and the Xiaomi Pad 5, not ${DEVICE:-this device}. Nothing was changed"
	   FK=part GENERIC=1 ;;	# the system zip alone: "linux", the root itself (0.1.6's whole)
	esac
	say " "
	say "VibeOS for: ${DEVICE:-this device}. It takes the whole internal storage."
	if [ -n "$ALONE" ]; then
		# what the one-zips' device check does before anything (the device part of this install comes after it)
		! zip_on_data || die "this zip is read from the internal storage ($ZIP), which this install erases. Install it with adb sideload (Apply update, Apply from ADB) or from a microSD card. Nothing was changed"
		_dp=$(part userdata || part $PNAME || part linux || part vibeos) || die "no userdata partition and no earlier VibeOS partition: nothing this zip can install onto. Nothing was changed"
		dio_check "$_dp" || pmsg "auto: no O_DIRECT in this recovery's dd: the root goes through the page cache"
	fi
	existing
	# the S20 FE, as choose: the whole phone only after its device zip has checked it in this session (S20READY), or
	# into the "vibeos" an earlier install made
	[ -z "$ALONE" ] || [ -z "$S20WAIT" ] || [ -n "$EX" ] || die "on the Galaxy S20 FE VibeOS takes the whole phone, and only VibeOS's device zip for the S20 FE makes it start afterwards. Install that zip first (it checks the phone and changes nothing), then this one, then the device zip again. Nothing was changed"
	if [ -n "$GENERIC" ] && [ -n "$EX" ] && [ "$EX" != "$PNAME" ]; then
		# any other device: an earlier "vibeos" (a Nura device zip's initramfs boots "linux" or "vibeos") keeps its name,
		# behind userdata, in front of it (merged over it), or alone
		PNAME=$EX; NAMEOPT="--name $PNAME"
	fi
	[ -z "$ALONE" ] || put pname "$PNAME"
	if [ -e $BY/userdata ] && [ -n "$INPLACE" ]; then
		# the Tab S5e: the root into userdata itself; the partition table is kept as it is (a copy goes along, for the record)
		[ -z "$EX" ] || die "a partition named '$EX' is there beside userdata: this tablet starts '$EX' before a VibeOS in userdata. Nothing was changed"
		UB=$(expr $(sectors512 $BY/userdata) \* 512)
		fits $UB || die "userdata has room for $(expr $UB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB. Nothing was changed"
		DISK=$(disk_of $BY/userdata)
		printf 'mode=inplace\nkind=part\nname=userdata\nfull=1\n' >> $P
		if [ -n "$GPTDOC" ]; then
			# an install again: the copy an earlier one kept in the end of recovery stays the one from before VibeOS while
			# the storage's primary half is still the one it holds (r3's rename, 2026-12-08, reached only the backup half,
			# which that copy can put back); else the table as it is now
			gpt_where $BY/userdata
			if gpt_unstash "$GSP" $GSA && gpt_primary_is $DISK; then
				say "The partition table from before VibeOS is still kept in the end of recovery (sha256 $(sed -n 's/^sha256 //p' $GPTB.txt | cut -c1-16)...)."
				pmsg "auto: partition table from before found in the end of recovery: $(grep -E '^(bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
			else
				gpt_save $DISK 2> $T-gpt.err || die "cannot read this tablet's partition table to keep a copy of it: $(cat $T-gpt.err). Nothing was changed"
				say "The partition table as it is now is kept (sha256 $(sed -n 's/^sha256 //p' $GPTB.txt | cut -c1-16)...), for the way back: $GPTDOC, GOING BACK."
				pmsg "auto: partition table of $DISK saved: $(grep -E '^(sector|primary|backup|bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
			fi
		fi
		say "Android's data partition (userdata) becomes VibeOS's, the whole storage. The partition table is not changed."
		say "Android, its apps and ALL data on the internal storage are ERASED."
	elif [ -e $BY/userdata ]; then
		[ -z "$EX" ] || [ $EX = $PNAME ] || die "a partition named '$EX' is there beside userdata: this phone boots only one named '$PNAME'. Nothing was changed"
		DISK=$(disk_of $BY/userdata)
		$VP $NAMEOPT plan-whole $DISK > $T-whole.txt 2> $T-whole.err || die "VibeOS cannot take this phone's userdata: $(cat $T-whole.err | tr '\n' ' '). Nothing was changed"
		printf 'mode=whole\nkind=%s\nname=%s\nfull=1\n' $FK $PNAME >> $P
		if [ -n "$GPTDOC" ]; then
			# the POCO, the Tab S5e: its partition table as it is now, kept for the way back (see gpt_save)
			gpt_save $DISK 2> $T-gpt.err || die "cannot read this phone's partition table to keep a copy of it: $(cat $T-gpt.err). Nothing was changed"
			say "The partition table as it is now is kept (sha256 $(sed -n 's/^sha256 //p' $GPTB.txt | cut -c1-16)...), for the way back: $GPTDOC, GOING BACK."
			pmsg "auto: partition table of $DISK saved: $(grep -E '^(sector|primary|backup|bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
		fi
		if grep -q ', over userdata$' $T-whole.txt; then
			# an earlier VibeOS partition right in front of Android's data (a phone where VibeOS came first)
			say "The VibeOS partition '$EX' in front of Android's data grows over it, to the end of the storage."
		else
			say "Android's data partition becomes VibeOS's partition '$PNAME', to the end of the storage."
			[ -z "$EX" ] || say "The earlier VibeOS partition '$EX' behind it goes too."
		fi
		say "Android, its apps and ALL data on the internal storage are ERASED."
	elif [ -n "$EX" ]; then
		[ $EX = $PNAME ] || die "a partition named '$EX' is there: this phone boots only one named '$PNAME'. Nothing was changed"
		if [ -n "$GPTDOC" ]; then
			# the copy of the partition table the first run kept (inside it; the Tab S5e's in recovery), if it is there
			rm -f $GPTB.bin $GPTB.txt
			gpt_where "$(part $EX)"
			GSN="'$EX'"; [ "$GSP" = "$(part $EX)" ] || case $DEVICE in nabu) GSN="the end of boot$NSL" ;; *) GSN="the end of recovery" ;; esac
			if gpt_unstash "$GSP" $GSA; then
				say "The partition table from before VibeOS is still kept in $GSN (sha256 $(sed -n 's/^sha256 //p' $GPTB.txt | cut -c1-16)...)."
				pmsg "auto: partition table from before found in $GSN: $(grep -E '^(bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
			elif [ -n "$ALONE" ] && [ $EXK = part ] && gpt_from_root "$(part $EX)"; then
				# an install again over a finished one: the copy its root kept goes into the new root
				say "The partition table from before VibeOS is kept from the earlier system in '$EX' (sha256 $(sed -n 's/^sha256 //p' $GPTB.txt | cut -c1-16)...)."
				pmsg "auto: partition table from before found in the earlier root: $(grep -E '^(bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
			else
				say "(No copy of a partition table from before VibeOS in $GSN.)"
			fi
		fi
		if [ $FK = nested ] && [ $EXK = part ]; then
			# the POCO's "linux" with no GPT of its own yet (the table was written, a restart came before the rest)
			fits $(expr $EXB - 536870912) || die "the partition $EX has room for $(expr $EXB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB and the boot partition 480. Nothing was changed"
			printf 'mode=existing\nkind=nested\nname=%s\nnest=1\nfull=1\n' $EX >> $P
		else
			[ $EXK = $FK ] || die "the partition '$EX' carries a partition table of its own, which this phone does not boot. Nothing was changed"
			fits $EXB || die "the partition $EX has room for $(expr $EXB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB. Nothing was changed"
			printf 'mode=existing\nkind=%s\nname=%s\nfull=1\n' $FK $EX >> $P
		fi
		say "VibeOS goes into the partition '$EX' of an earlier install ($(expr $EXB / 1073741824) GB)."
		say "Everything in it is ERASED."
	else
		die "no userdata and no partition '$PNAME': nothing this zip can install onto. Nothing was changed"
	fi
	# full=1 tells a device zip that its own one-zip checked the device first (device-install.sh: the S10e's leaves
	# recovery, dtbo and vbmeta as they are then). The system zip alone has not: its device zip does everything it does
	# after 0.1.6's whole (mode=whole, full unset), except on the Tab S5e, whose device zip finds the root in userdata
	# itself only with full=1
	[ -z "$ALONE" ] || [ -n "$INPLACE" ] || put full ""
	say "$SEP"
	;;
choose)
	: > $P
	chmod 755 $VP
	[ -n "$BY" ] || die "no partitions by name (no userdata, linux or recovery)"
	[ -s $SUMS ] && [ -n "$RB" ] || die "the zip's sums are missing"
	say " "
	say "VibeOS system for: ${DEVICE:-an unknown device}"
	if [ -n "$AUTO" ]; then auto_choose; exit 0; fi
	OPTS= GB= OLD= DISK=
	existing
	if [ -n "$EX" ]; then
		if { [ $EXK = part ] && can existing; } || { [ $EXK = nested ] && can nested; }; then
			fits $EXB || die "the partition $EX has room for $(expr $EXB / 1048576) MiB, the system needs $(expr $RB / 1048576) MiB"
			OPTS=existing GB=$(expr $EXB / 1073741824)
		fi
	elif can new && [ -e $BY/userdata ]; then
		DISK=$(disk_of $BY/userdata)
		for s in $SIZES_NEW; do $VP $NAMEOPT plan $DISK $s > /dev/null 2> $T-part.err && OPTS="$OPTS new"; [ -z "$OPTS" ] || break; done
	fi
	if can image && image_room; then
		for s in $SIZES_IMG; do [ $FREE -ge $((s + 1)) ] && { OPTS="$OPTS image"; break; }; done
	fi
	if can whole && [ -e $BY/userdata ] && [ -z "$EX" ] && [ -z "$S20WAIT" ]; then
		DISK=$(disk_of $BY/userdata)
		$VP $NAMEOPT plan-whole $DISK > $T-whole.txt 2> $T-whole.err && OPTS="$OPTS whole"
	fi
	if [ -z "$OPTS" ]; then
		case $DEVICE in
		surya|karna) die "no linux partition with its own GPT: install the POCO's VibeOS 0.1.1 zip once first (it makes it, keeping Android's data), then this one" ;;
		esac
		[ -z "$S20WAIT" ] || [ -n "$EX" ] || die "on the Galaxy S20 FE VibeOS takes the whole phone, and only VibeOS's device zip for the S20 FE makes it start afterwards. Install that zip first (it checks the phone and changes nothing), then this one, then the device zip again. Nothing was changed"
		die "this device offers no place for the system ($KINDS): $(cat $T-part.err $T-whole.err 2>/dev/null | tr '\n' ' ')"
	fi
	label() {
		case $1 in
		existing) echo "Replace VibeOS in '$EX'${GB:+ - $GB GB}" ;;
		new)      echo "New partition (ERASES Android data)" ;;
		image)    echo "Image file in Android data (all kept)" ;;
		whole)    echo "Whole device (ERASES Android data)" ;;
		[0-9]*)   echo "$1 GB" ;;
		esac
	}
	warn() { echo "Android's data and apps, and its internal storage."; }
	CONFIRM=whole
	say "Volume Up/Down: move.  Power: choose."
	say "No key for 2 minutes: cancel, no change."
	set -- $OPTS
	menu "1/2  Where to install?" "$@"
	W=$o
	case $W in
	existing) printf 'mode=existing\nkind=%s\nname=%s\n' $EXK $EX >> $P ;;
	whole)    printf 'mode=whole\nkind=part\nname=%s\n' $PNAME >> $P ;;
	new)
		S=
		for s in $SIZES_NEW; do $VP $NAMEOPT plan $DISK $s > /dev/null 2>&1 && S="$S $s"; done
		CONFIRM=
		set -- $S
		menu "2/2  Size of the new partition?" "$@"
		printf 'mode=new\nkind=part\nname=%s\nsize=%s\n' $PNAME $o >> $P ;;
	image)
		S=
		for s in $SIZES_IMG; do [ $FREE -ge $((s + 1)) ] && S="$S $s"; done
		[ -z "$OLDIMG" ] || say "The Linux image file there now is replaced."
		CONFIRM=
		set -- $S
		menu "2/2  Size of the image file? (1 GB stays free)" "$@"
		printf 'mode=image\nkind=image\nimage=%s\nsize=%s\n' $IMG $o >> $P ;;
	esac
	data_mounted && [ $W != image ] && umount /data 2>/dev/null
	say "$SEP"
	say "Installing: $(label $W)$(get size | sed 's/^\(..*\)$/, \1 GB/')"
	;;
prepare)
	chmod 755 $VP
	MODE=$(get mode)
	mem_start	# the memory log (pmsg: it outlives a panic), until finish, abort or die
	loops_on	# before anything is written: the root's loop devices, here and in finish, need it
	vm_tame		# before anything is written: the dirty pages capped (put back by finish, abort and die)
	case $MODE in
	existing)
		existing
		if [ "$(get nest)" = 1 ]; then
			# the POCO's "linux" without its own GPT: it gets one
			[ "$EX" = "$(get name)" ] && [ "$EXK" = part ] || die "the partition chosen is gone"
			NAME=$EX
			guard "$(part $EX)"
			nest_root "$(part $EX)"
		else
			[ "$EX" = "$(get name)" ] && [ "$EXK" = "$(get kind)" ] || die "the partition chosen is gone"
			NAME=$EX KIND=$EXK
			open_root
			guard "$ODEV"
			# no mount of the partition while the root goes in: ArKT-7's TWRP mounts an existing ext4 "linux" (an
			# earlier VibeOS) at /linux, and would write its old superblock and journal back over the new root
			if [ "$KIND" = part ]; then
				_mm=$(cat /sys/class/block/$(sysname "$ODEV")/dev 2> /dev/null)
				umount_mm "$_mm"
				[ -z "$_mm" ] || ! grep -q "^[0-9]* [0-9]* $_mm " /proc/self/mountinfo ||
					die "the partition $NAME is still mounted in this recovery. Nothing was written"
			fi
		fi
		;;
	new)
		DISK=$(disk_of $BY/userdata)
		unmount_android
		OUT=$($VP $NAMEOPT apply $DISK $(get size) 2> $T-part.err)
		RC=$?
		[ $RC = 3 ] && die "$(cat $T-part.err). The new partition is in the table: restart into recovery, Format data, then install again and choose the existing partition"
		part_45 $RC
		[ $RC = 0 ] || die "partitioning failed ($RC): $(cat $T-part.err)"
		set -- $(echo "$OUT" | tail -n 1)
		[ "${1:-}" = created ] || die "the partition tool said: $OUT"
		RDEV=$(pdev $2); put new 1
		;;
	whole)
		DISK=$(disk_of $BY/userdata)
		unmount_android
		if { [ "$(get full)" = 1 ] || [ -n "$ALONE" ]; } && [ -n "$GPTDOC" ]; then
			# the copy of its partition table auto made goes where a run after a restart finds it again, read back:
			# the POCO's 4 MiB into what becomes "linux" (userdata, or the VibeOS partition in front of it), the Tab
			# S5e's into the last 512 KiB of recovery (its root starts at the first byte of "linux")
			if grep -q ', over userdata$' $T-whole.txt; then GP=$(part $(get name)); else GP=$BY/userdata; fi
			gpt_where "$GP"
			# the Xiaomi Pad 5: boot$NSL's sha from before goes along, so that a second run can take the copy out of
			# its own copy of boot$NSL again and check it (device-install.sh, check)
			GST_X=; [ $DEVICE != nabu ] || GST_X=$(sed -n "s/^boot$NSL /before boot$NSL /p" $T-before.txt 2> /dev/null)
			gpt_stash "$GSP" $GSA || die "cannot keep the copy of the partition table in $GSP. The partition table was not changed"
			if [ "$GSP" = "$GP" ]; then pmsg "prepare: the partition table's copy is 4 MiB into $GP"
			else pmsg "prepare: the partition table's copy is in the last 512 KiB of $GSP (block $GSA)"; fi
		fi
		# the Xiaomi Pad 5: TWRP's map over Android's data (unmounted above) taken down, and TWRP's mount of an earlier
		# "linux" behind it, so that the kernel takes the new table now (BLKPG) and no restart is needed; where that
		# fails, again2 below
		[ $DEVICE != nabu ] || for _dp in userdata linux; do
			[ -e $BY/$_dp ] || continue
			drop_maps $BY/$_dp || pmsg "prepare: something still holds $_dp: $(ls /sys/class/block/$(sysname $BY/$_dp)/holders 2> /dev/null | tr '\n' ' ')$(lastlines $T-dm.err 2> /dev/null)"
		done
		OUT=$($VP $NAMEOPT whole $DISK 2> $T-part.err)
		RC=$?
		[ $RC = 3 ] && { [ "$(get full)" = 1 ] || [ -n "$ALONE" ]; } && [ $DEVICE = nabu ] && again2 "$(cat $T-part.err)"
		[ $RC = 3 ] && [ -n "$AUTO" ] && die "$(cat $T-part.err). userdata is \"linux\" in the table now: restart into recovery and install again"
		# (the system zip alone: no "ERROR" in front of it, as the Xiaomi Pad 5's again2)
		[ $RC = 3 ] && [ -n "$ALONE" ] && { put again 1; pmsg "prepare: stop for the restart: $(cat $T-part.err)"; die "The partition table is written (not an error): \"$PNAME\" now reaches to the end of the storage, but this recovery could not take the new table while it runs. Restart into recovery (Advanced, Reboot to recovery) and install this zip again, then the device's zip. Nothing else was written"; }
		[ $RC = 3 ] && [ "$(get full)" = 1 ] && die "$(cat $T-part.err). \"$PNAME\" reaches to the end of the storage in the table now: restart into recovery and install this zip again"
		[ $RC = 3 ] && die "$(cat $T-part.err). userdata is \"$PNAME\" in the table now: restart into recovery, install again and choose the existing partition"
		part_45 $RC
		[ $RC = 0 ] || die "partitioning failed ($RC): $(cat $T-part.err)"
		set -- $(echo "$OUT" | grep '^whole ')
		[ "${1:-}" = whole ] || die "the partition tool said: $OUT"
		RDEV=$(pdev $2)
		if [ "$(get kind)" = nested ]; then
			# the POCO: the partition (no by-name link in this session) gets its own GPT, the root goes inside it
			i=0; while [ ! -b $RDEV ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
			[ -b $RDEV ] || die "no $RDEV"
			NAME=linux
			guard "$RDEV"
			nest_root "$RDEV"
		fi
		;;
	inplace)
		# the Tab S5e (auto): the root into userdata itself, the partition table not written. Android's data unmounted,
		# then any map or mount over userdata let go of (drop_maps: a recovery's decryption, its /data), so that nothing
		# writes there behind the root; then the copy of the table into the last 512 KiB of recovery, as whole keeps it
		[ "$(get name)" = userdata ] && [ -e $BY/userdata ] || die "the partition chosen is gone"
		unmount_android
		RDEV=$(part userdata)
		guard "$RDEV"
		# (a map that goes by itself just after the unmount, as the test harness's stand-in for /data does: a few seconds)
		_dw=0	# (not _i: drop_maps counts in that)
		until drop_maps "$RDEV"; do
			[ $_dw -lt 5 ] || die "Android's data is still mapped over userdata ($(holders "$RDEV")): restart into recovery and install again. Nothing was written"
			sleep 1; _dw=$((_dw + 1))
		done
		_mm=$(cat /sys/class/block/$(sysname "$RDEV")/dev 2> /dev/null)
		[ -z "$_mm" ] || ! grep -q "^[0-9]* [0-9]* $_mm " /proc/self/mountinfo || die "userdata is still mounted in this recovery. Nothing was written"
		if [ -n "$GPTDOC" ]; then
			gpt_where $BY/userdata
			gpt_stash "$GSP" $GSA || die "cannot keep the copy of the partition table in $GSP. Nothing else was written"
			pmsg "prepare: the partition table's copy is in the last 512 KiB of $GSP (block $GSA)"
		fi
		;;
	image)
		image_room || die "Android's data cannot be mounted, is not ext4 or has no lost+found"
		SIZE=$(get size)
		[ $FREE -ge $((SIZE + 1)) ] || die "Android's data has $FREE GB free; a $SIZE GB image needs $((SIZE + 1))"
		clear_extents
		for f in $OLDIMG; do
			chattr -i $f 2>/dev/null
			rm -f $f || die "cannot remove the earlier $f"
			say "  removed the earlier $f"
		done
		mkdir -p ${IMG%/*} && chmod 700 ${IMG%/*} || die "cannot create ${IMG%/*}"
		RDEV=
		;;
	*) die "nothing chosen" ;;
	esac
	if [ -n "$RDEV" ]; then
		# a new partition: the kernel knows it (BLKPG); ueventd may be slow to make its node
		i=0; while [ ! -b $RDEV ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
		if [ ! -b $RDEV ]; then
			MM=$(cat /sys/class/block/$(basename $RDEV)/dev 2>/dev/null) || die "no /sys/class/block/$(basename $RDEV)"
			mknod $RDEV b ${MM%%:*} ${MM##*:} || die "cannot make $RDEV"
		fi
		guard "$RDEV"
		# a recovery with metadata encryption keeps its map over userdata after /data is unmounted: on Whole device the
		# new partition is userdata's, still under it, and nothing could check or mount the root there. The table is
		# written; after a restart the map is gone (there is no userdata any more) and the existing partition is chosen
		HELD=$(holders "$RDEV")
		[ -z "$HELD" ] || { [ "$(get full)" != 1 ] && [ -z "$ALONE" ]; } || [ $DEVICE != nabu ] || again2 "Android's data is still mapped over $RDEV ($HELD)"
		[ -z "$HELD" ] || [ "$MODE" != inplace ] || die "Android's data is still mapped over $RDEV ($HELD). Nothing was written: restart into recovery and install again"
		[ -z "$HELD" ] || die "Android's data is still mapped over $RDEV ($HELD): recovery keeps that map after /data is unmounted, and the root cannot be checked under it. The partition table is written: restart into recovery$( { [ -n "$AUTO" ] || [ "$(get full)" = 1 ] || [ -n "$ALONE" ]; } && echo ' and install again' || echo ', install again and choose the existing partition')"
		wipe_ends "$RDEV"
		ln -sf $RDEV $T-root || die "cannot link $RDEV"
		put dev "${ODEV:-$RDEV}"; put loop "$LOOP"
	fi
	;;
chunks)
	LOOP=$(get loop)	# the root's (nested: prepare's), for die to let go
	# "chunks COUNT BYTES" in the sums: COUNT parts of BYTES each (the last one the rest), deflated in the package,
	# which is the updater's ZIP (its third argument: /sideload/package.zip in adb sideload); recovery's own unzip
	# (ziptool) streams each one to its place. The package is read once, compressed: a recovery whose adb sideload
	# keeps every byte it has served in memory (the S10e recovery's minadbd, Android 16, 2026-12-07: 4.5 GB served, then out
	# of memory) holds only that
	set -- $(grep '^chunks ' $SUMS)
	[ $# = 3 ] || die "no chunks line in the sums"
	N=$2
	[ -n "$ZIP" ] && [ -f "$ZIP" ] && [ -r "$ZIP" ] || die "cannot read the package itself (${ZIP:-no path})"
	command -v unzip > /dev/null || die "this recovery has no unzip"
	[ "$(unzip -p "$ZIP" vibeos-sums.txt 2>/dev/null | sha256sum | cut -d' ' -f1)" = "$(sha256sum < $SUMS | cut -d' ' -f1)" ] ||
		die "this recovery's unzip cannot read the package"
	case $(get kind) in
	image)
		# a file in Android's data (encrypted): through its page cache, dropped after each part
		rm -f $IMG && fallocate -l $RB $IMG || die "cannot make $IMG ($RB bytes)"
		WDEV=$IMG WBASE=0 OFL= ;;
	part) WDEV=$(readlink $T-root) WBASE=0; dio "$WDEV"; OFL=$DIO ;;
	nested)
		# the root inside the partition's own GPT: at its place in the partition, not through the root's loop device
		# (that would write through the partition's page cache again)
		WDEV=$(get dev)
		[ -b "$WDEV" ] || die "no partition for the root"
		set -- $(nested "$WDEV")
		[ $# = 3 ] || die "no root inside $WDEV"
		WBASE=$(expr $2 \* $1); dio "$WDEV"; OFL=$DIO ;;
	*) die "no root to write to" ;;
	esac
	[ -b "$WDEV" ] || [ -f "$WDEV" ] || die "no device for the root (${WDEV:-none})"
	put wdev "$WDEV"; put wbase $WBASE; put ofl "$OFL"
	# a partition: O_DIRECT; without it (dio: the POCO's recovery) cached, and its cache dropped before each read back
	if [ -n "$OFL" ]; then WHOW=O_DIRECT; elif [ -b "$WDEV" ]; then WHOW="cached: this recovery's dd has no O_DIRECT"; else WHOW=cached; fi
	pmsg "write path: $N parts unzipped from $ZIP to $WDEV at $WBASE (written $WHOW)"
	;;
write)
	LOOP=$(get loop)	# (as in chunks)
	# part PART: rootfs.img.PART, unzipped from the package straight to its place
	set -- $(grep '^chunks ' $SUMS)
	[ $# = 3 ] || die "no chunks line in the sums"
	CB=$3
	set -- $(grep "^rootfs\.img\.$PART " $SUMS)
	[ $# = 3 ] || die "no sum for part $((PART + 1))"
	LEN=$2 SHA=$3
	WDEV=$(get wdev) WBASE=$(get wbase) OFL=$(get ofl)
	[ -n "$WDEV" ] && [ -n "$WBASE" ] || die "no write path for the parts"
	OFF=$(expr $WBASE + $PART \* $CB)
	pmsg "part $((PART + 1)) start: $LEN bytes to $WDEV at $OFF"
	S0=$(date +%s)
	# ibs and obs apart: dd gathers the pipe's short reads into whole 1 MiB writes (O_DIRECT takes whole 4 KiB
	# blocks only; every part is that); fsync: out of the storage's write cache too (devsync). unzip checks the
	# part's CRC; its status, and the bytes dd wrote, are checked after
	rm -f $T-unzip.rc
	{ unzip -p "$ZIP" rootfs.img.$PART 2> $T-unzip.err; echo $? > $T-unzip.rc; } |
		dd of="$WDEV" ibs=1048576 obs=1048576 oflag=seek_bytes$OFL seek=$OFF conv=notrunc,fsync 2> $T-dd.err ||
		die "cannot write part $((PART + 1)) of the system: $(lastlines $T-dd.err)"
	[ "$(cat $T-unzip.rc 2>/dev/null)" = 0 ] || die "cannot read part $((PART + 1)) from the package: $(lastlines $T-unzip.err)"
	[ "$(sed -n 's/^\([0-9][0-9]*\) bytes .*/\1/p' $T-dd.err | tail -n 1)" = "$LEN" ] ||
		die "part $((PART + 1)): $LEN bytes expected, dd says: $(lastlines $T-dd.err)"
	S1=$(date +%s)
	pmsg "part $((PART + 1)) written in $((S1 - S0)) s; reading it back"
	# written through the page cache (no O_DIRECT; fsync wrote it out): the device's pages dropped, read from the storage
	[ -n "$OFL" ] || [ ! -b "$WDEV" ] || blockdev --flushbufs "$WDEV" 2>/dev/null
	[ "$(dd if="$WDEV" bs=1048576 iflag=skip_bytes,count_bytes$OFL skip=$OFF count=$LEN 2>/dev/null | sha256sum | cut -d' ' -f1)" = "$SHA" ] ||
		die "part $((PART + 1)) of the system was not written correctly"
	put checked$PART 1
	pmsg "part $((PART + 1)) end: read back right in $(($(date +%s) - S1)) s"
	;;
flush)
	# after part PART (updater-script; its status ignored): the root's device written out and its pages dropped, and
	# every clean cache (where the package is read through its page cache: its pages too)
	vm_drop "part $(( ${PART:-0} + 1 ))" $(get wdev) $(readlink $T-root 2>/dev/null)
	;;
abort)
	# the install stops after this (die does the same): SELinux, the vm settings and the memory log as they were
	LOOP=$(get loop); close_root
	mem_stop
	vm_restore
	loops_off
	;;
finish)
	KIND=$(get kind) NAME=$(get name) MODE=$(get mode)
	sync
	case $KIND in
	image)
		[ -s $IMG ] || die "rootfs.img was not written"
		[ "$(head -c $RB $IMG | sha256sum | cut -d' ' -f1)" = "$(grep '^rootfs ' $SUMS | cut -d' ' -f3)" ] ||
			die "rootfs.img was not written correctly"
		B=$(gbytes $(get size))
		fallocate -l $B $IMG || die "cannot grow rootfs.img to $(get size) GB"
		sync
		IMGF=$IMG; open_root ;;
	*)
		RDEV=$(readlink $T-root); LOOP=$(get loop)
		[ -b "$RDEV" ] || die "no root device"
		# every part read back from the device right after it was written (write): together the whole root
		set -- $(grep '^chunks ' $SUMS)
		[ $# = 3 ] || die "no chunks line in the sums"
		i=0
		while [ $i -lt $2 ]; do [ "$(get checked$i)" = 1 ] || die "part $((i + 1)) of the system was not written"; i=$((i + 1)); done
		# the root's own device lets go of what it held from before the writes (the POCO's: a loop device over the
		# partition, written past it)
		blockdev --flushbufs $RDEV 2>/dev/null ;;
	esac
	vm_drop "the writes" $RDEV	# clean caches dropped before e2fsck
	say "  checking the file system"
	fsck_root $RDEV
	grow $RDEV 65536
	vm_drop "the resize" $RDEV $(get wdev)	# nothing of the root left in a cache: the files below come from the device
	mkdir -p $ROOT
	# noinit_itable: no lazy zeroing of inode tables not zeroed yet (the block groups the grow adds). Through a loop device
	# over the image file it would punch holes into the file (the loop driver turns write-zeroes into
	# FALLOC_FL_PUNCH_HOLE), and a hole has no blocks for the Tab S5e's dm-linear map; the first boot zeroes them
	mount -t ext4 -o noatime,noinit_itable $RDEV $ROOT || die "cannot mount the root file system"
	fail() { cd /; umount -D $ROOT; close_root; die "$@"; }
	[ -s $ROOT/etc/vibeos/system-image ] || fail "this is not a VibeOS system image"
	# files of the image read back from the mounted root, past every cache: a few an S20 FE had lost (zeros, at
	# 4 GiB, 2026-12-06) and one near each end of every part ("file SHA256 PATH" in the sums, from the image)
	grep '^file ' $SUMS > $T-files
	nf=0
	while read -r _ fs fp; do
		[ -f "$ROOT$fp" ] || fail "$fp is missing from the system written"
		[ "$(sha256sum < "$ROOT$fp" | cut -d' ' -f1)" = "$fs" ] && { nf=$((nf + 1)); continue; }
		[ "$(tr -d '\000' < "$ROOT$fp" | wc -c)" != 0 ] || fail "$fp in the system written is all zeros: its blocks never reached the storage"
		fail "$fp in the system written is not the image's"
	done < $T-files
	[ $nf -gt 0 ] || fail "the zip names no files to check"
	pmsg "finish: $nf files of the image read back right from the root"
	# the marker: where the root is, for the device's zip (part 2) and for whoever starts it. The first six lines as
	# every install since 0.1.3 has them; then the partition's number and disk (part, nested: the partition named
	# NAME; image: none), the root file system's ext4 label (gts4lv_root for inplace, which it gets last, below) and UUID
	PDEV=$(get dev); [ -n "$PDEV" ] || PDEV=$RDEV
	PNUM= PDISK=
	if [ $KIND != image ]; then
		PNUM=$(cat /sys/class/block/$(sysname "$PDEV")/partition 2> /dev/null)
		PDISK=$(basename "$(disk_of "$PDEV")")
	fi
	FSUUID=$(od -An -tx1 -j 1128 -N 16 $RDEV 2> /dev/null | tr -d ' \n' | sed 's/^\(........\)\(....\)\(....\)\(....\)\(............\)$/\1-\2-\3-\4-\5/')
	FSLABEL=$(dd if=$RDEV bs=1 skip=1144 count=16 2> /dev/null | tr -d '\000')
	[ "$MODE" != inplace ] || FSLABEL=gts4lv_root
	{ echo "kind=$KIND"; echo "name=$NAME"; echo "mode=$MODE"; echo "size=$(get size)"
	  echo "image=$( [ $KIND = image ] && echo $IMG)"; echo "device=$DEVICE"
	  echo "partnum=$PNUM"; echo "disk=$PDISK"; echo "label=$FSLABEL"; echo "uuid=$FSUUID"; } > $ROOT/etc/vibeos/installed-to ||
		fail "cannot write /etc/vibeos/installed-to"
	put partnum "$PNUM"; put disk "$PDISK"; put label "$FSLABEL"; put uuid "$FSUUID"
	case $KIND in
	image)  WHERE="the image file $IMG in Android's data" ;;
	nested) WHERE="the root inside partition '$NAME' (number $PNUM on $PDISK)" ;;
	*)      WHERE="partition '$NAME' (number $PNUM on $PDISK)" ;;
	esac
	WHERE="$WHERE, ext4 label $FSLABEL, UUID $FSUUID"
	put where "$WHERE"
	# the system zip alone: the partition table from before VibeOS (auto: gpt_save, or the earlier root's copy) into the
	# root, for the way back (read back from the storage below, after the root is unmounted)
	GI=$ROOT/var/lib/vibeos/install
	if [ -n "$ALONE" ] && gpt_check; then
		mkdir -p $GI && cp $GPTB.bin $GI/gpt-before.bin && cp $GPTB.txt $GI/gpt-before.txt &&
			chmod 644 $GI/gpt-before.bin $GI/gpt-before.txt || fail "cannot write /var/lib/vibeos/install/gpt-before.*"
		put gptroot 1
		pmsg "finish: the partition table from before VibeOS into the root: $(grep -E '^(bytes|sha256) ' $GPTB.txt | tr '\n' ' ')"
	fi
	if [ "$MODE" = inplace ]; then
		# the Tab S5e: the root mounted by the label its initramfs finds it by, which it gets below
		sed -i 's|^LABEL=vibeos\([[:space:]][[:space:]]*/[[:space:]]\)|LABEL=gts4lv_root\1|' $ROOT/etc/fstab &&
			grep -q '^LABEL=gts4lv_root[[:space:]][[:space:]]*/[[:space:]]' $ROOT/etc/fstab && ! grep -q '^LABEL=vibeos[[:space:]]' $ROOT/etc/fstab ||
			fail "cannot point /etc/fstab at the label gts4lv_root"
		pmsg "finish: /etc/fstab mounts / by LABEL=gts4lv_root"
	fi
	sync
	umount -D $ROOT || die "cannot unmount the root file system"
	fsck_root $RDEV
	if [ "$MODE" = inplace ]; then
		# last: the label that makes the Tab S5e's initramfs boot userdata (until here a stopped install leaves it in the
		# initramfs, never in a root without its fstab), read back from the storage
		tune2fs -L gts4lv_root $RDEV > $T-label.log 2>&1 || die "cannot label the root gts4lv_root: $(lastlines $T-label.log)"
		blockdev --flushbufs $RDEV 2>/dev/null
		[ "$(dd if=$RDEV bs=1 skip=1144 count=16 2>/dev/null | tr -d '\000')" = gts4lv_root ] || die "the root's label did not change to gts4lv_root"
		pmsg "finish: the root in userdata labelled gts4lv_root"
	fi
	devsync $RDEV $(get wdev)
	# the system zip alone: the marker and the table's copy read back from the storage, the root's pages dropped first
	if [ -n "$ALONE" ]; then
		vm_drop "the finish" $RDEV $(get wdev)
		mount -t ext4 -o ro,noatime $RDEV $ROOT || die "cannot mount the root file system to check it"
		grep -qx "uuid=$FSUUID" $ROOT/etc/vibeos/installed-to && grep -qx "name=$NAME" $ROOT/etc/vibeos/installed-to ||
			{ umount -D $ROOT; die "/etc/vibeos/installed-to did not reach the storage"; }
		[ "$(get gptroot)" != 1 ] || { cmp -s $GPTB.bin $ROOT/var/lib/vibeos/install/gpt-before.bin && cmp -s $GPTB.txt $ROOT/var/lib/vibeos/install/gpt-before.txt; } ||
			{ umount -D $ROOT; die "the partition table's copy did not reach the storage"; }
		umount -D $ROOT || die "cannot unmount the root file system"
		pmsg "finish: the marker$( [ "$(get gptroot)" != 1 ] || echo ' and the partition table from before') read back from the root"
	fi
	close_root
	if [ $KIND = image ]; then
		sync
		# pinned: Android may not move or delete it (the Tab S5e boots it by its extents)
		chattr +i $IMG || die "chattr +i $IMG failed"
		umount /data 2>/dev/null
	fi
	if [ "$(get new)" = 1 ]; then
		say "  formatting Android's data"
		U=$BY/userdata
		if [ "$(od -An -tx1 -j 1024 -N 4 $U | tr -d ' \n')" = 1020f5f2 ]; then
			CF=
			[ "$(getprop external_storage.casefold.enabled)" = 1 ] && CF="-O casefold -C utf8"
			/system/bin/make_f2fs -f -g android -O project_quota,extra_attr $CF -O compression -O extra_attr \
				$U > $T-f2fs.log 2>&1 || die "cannot format userdata: $(lastlines $T-f2fs.log)"
		else
			/system/bin/mke2fs -F -t ext4 -b 4096 $U > $T-ext4.log 2>&1 || die "cannot format userdata: $(lastlines $T-ext4.log)"
		fi
		for m in metadata omr; do
			[ -e $BY/$m ] || continue
			/system/bin/mke2fs -F -t ext4 -b 4096 $BY/$m > $T-meta.log 2>&1 || die "cannot format $m: $(lastlines $T-meta.log)"
			break
		done
	fi
	mem_stop
	vm_restore
	loops_off
	put done 1
	say "  the system is in: $WHERE"
	[ "$(get gptroot)" != 1 ] || say "  the partition table from before VibeOS: /var/lib/vibeos/install/gpt-before.bin in it"
	;;
*) die "usage: install.sh choose|auto|prepare|chunks|write N|flush N|finish|abort" ;;
esac
exit 0
