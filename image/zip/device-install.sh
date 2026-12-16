#!/system/bin/sh
# install.sh find|install|boot: a VibeOS device zip, run by updater-script in LineageOS recovery after the VibeOS
# system zip (the same session, or any later one: then it updates the device layer of the system installed).
# In a one-zip install (vibeos-VERSION-DEVICE.zip, 0.1.8: the system and this device's layer in one zip; the system
# part's auto leaves full=1 in /tmp/vibeos.prop) the same steps follow the system part, and check runs first.
#
#   check    (one-zip install, before its system part writes anything) the phone has a boot partition, not one
#            of those never written (guard), with room for the boot piece (U-Boot, or the S20 FE's boot image);
#            nothing written
#   find     where the system zip put the root (this session's /tmp/vibeos.prop, else a partition named linux or
#            vibeos, else the image file), and that this device boots that kind of root
#   (updater-script then unpacks payload.tar and the debs to /tmp)
#   install  the root checked (e2fsck), grown by what goes in, mounted; payload.tar unpacked into it (the device
#            package's files and the firmware packages': kernel modules, firmware, units, settings), the debs into
#            /var/lib/vibeos/device/debs for the first boot (vibeos-device-setup installs them, then restarts once),
#            each read back against the zip's sums; unmounted and checked again
#   (updater-script then unpacks the boot pieces to /tmp)
#   boot     the device's boot pieces, each read back (see the device's part below)
#   bcb      (the POCO's one-zip, its last step, right before it restarts the phone) misc's bootloader message
#            cleared, so that the restart starts VibeOS and not the recovery again (see below)
#
# Writes nothing to efs, sec_efs, cpefs, radio, modem or persist, and prints no IMEI, serial, MAC or BD address.
ACTION=${1:-}
. /tmp/vibeos-lib.sh
set -u
DEV=@DEV@
SUMS=$T-dsums.txt
ROOT=$T-mnt
# the Galaxy S10e's zip is the S10 and S10+'s too (one U-Boot, three devicetrees): UBN names the boot image of this
# phone, uboot (the S10e's) or uboot-beyond1lte, uboot-beyond2lte (the same U-Boot in that phone's own boot image
# header), both its file in /tmp ($T-UBN.img) and its sum in the zip's sums
UBN=uboot
case $DEV in
s10e) KINDS=part		# U-Boot boots the partition named linux
      MODEL=$(getprop ro.product.device); [ -n "$MODEL" ] || MODEL=$(getprop ro.build.product)
      case $MODEL in beyond1lte|beyond1) UBN=uboot-beyond1lte ;; beyond2lte|beyond2) UBN=uboot-beyond2lte ;; esac ;;
poco) KINDS=nested; DIO_CACHED=1 ;;	# U-Boot (in BOOT) boots the GPT inside the partition named linux. LineageOS 22.2's recovery: dio
s5e)  KINDS=image; DIO_CACHED=1	# LineageOS 22.2's recovery: dio. The initramfs maps the image file in Android's data by
      [ "$(get full)" != 1 ] || KINDS=part ;;	# its extents, or boots the partition named linux, or userdata labelled
      # gts4lv_root (the whole tablet, the one-zip install: userdata itself since r4, its eMMC kept r3's renames out)
s20)  KINDS=part ;;		# the initramfs (in the kernel U-Boot starts from BOOT) boots the partition named vibeos
# the Xiaomi Pad 5 (a one-zip install only): ABL starts the active slot's boot, boot$NSL (VibeOS's kernel), whose
# initramfs boots the partition named linux; dtbo$NSL is cleared (an Android DTBO there stops VibeOS's start). Never
# written besides the per-unit ones: persistbak, the other slot's boot and dtbo, vendor_boot, vbmeta, super
nabu) KINDS=part; DIO_CACHED=1
      NEVER="$NEVER persistbak boot$NOT dtbo$NOT vendor_boot_a vendor_boot_b vbmeta_a vbmeta_b vbmeta_system_a vbmeta_system_b super" ;;
esac
# the power-on logo (s10e-logo: up_param's logo.jpg and the two unlocked-bootloader warnings from boot-logo/, every
# other picture kept; never a reason to fail): the S10e's and the S20's
put_logo() {
	chmod 755 $T-logo
	[ -b $BY/up_param ] || return 0
	OUT=$($T-logo apply $BY/up_param $T-boot-logo 2> $T-logo.err)
	case $?:$OUT in
	0:same) say "  the power-on logo is in place already" ;;
	0:written*) say "  the power-on logo written" ;;
	1:*) say "  power-on logo left as it was: $(cat $T-logo.err)" ;;
	*) say "  WARNING: the power-on logo did not write: $(cat $T-logo.err)" ;;
	esac
	devsync $BY/up_param
}

# the Tab S5e's root, an image file in Android's data, is opened the way its initramfs opens it: dm-linear over the
# file's extents on userdata, never through Android's file system (Linux writes to those blocks directly, and the
# file system still calls the ones fallocate gave it unwritten: read through it they are zeros). The map holds
# userdata: while it exists /data cannot be mounted in this recovery session (this zip again, the system zip's image
# choice, recovery itself), so close_image_raw removes it at the end and on every way out
DMN=
close_image_raw() {
	[ -n "$DMN" ] || return 0
	cd /
	$T-dmlinear -r $DMN 2> $T-dmr.err || return 1
	DMN=; rm -f $T-dm
}
open_image_raw() {
	mount_data || die "cannot mount Android's data"
	[ -s "$IMGF" ] || die "no $IMGF"
	lsattr "$IMGF" 2>/dev/null | cut -d' ' -f1 | grep -q i || die "$IMGF is not pinned (chattr +i): install the VibeOS system zip again"
	chmod 755 $T-extents $T-dmlinear
	B=$(stat -c %s "$IMGF")
	$T-extents "$IMGF" $B > $T-extents.txt 2> $T-extents.err || die "extents: $(cat $T-extents.err)"
	[ $(stat -c %s $T-extents.txt) -lt 524288 ] || die "$(($(wc -l < $T-extents.txt) - 2)) extents do not fit in 512 KiB"
	sed '1d;/^END$/d' $T-extents.txt > $T-extents.map
	sync
	umount /data 2>/dev/null; umount /data 2>/dev/null
	! data_mounted || die "Android's data is still mounted"
	MM=$($T-dmlinear vibeos$$ "$(readlink -f $BY/userdata)" $T-extents.map 2> $T-dm.err) || die "dmlinear: $(cat $T-dm.err)"
	DMN=vibeos$$
	trap close_image_raw EXIT
	rm -f $T-dm; mknod $T-dm b ${MM%%:*} ${MM##*:} || die "cannot make the root's device node"
	RDEV=$T-dm
}

case "$ACTION" in
check)
	[ -n "$BY" ] || die "no partitions by name"
	BN=boot
	if [ $DEV = nabu ]; then
		case $NSL in _a|_b) ;; *) die "this recovery does not say which slot it runs in (ro.boot.slot_suffix). Nothing was changed" ;; esac
		BN=boot$NSL
	fi
	b=$(part $BN) || die "no $BN partition. Nothing was changed"
	guard $b
	case $DEV in s10e) BP=$UBN ;; s5e) BP=uboot ;; s20|poco) BP=boot ;; nabu) BP=boot_b ;; *) die "no one-zip install for $DEV" ;; esac
	# this recovery's dd with O_DIRECT (dio_check): one 4 KiB read of BOOT. Without it the S10e and the S20 FE stop
	# here (they need LineageOS 23's recovery or newer); the POCO and the Tab S5e, whose own recoveries are
	# LineageOS 22.2's, and the Xiaomi Pad 5 (22.1's) write cached
	dio_check $b || :
	if [ $DEV = poco ]; then
		# The POCO's U-Boot sits in LineageOS 22.2 20261102's boot image, whose DTB ABL overlays with the dtbo
		# partition, under vbmeta: a one-zip install writes neither (they stay LineageOS's), so they must already be
		# that build's. Read only
		for p in dtbo vbmeta; do	# (pb: b stays the boot partition, whose size is checked below)
			pb=$(part $p) || die "no $p partition. Nothing was changed"
			set -- $(grep "^$p " $SUMS)
			[ $# = 3 ] || die "no sum for $p"
			[ $(($(blocks4k $pb) * 4096)) -ge $2 ] && [ "$(head -c $2 $pb | sha256sum | cut -d' ' -f1)" = "$3" ] ||
				die "the $p partition is not LineageOS 22.2-20261102's, which VibeOS's boot loader needs. First flash that LineageOS build's dtbo.img, vbmeta.img and recovery with fastboot, as INSTALL-poco.txt says under LINEAGEOS 22.2-20261102 FIRST. Nothing was changed"
		done
		say "  dtbo and vbmeta are LineageOS 22.2-20261102's, as VibeOS's boot loader needs"
	fi
	if [ $DEV = s5e ]; then
		# the Tab S5e's recovery partition takes recovery.img (U-Boot, LineageOS's recovery, Linux) and, in its last
		# 512 KiB, the copy of the partition table
		r=$(part recovery) || die "no recovery partition. Nothing was changed"
		guard $r
		RB=$(grep '^recovery ' $SUMS | cut -d' ' -f2)
		[ -n "$RB" ] && [ $((RB % 4096)) = 0 ] || die "no sum for recovery"
		[ $((RB / 4096)) -le $(gpt_tail_at $r) ] || die "the recovery partition ($(blocks4k $r) blocks) has no room for the zip's recovery image ($RB bytes) and 512 KiB. Nothing was changed"
		[ -b $BY/misc ] || die "no misc partition. Nothing was changed"
	fi
	if [ $DEV = nabu ]; then
		# The Xiaomi Pad 5: this zip writes the boot and dtbo of the slot its recovery runs in (TWRP from fastboot
		# boot: the active one, which ABL starts next) and changes no slot. Android's data, which it takes, must hold
		# no virtual A/B snapshot of Android's system (an update not merged yet: /metadata/ota/snapshots). Read only
		[ -z "$(ls -A /metadata/ota/snapshots 2>/dev/null)" ] || die "Android has an update that is not merged yet (/metadata/ota/snapshots): start Android once and let it finish, then install again. Nothing was changed"
		say "  the active slot: ${NSL#_} (VibeOS's kernel goes to boot$NSL); no Android update waiting to merge"
	fi
	IB=$(grep "^$BP " $SUMS | cut -d' ' -f2)
	[ -n "$IB" ] && [ $((IB % 4096)) = 0 ] || die "no sum for $BP"
	[ $(($(blocks4k $b) * 4096)) -ge $IB ] || die "the boot partition is smaller than the zip's $BP image ($IB bytes). Nothing was changed"
	# the Xiaomi Pad 5's boot$NSL takes the copy of the partition table in its last 512 KiB too
	[ $DEV != nabu ] || [ $((IB / 4096)) -le $(gpt_tail_at $b) ] || die "$BN ($(blocks4k $b) blocks) has no room for the boot image ($IB bytes) and 512 KiB. Nothing was changed"
	case $DEV in poco|nabu) ;; *) [ -b $BY/up_param ] || say "  (no up_param: the power-on logo will stay as it is)" ;; esac
	say "  the boot partition has room for VibeOS's boot loader"
	if [ $DEV = nabu ]; then
		# boot$NSL and dtbo$NSL as they are (Android's kernel and DTBO, each ending in its AVB footer), whole, for the
		# way back: into RAM here, before prepare puts the copy of the partition table into boot$NSL's last 512 KiB;
		# install copies them into the system (/var/lib/vibeos/install/). Not when boot$NSL holds a VibeOS kernel
		# already (a boot image of header version 0; Android's on this tablet are 3 or 4). Read only
		rm -f $T-before-boot.img $T-before-dtbo.img $T-before.txt
		if [ "$(dd if=$b bs=8 count=1 2>/dev/null)" = "ANDROID!" ] && [ "$(u32 $b 40)" = 0 ]; then
			say "  boot$NSL holds a VibeOS kernel already: no Android boot image there to keep"
		else
			d=$(part dtbo$NSL) || die "no dtbo$NSL partition. Nothing was changed"
			dd if=$b of=$T-before-boot.img bs=1048576 2>/dev/null && dd if=$d of=$T-before-dtbo.img bs=1048576 2>/dev/null &&
				[ "$(stat -c %s $T-before-boot.img)" = $(($(blocks4k $b) * 4096)) ] && [ "$(stat -c %s $T-before-dtbo.img)" = $(($(blocks4k $d) * 4096)) ] ||
				die "cannot keep a copy of boot$NSL and dtbo$NSL in this recovery's /tmp. Nothing was changed"
			# a second run (after Step 1 of 2's restart) finds the first run's copy of the partition table over 9
			# blocks of boot$NSL's last 512 KiB, and with it the first run's sha of boot$NSL as it was: zeros back
			# over those blocks of the copy, kept only when that gives boot$NSL as it was (else the ROM's boot.img)
			ta=$(gpt_tail_at $b) BW=
			if [ "$(dd if=$b bs=4096 skip=$ta count=1 2>/dev/null | head -n 1)" = "VIBEOS-GPT-BEFORE 1" ]; then
				dd if=$b bs=4096 skip=$ta count=1 2>/dev/null | tr -d '\000' > $T-bst
				BW=$(sed -n "s/^before boot$NSL [0-9]* //p" $T-bst) gb=$(sed -n 's/^bytes //p' $T-bst)
				[ -n "$gb" ] && dd if=/dev/zero of=$T-before-boot.img bs=4096 seek=$ta count=$((1 + (gb + 4095) / 4096)) conv=notrunc 2>/dev/null &&
					[ -n "$BW" ] && [ "$(sha256sum < $T-before-boot.img | cut -d' ' -f1)" = "$BW" ] || { rm -f $T-before-boot.img; BW=no; }
			fi
			{
				echo "# boot$NSL and dtbo$NSL of this tablet before VibeOS's install ($(date -u +%Y-%m-%d)), whole. To put them back:"
				echo "# in fastboot, fastboot flash boot$NSL boot$NSL-before.img and fastboot flash dtbo$NSL dtbo$NSL-before.img"
				echo "# (INSTALL-nabu.txt, GOING BACK)"
				case $BW in
				'') ;;
				no) echo "# NO copy of boot$NSL: the first run's copy of the partition table is in 36 KiB at the start of its last"
					echo "# 512 KiB (its AVB footer, in the last 64 bytes, is untouched), and boot$NSL as it was could not be made"
					echo "# again. For the way back, flash your Android's own boot.img (the one its install guide flashes) to boot$NSL" ;;
				*) echo "# (a second run: the first run's copy of the partition table was taken out of boot$NSL's copy again;"
					echo "# it is boot$NSL as it was, the sha256 the first run recorded)" ;;
				esac
				echo "slot ${NSL#_}"
				[ ! -f $T-before-boot.img ] || echo "boot$NSL $(stat -c %s $T-before-boot.img) $(sha256sum < $T-before-boot.img | cut -d' ' -f1)"
				echo "dtbo$NSL $(stat -c %s $T-before-dtbo.img) $(sha256sum < $T-before-dtbo.img | cut -d' ' -f1)"
			} > $T-before.txt
			pmsg "check: kept boot$NSL and dtbo$NSL: $(grep -E '^(boot|dtbo)' $T-before.txt | cut -c1-40 | tr '\n' ' ')"
			say "  boot$NSL and dtbo$NSL as they are now: kept, for the way back"
		fi
	fi
	;;
find)
	[ -n "$BY" ] || die "no partitions by name"
	# "ready" is only this run's (updater-script reads it: the S20's first run below)
	[ ! -f $P ] || { grep -v '^ready=' $P > $T-prop.new; cat $T-prop.new > $P; rm -f $T-prop.new; }
	find_root
	if [ -z "$KIND" ] && [ $DEV = s20 ]; then
		# The S20 FE's first run, before the system zip: the phone checked (userdata, a BOOT that holds the boot
		# image, up_param) and nothing written to it; S20READY lets the system zip offer the whole phone (see
		# system-install.sh), and the second run of this zip, after the system zip, installs
		[ -e $BY/userdata ] || die "no VibeOS system and no userdata: nothing this zip can install onto"
		b=$(part boot) || die "no boot partition"
		IB=$(grep '^boot ' $SUMS | cut -d' ' -f2)
		[ -n "$IB" ] && [ $(($(blocks4k $b) * 4096)) -ge $IB ] || die "the boot partition is smaller than the boot image"
		[ -b $BY/up_param ] || say "  (no up_param: the power-on logo will stay as it is)"
		echo device=s20 > /tmp/vibeos-ready-s20 || die "cannot write /tmp/vibeos-ready-s20"
		say "  this phone can take VibeOS; nothing was changed"
		put ready "Now: Apply update, the VibeOS system zip (Whole device: it ERASES Android data), then this zip again."
		exit 0
	fi
	[ -n "$KIND" ] || die "no VibeOS system on this device: install the VibeOS system zip first"
	what() { case $1 in image) echo "an image file" ;; nested) echo "the root inside a partition's own GPT" ;; *) echo "a partition" ;; esac; }
	[ "$KIND" = "$KINDS" ] || die "the system is in $(what $KIND) ($NAME$IMGF); this device boots only $(what $KINDS): install the VibeOS system zip again and choose that. Nothing was changed"
	[ $DEV != s10e ] || [ "$NAME" = linux ] || die "the system is in '$NAME'; the S10e boots only the partition named linux"
	[ $DEV != s20 ] || [ "$NAME" = vibeos ] || die "the system is in '$NAME'; the S20 FE boots only the partition named vibeos"
	[ $DEV != poco ] || [ "$NAME" = linux ] || die "the system is in '$NAME'; the POCO X3 NFC boots only the partition named linux"
	[ $DEV != s5e ] || [ $KIND != part ] || [ "$NAME" = linux ] || [ "$NAME" = userdata ] || die "the system is in '$NAME'; the Tab S5e boots only the partition named linux, or userdata labelled gts4lv_root"
	if [ $DEV = s5e ] && [ $KIND = part ] && [ "$NAME" = userdata ]; then
		# the system part's inplace labelled it last: without that label the initramfs would not start it
		_ud=${DEVP:-$(part userdata)}
		blockdev --flushbufs "$_ud" 2>/dev/null
		[ "$(dd if="$_ud" bs=1 skip=1144 count=16 2>/dev/null | tr -d '\000')" = gts4lv_root ] ||
			die "the system in userdata is not labelled gts4lv_root, which the Tab S5e starts: install the VibeOS zip again"
	fi
	[ $DEV != nabu ] || [ "$NAME" = linux ] || die "the system is in '$NAME'; the Xiaomi Pad 5 boots only the partition named linux"
	put kind $KIND; put name "$NAME"; put image "$IMGF"; put dev "$DEVP"
	say "  the system: $(case $KIND in image) echo "$IMGF" ;; nested) echo "the root inside '$NAME'" ;; *) echo "partition '$NAME'" ;; esac)"
	;;
install)
	KIND=$(get kind) NAME=$(get name) IMGF=$(get image) DEVP=$(get dev)
	[ -s $T-payload.tar ] || die "payload.tar was not unpacked"
	check $T-payload.tar payload $SUMS
	# nested: the root is a loop device over its place in the partition (loops_on: see vibeos-lib.sh)
	[ $KIND != nested ] || loops_on
	if [ $KIND = image ]; then open_image_raw; else open_root; fi
	[ $KIND = image ] || guard "$ODEV"
	say "  checking the system"
	fsck_root $RDEV
	# room for the payload and the debs, and 256 MiB (the first boot grows it to the whole partition or file)
	K=0; for k in $(du -sk $T-payload.tar $T-debs $(ls $T-before-*.img 2>/dev/null) | cut -f1); do K=$((K + k)); done
	grow $RDEV $((K / 4 + 65536))
	mkdir -p $ROOT
	# noinit_itable: as in the system zip (no lazy inode-table zeroing while it is mounted here)
	mount -t ext4 -o noatime,noinit_itable $RDEV $ROOT || die "cannot mount the system"
	# -D: toybox umount would otherwise send LOOP_CLR_FD to the device
	fail() { cd /; umount -D $ROOT; close_root; die "$@"; }
	[ -s $ROOT/etc/vibeos/system-image ] || fail "this is not a VibeOS system"
	say "  kernel modules, firmware, device settings"
	unpack $T-payload.tar $ROOT || fail "cannot unpack the device files"
	D=$ROOT/var/lib/vibeos/device
	rm -rf $D/debs
	mkdir -p $D/debs || fail "cannot create /var/lib/vibeos/device"
	rm -f $D/result
	cp $T-debs/*.deb $D/debs/ || fail "cannot copy the device packages"
	sync
	n=0
	for f in $(grep '^deb ' $SUMS | cut -d' ' -f2); do
		[ "$(sha256sum < $D/debs/$f | cut -d' ' -f1)" = "$(grep "^deb $f " $SUMS | cut -d' ' -f3)" ] ||
			fail "$f was not copied correctly"
		n=$((n + 1))
	done
	[ $n = $(ls $D/debs | wc -l) ] || fail "the packages copied are not the zip's ($n in its sums)"
	echo "device=$DEV" > $ROOT/etc/vibeos/device || fail "cannot write /etc/vibeos/device"
	# the POCO, the Tab S5e, the Xiaomi Pad 5: the partition table from before VibeOS (system part's auto), for the way back
	GI=$ROOT/var/lib/vibeos/install
	GK=; case $DEV in poco|nabu) GK=1 ;; s5e) [ "$(get full)" != 1 ] || GK=1 ;; esac
	if [ -n "$GK" ] && gpt_check; then
		mkdir -p $GI && cp $GPTB.bin $GI/gpt-before.bin && cp $GPTB.txt $GI/gpt-before.txt &&
			chmod 644 $GI/gpt-before.bin $GI/gpt-before.txt || fail "cannot write /var/lib/vibeos/install/gpt-before.*"
		say "  the partition table from before VibeOS: /var/lib/vibeos/install/gpt-before.bin"
	fi
	# the Xiaomi Pad 5: boot$NSL and dtbo$NSL from before (check), read back
	if [ $DEV = nabu ] && [ -s $T-before.txt ]; then
		mkdir -p $GI && cp $T-before.txt $GI/boot-dtbo-before.txt && chmod 644 $GI/boot-dtbo-before.txt ||
			fail "cannot write /var/lib/vibeos/install/boot-dtbo-before.txt"
		for f in boot dtbo; do
			[ ! -f $T-before-$f.img ] || { cp $T-before-$f.img $GI/$f$NSL-before.img && chmod 644 $GI/$f$NSL-before.img; } ||
				fail "cannot write /var/lib/vibeos/install/$f$NSL-before.img"
		done
		sync; echo 3 > /proc/sys/vm/drop_caches
		for f in boot dtbo; do
			[ -f $T-before-$f.img ] || continue
			[ "$(sha256sum < $GI/$f$NSL-before.img | cut -d' ' -f1)" = "$(sed -n "s/^$f$NSL [0-9]* //p" $T-before.txt)" ] ||
				fail "/var/lib/vibeos/install/$f$NSL-before.img was not copied correctly"
		done
		say "  boot$NSL and dtbo$NSL from before VibeOS: /var/lib/vibeos/install/"
	fi
	sync
	umount -D $ROOT || die "cannot unmount the system"
	fsck_root $RDEV
	# what went in, read back past every cache once it is out of the storage's write cache too: the device files
	# under etc/ and usr/lib/systemd/ against payload.tar, and the packages (an S20 FE, 2026-12-06: its watchdog
	# hand-off, which the payload carries, was not on the root after the install)
	devsync $RDEV ${ODEV:-}
	vm_drop "the device files" $RDEV ${ODEV:-}
	mount -t ext4 -o ro,noatime $RDEV $ROOT || die "cannot mount the system to check it"
	nv=$(verify_unpack $T-payload.tar $ROOT) || { umount -D $ROOT; die "the device files did not reach the storage"; }
	for f in $(grep '^deb ' $SUMS | cut -d' ' -f2); do
		[ "$(sha256sum < $D/debs/$f | cut -d' ' -f1)" = "$(grep "^deb $f " $SUMS | cut -d' ' -f3)" ] ||
			{ umount -D $ROOT; die "$f did not reach the storage"; }
	done
	if [ -n "$GK" ] && gpt_check; then
		cmp -s $GPTB.bin $GI/gpt-before.bin && cmp -s $GPTB.txt $GI/gpt-before.txt ||
			{ umount -D $ROOT; die "the partition table's copy did not reach the storage"; }
	fi
	umount -D $ROOT || die "cannot unmount the system"
	pmsg "device install: $nv device files and $n packages read back right"
	# recovery's /tmp is memory (no swap): what this step unpacked there goes, before the boot pieces come (the
	# POCO's are 1 GB of payload and packages, then 600 MB of ESP and U-Boot)
	rm -rf "${T:?}-payload.tar" "${T:?}-debs" "${T:?}-v"
	if [ $KIND = image ]; then
		close_image_raw || die "cannot remove the map over Android's data ($(cat $T-dmr.err)): restart recovery before anything else uses /data"
	else
		close_root
	fi
	loops_off
	say "  $n packages for the first boot"
	;;
boot)
	KIND=$(get kind) NAME=$(get name)
	case $DEV in
	s10e)
		# The power-on logo (s10e-logo: up_param's logo.jpg and the two unlocked-bootloader warnings from
		# boot-logo/, every other picture kept; not a reason to fail). Then U-Boot to boot when Android is gone
		# (no userdata: a whole-phone install), and to recovery, last: until then a failure leaves LineageOS
		# recovery to try again. Each read back.
		# (the S10 and S10+: not that picture, it is the S10e's size, 1080x2280; S-Boot keeps its own)
		[ $UBN != uboot ] || put_logo
		UB=$(($(grep "^$UBN " $SUMS | cut -d' ' -f2) / 4096))
		[ $UB -gt 0 ] || die "no sum for $UBN"
		# (in the session of a whole-device install userdata keeps its by-name link until the next boot)
		B=; { [ "$(get mode)" = whole ] || [ ! -e $BY/userdata ]; } && B=boot
		# a one-zip install: BOOT alone. RECOVERY keeps LineageOS's recovery (Volume Up + Bixby + Power at power-on),
		# the way to install again or go back
		PARTS="$B recovery"; [ "$(get full)" != 1 ] || PARTS=boot
		for p in $PARTS; do
			say "  U-Boot to $p"
			b=$(part $p) || die "no $p partition"
			guard $b
			n=$(blocks4k $b)
			[ $n -ge $UB ] || die "the $p partition ($n blocks) is smaller than U-Boot ($UB)"
			dd if=$T-$UBN.img of=$b bs=1048576 2>/dev/null || die "cannot write U-Boot to $p"
			dd if=/dev/zero of=$b bs=4096 seek=$UB count=$((n - UB)) 2>/dev/null || die "cannot clear the rest of $p"
			check $b $UBN $SUMS
		done
		;;
	poco)
		# The ESP inside "linux" (kernel 7.2.15-22surya, its initramfs, the DTBs, systemd-boot: the k22 ROM's,
		# booting root=LABEL=vibeos); then BOOT = U-Boot (in LineageOS 22.2 20261102's boot.img: its header and DTB,
		# U-Boot as the kernel), last, so that every power-on starts VibeOS. ABL lays the dtbo PARTITION's overlay
		# over that DTB, under vbmeta: both must be that build's (its vbmeta has flags 3, verification off), and are
		# written first where they are not already. The recovery partition is not written: LineageOS's recovery
		# stays there, for the next sideload (Volume Up + Power).
		d=$(get dev); [ -b "$d" ] || d=$(part $NAME) || die "no partition $NAME"
		guard $d
		set -- $(nested_esp $d)
		[ $# = 3 ] && [ $1 = 4096 ] || die "no EFI system partition inside $NAME"
		EB=$(grep '^esp ' $SUMS | cut -d' ' -f2)
		# in 4 KiB blocks, not bytes: no expr comparison (see fits in the system zip's install.sh)
		[ "$(expr $3 - $2 + 1)" -ge "$(expr \( $EB + 4095 \) / 4096)" ] || die "the ESP inside $NAME is smaller than the zip's"
		say "  kernel and boot loader (the ESP inside '$NAME')"
		# as the system's parts: O_DIRECT both ways where recovery's dd has it (dio), else (the POCO's recovery) through
		# the page cache and read back once the partition's cache is dropped; out of the storage's write cache either
		# way (fsync)
		EO=$(expr $2 \* 4096); dio $d; ED=$DIO
		dd if=$T-esp.img of=$d bs=1048576 oflag=seek_bytes$ED seek=$EO conv=notrunc,fsync 2> $T-dd.err ||
			die "cannot write the ESP: $(lastlines $T-dd.err)"
		[ -n "$ED" ] || blockdev --flushbufs $d 2>/dev/null
		[ "$(dd if=$d bs=1048576 iflag=skip_bytes,count_bytes$ED skip=$EO count=$EB 2>/dev/null | sha256sum | cut -d' ' -f1)" = "$(grep '^esp ' $SUMS | cut -d' ' -f3)" ] ||
			die "the ESP was not written correctly"
		rm -f "${T:?}-esp.img"	# 480 MiB of recovery's memory
		# the partition table from before VibeOS into the ESP too (vibeos/gpt-before.*): one more copy, never a
		# reason to fail (the root and "linux" itself have it)
		if gpt_check; then
			if gpt_to_esp $d $EO $EB; then
				say "  the partition table from before VibeOS: also in the ESP, vibeos/"
			else
				say "  (the partition table's copy did not go into the ESP: $(tr '\n' ' ' < $T-espm.err 2>/dev/null))"
			fi
		fi
		# put_img NAME PART WHAT: the zip's NAME image at the start of partition PART, the rest of it zeros, read
		# back; nothing written when the partition holds exactly that already
		put_img() {
			b=$(part $2) || die "no $2 partition"
			guard $b
			IB=$(grep "^$1 " $SUMS | cut -d' ' -f2)
			[ -n "$IB" ] || die "no sum for $1"
			n=$(blocks4k $b)
			[ $((n * 4096)) -ge $IB ] || die "the $2 partition is smaller than the zip's $1 ($IB bytes)"
			if [ "$(head -c $IB $b | sha256sum | cut -d' ' -f1)" = "$(grep "^$1 " $SUMS | cut -d' ' -f3)" ] &&
				[ "$(tail -c +$((IB + 1)) $b | tr -d '\000' | wc -c)" = 0 ]; then
				say "  $3 in $2: there already"
				return 0
			fi
			say "  $3 to $2"
			dd if=$T-$1.img of=$b bs=1048576 2>/dev/null || die "cannot write $2"
			[ $((n * 4096)) = $IB ] || dd if=/dev/zero of=$b bs=4096 seek=$((IB / 4096)) count=$((n - IB / 4096)) 2>/dev/null ||
				die "cannot clear the rest of $2"
			check $b $1 $SUMS
		}
		# a one-zip install leaves dtbo and vbmeta as they are (check found them that build's)
		if [ "$(get full)" != 1 ]; then
			put_img dtbo dtbo "LineageOS 20261102's dtbo"
			put_img vbmeta vbmeta "LineageOS 20261102's vbmeta"
		fi
		put_img boot boot "U-Boot"
		# a recovery partition still holding the U-Boot an earlier VibeOS put there: LineageOS's recovery goes
		# back in by hand (only the earlier VibeOS can be started from it)
		r=$(part recovery) && OB=$(grep '^oldrecovery ' $SUMS | cut -d' ' -f2) && [ -n "$OB" ] &&
			[ "$(head -c $OB $r | sha256sum | cut -d' ' -f1)" = "$(grep '^oldrecovery ' $SUMS | cut -d' ' -f3)" ] &&
			say "  NOTE: recovery still holds the earlier U-Boot: flash LineageOS's recovery.img there with fastboot"
		;;
	s20)
		# The power-on logo, then BOOT, last (until then a failure leaves BOOT as it was, and LineageOS Recovery to
		# try again): the boot image (the stock header and DT table, the shim with U-Boot as its kernel, the FIT of
		# Linux, its initramfs built in, as its ramdisk), the rest of BOOT zeros, read back. RECOVERY is not written:
		# LineageOS Recovery stays there, the way back (U-Boot's menu: Volume Down at power-on). Nor dtbo: S-Boot
		# lays it over that DT table and hands U-Boot the memory and bootargs from the result
		put_logo
		b=$(part boot) || die "no boot partition"
		guard $b
		IB=$(grep '^boot ' $SUMS | cut -d' ' -f2)
		[ -n "$IB" ] && [ $((IB % 4096)) = 0 ] || die "no sum for boot"
		n=$(blocks4k $b)
		[ $((n * 4096)) -ge $IB ] || die "the boot partition ($n blocks) is smaller than the boot image ($IB bytes)"
		say "  U-Boot and Linux to boot"
		dd if=$T-boot.img of=$b bs=1048576 2>/dev/null || die "cannot write the boot partition"
		[ $((n * 4096)) = $IB ] || dd if=/dev/zero of=$b bs=4096 seek=$((IB / 4096)) count=$((n - IB / 4096)) 2>/dev/null ||
			die "cannot clear the rest of boot"
		check $b boot $SUMS
		;;
	nabu)
		# The Xiaomi Pad 5: the active slot's boot, boot$NSL, which ABL starts next (header v0: the kernel, its DTB and
		# VibeOS's initramfs, which boots the partition named linux): the boot image where it differs, zeros up to its
		# last 512 KiB, read back; there the copy of the partition table from before, read back. dtbo$NSL: zeros,
		# read back (ABL lays the slot's DTBO over the kernel's DTB, and an Android DTBO there stops VibeOS's start:
		# 2026-12-08, slot a with LineageOS's DTBO fell back to slot b). check kept both as they were. Not written:
		# the other slot, the slot attributes and the UFS boot LUN (XBL's: ABL's set_active moves it, a recovery
		# cannot, and a slot that does not match it stops in fastboot), vendor_boot, vbmeta
		b=$(part boot$NSL) || die "no boot$NSL partition"
		guard $b
		d=$(part dtbo$NSL) || die "no dtbo$NSL partition"
		guard $d
		IB=$(grep '^boot_b ' $SUMS | cut -d' ' -f2)
		[ -n "$IB" ] && [ $((IB % 4096)) = 0 ] || die "no sum for the boot image"
		IN=$((IB / 4096)) TA=$(gpt_tail_at $b) DN=$(blocks4k $d)
		[ $IN -le $TA ] || die "boot$NSL ($(blocks4k $b) blocks) has no room for the boot image ($IB bytes) and 512 KiB"
		bsum() {	# DEV AT COUNT: sha256 of COUNT 4 KiB blocks of DEV at block AT (dio, or its cache dropped first)
			dio $1; [ -n "$DIO" ] || blockdev --flushbufs $1 2>/dev/null
			dd if=$1 bs=1048576 iflag=skip_bytes,count_bytes$DIO skip=$(($2 * 4096)) count=$(($3 * 4096)) 2>/dev/null | sha256sum | cut -d' ' -f1
		}
		zsum() { dd if=/dev/zero bs=4096 count=$1 2>/dev/null | sha256sum | cut -d' ' -f1; }	# (a dd that fails is not zeros)
		w=
		if [ "$(bsum $d 0 $DN)" != "$(zsum $DN)" ]; then
			dd if=/dev/zero of=$d bs=4096 count=$DN conv=notrunc,fsync 2> $T-dd.err || die "cannot clear dtbo$NSL: $(lastlines $T-dd.err)"
			w=" written"
		fi
		[ "$(bsum $d 0 $DN)" = "$(zsum $DN)" ] || die "dtbo$NSL did not clear"
		if [ -n "$w" ]; then say "  dtbo$NSL cleared (Android's DTBO would stop VibeOS's start)"; else say "  dtbo$NSL: clear already"; fi
		pmsg "boot: dtbo$NSL${w:- as it was} zeros, read back right"
		w=
		if [ "$(bsum $b 0 $IN)" != "$(grep '^boot_b ' $SUMS | cut -d' ' -f3)" ]; then
			dd if=$T-boot_b.img of=$b bs=1048576 conv=notrunc,fsync 2> $T-dd.err || die "cannot write boot$NSL: $(lastlines $T-dd.err)"
			w=" written"
		fi
		c=$((TA - IN))
		if [ $c -gt 0 ] && [ "$(bsum $b $IN $c)" != "$(zsum $c)" ]; then
			dd if=/dev/zero of=$b bs=4096 seek=$IN count=$c conv=notrunc,fsync 2> $T-dd.err || die "cannot clear boot$NSL: $(lastlines $T-dd.err)"
			w=" written"
		fi
		check $b boot_b $SUMS
		[ $c = 0 ] || [ "$(bsum $b $IN $c)" = "$(zsum $c)" ] || die "boot$NSL was not cleared up to its last 512 KiB"
		if [ -n "$w" ]; then say "  VibeOS's kernel to boot$NSL (slot ${NSL#_}, the active one)"; else say "  VibeOS's kernel in boot$NSL (slot ${NSL#_}): there already"; fi
		pmsg "boot: boot$NSL${w:- as it was}, read back right"
		if gpt_check; then
			gpt_stash $b $TA || die "the copy of the partition table did not go into the end of boot$NSL"
			say "  the partition table from before VibeOS: also in the last 512 KiB of boot$NSL"
		fi
		;;
	s5e)
		if [ "$(get full)" = 1 ]; then
			# The whole tablet (the one-zip install: Android gone, the root in userdata itself, labelled gts4lv_root, or in a
			# partition named linux an earlier install made). Samsung's
			# bootloader starts RECOVERY while misc says boot-recovery and BOOT otherwise; both get U-Boot, which
			# starts Linux (and, from its menu, LineageOS's recovery) from RECOVERY. BOOT first: U-Boot, the rest of
			# it zeros, read back. LineageOS in BOOT cannot start without its data any more, and from here on a
			# RECOVERY that a failure left half written still has U-Boot in BOOT, whose menu offers fastboot and USB
			# mass storage. Then RECOVERY by its regions (U-Boot, LineageOS's recovery, Linux, zeros up to its last
			# 512 KiB), each compared and written only where it differs, read back as a whole; then the copy of the
			# partition table in those last 512 KiB, read back. keepmisc last: "boot-recovery" in misc until the
			# restart, so that the first boot takes RECOVERY's path, the one the dual-boot install proved
			rsum() {	# DEV AT COUNT: sha256 of COUNT 4 KiB blocks at block AT (a device: dio, or its cache dropped first)
				dio "$1"; [ -n "$DIO" ] || [ ! -b "$1" ] || blockdev --flushbufs "$1" 2>/dev/null
				dd if="$1" bs=1048576 iflag=skip_bytes,count_bytes$DIO skip=$(($2 * 4096)) count=$(($3 * 4096)) 2>/dev/null | sha256sum | cut -d' ' -f1
			}
			b=$(part boot) || die "no boot partition"
			guard $b
			UB=$(grep '^uboot ' $SUMS | cut -d' ' -f2)
			[ -n "$UB" ] && [ $((UB % 4096)) = 0 ] || die "no sum for uboot"
			n=$(blocks4k $b)
			[ $((n * 4096)) -ge $UB ] || die "the boot partition ($n blocks) is smaller than U-Boot ($UB bytes)"
			say "  U-Boot to boot"
			dd if=$T-uboot.img of=$b bs=1048576 conv=fsync 2>/dev/null || die "cannot write U-Boot to boot"
			[ $((n * 4096)) = $UB ] || dd if=/dev/zero of=$b bs=4096 seek=$((UB / 4096)) count=$((n - UB / 4096)) conv=fsync 2>/dev/null ||
				die "cannot clear the rest of boot"
			check $b uboot $SUMS
			r=$(part recovery) || die "no recovery partition"
			guard $r
			RB=$(grep '^recovery ' $SUMS | cut -d' ' -f2)
			[ -n "$RB" ] && [ $((RB % 4096)) = 0 ] || die "no sum for recovery"
			RN=$((RB / 4096)) TA=$(gpt_tail_at $r)
			[ $RN -gt 8704 ] && [ $RN -le $TA ] || die "the recovery partition ($(blocks4k $r) blocks) has no room for the recovery image ($RN) and 512 KiB"
			w=
			for x in 0:1024 1024:7680 8704:$((RN - 8704)); do
				a=${x%%:*} c=${x##*:}
				[ "$(rsum $r $a $c)" != "$(rsum $T-recovery.img $a $c)" ] || continue
				dd if=$T-recovery.img of=$r bs=4096 skip=$a seek=$a count=$c conv=notrunc,fsync 2> $T-dd.err ||
					die "cannot write recovery (blocks $a to $((a + c))): $(lastlines $T-dd.err)"
				w="$w $a-$((a + c))"
			done
			c=$((TA - RN))
			zr() { [ "$(rsum $r $RN $c)" = "$(dd if=/dev/zero bs=4096 count=$c 2>/dev/null | sha256sum | cut -d' ' -f1)" ]; }	# (a dd that fails is not zeros)
			if [ $c -gt 0 ] && ! zr; then
				dd if=/dev/zero of=$r bs=4096 seek=$RN count=$c conv=notrunc,fsync 2>/dev/null || die "cannot clear recovery"
				w="$w $RN-$TA(zeros)"
			fi
			check $r recovery $SUMS
			[ $c = 0 ] || zr || die "recovery was not cleared up to its last 512 KiB"
			if [ -n "$w" ]; then say "  U-Boot, LineageOS recovery and Linux to recovery (blocks$w)"
			else say "  U-Boot, LineageOS recovery and Linux in recovery: there already"; fi
			pmsg "boot: recovery written at blocks${w:- (none)}, read back right"
			if gpt_check; then
				gpt_stash $r $TA || die "the copy of the partition table did not go into the end of recovery"
				say "  the partition table from before VibeOS: also in the last 512 KiB of recovery"
			fi
			d=$(get dev); [ -b "$d" ] || d=$(part "$NAME") || die "no partition $NAME"
			chmod 755 $T-km && $T-km stop $BY/misc 2>/dev/null
			rm -f $T-km-run && cp $T-km $T-km-run && chmod 755 $T-km-run || die "keepmisc was not unpacked"
			$T-km-run start $BY/misc $d > /dev/null 2> $T-km.err || die "keepmisc: $(cat $T-km.err)"
			[ "$(dd if=$BY/misc bs=32 count=1 2>/dev/null | tr -d '\000')" = boot-recovery ] || die "misc does not say boot-recovery"
			sync
			exit 0
		fi
		# The recovery partition: U-Boot (dual boot) and LineageOS recovery in its first 34 MiB, Linux (kernel
		# 7.2.15-gts4lv-uc, its initramfs, the DT) at 34 MiB, the rest cleared, and the image file's extent list
		# in its last 512 KiB, where the initramfs reads it. Then keepmisc holds "boot-recovery" in misc until
		# the restart, so that "Reboot system now" starts U-Boot (and Linux) and not Android.
		b=$(part recovery) || die "no recovery partition"
		guard $b
		[ -s $T-extents.txt ] || die "no extent list (install step missing)"
		RB=$(grep '^recovery ' $SUMS | cut -d' ' -f2)
		S=$(($(sectors512 $b) - 1024))
		[ $((RB / 512)) -le $S ] || die "the recovery partition is too small"
		say "  U-Boot, LineageOS recovery and Linux to recovery"
		dd if=$T-recovery.img of=$b bs=1048576 2>/dev/null || die "cannot write the recovery partition"
		dd if=/dev/zero of=$b bs=512 seek=$((RB / 512)) count=$((S - RB / 512 + 1024)) 2>/dev/null || die "cannot clear recovery"
		dd if=$T-extents.txt of=$b bs=512 seek=$S conv=notrunc 2>/dev/null || die "cannot write the extent list"
		sync
		check $b recovery $SUMS
		[ "$(dd if=$b bs=512 skip=$S count=1024 2>/dev/null | tr -d '\000' | sha256sum | cut -d' ' -f1)" = "$(sha256sum < $T-extents.txt | cut -d' ' -f1)" ] ||
			die "the extent list was not written correctly"
		say "  $(($(wc -l < $T-extents.txt) - 2)) extents"
		# a keepmisc an earlier zip of this session left running stops first
		chmod 755 $T-km && $T-km stop $BY/misc 2>/dev/null
		rm -f $T-km-run && cp $T-km $T-km-run && chmod 755 $T-km-run || die "keepmisc was not unpacked"
		$T-km-run start $BY/misc $BY/userdata > /dev/null 2> $T-km.err || die "keepmisc: $(cat $T-km.err)"
		[ "$(dd if=$BY/misc bs=32 count=1 2>/dev/null | tr -d '\000')" = boot-recovery ] || die "misc does not say boot-recovery"
		;;
	esac
	sync
	;;
bcb)
	# LineageOS's recovery writes "boot-recovery" into misc's bootloader message when it starts (so that a restart
	# in the middle of an install comes back to it) and clears it only when it is left through its own menu. The
	# one-zip restarts the phone itself, and the POCO's ABL starts the recovery partition, LineageOS's, while misc
	# says boot-recovery: the recovery came back instead of VibeOS (a POCO, 2026-12-07). So the message's command,
	# status and recovery fields, misc's first 832 bytes (32 + 32 + 768), are zeroed as recovery's own clear does,
	# and read back from the storage; its stage and reserved fields and the rest of misc stay as they are (checked).
	# On a failure the zip does not restart: Reboot system now, recovery's own way out, clears the message itself
	[ $DEV = poco ] || die "bcb: only the POCO's one-zip clears misc"
	m=$(part misc) || die "no misc partition"
	guard $m
	MR=$(dd if=$m bs=4096 count=1 2>/dev/null | tail -c +833 | sha256sum | cut -d' ' -f1)
	if [ "$(dd if=$m bs=832 count=1 2>/dev/null | tr -d '\000' | wc -c)" = 0 ]; then
		say "  misc: no bootloader message"
	else
		dd if=/dev/zero of=$m bs=832 count=1 conv=notrunc,fsync 2> $T-dd.err || die "cannot clear misc's bootloader message: $(lastlines $T-dd.err)"
		blockdev --flushbufs $m 2>/dev/null
		[ "$(dd if=$m bs=832 count=1 2>/dev/null | tr -d '\000' | wc -c)" = 0 ] || die "misc's bootloader message did not clear"
		say "  misc: recovery's bootloader message cleared, so the restart starts VibeOS"
	fi
	[ "$(dd if=$m bs=4096 count=1 2>/dev/null | tail -c +833 | sha256sum | cut -d' ' -f1)" = "$MR" ] ||
		die "misc changed behind its bootloader message"
	;;
logs)
	# The Xiaomi Pad 5's one-zip restarts the tablet itself, and TWRP's adb serves only the sideload meanwhile: this
	# recovery's log (/tmp/recovery.log) and the zip's own (the prop file, the progress log, the tools' errors) go
	# into the system first, /var/lib/vibeos/install/logs-DATE/, so that VibeOS shows how its install went. Best
	# effort: updater-script goes on whatever this returns
	[ $DEV = nabu ] || die "logs: only the Xiaomi Pad 5's one-zip keeps the recovery's log"
	KIND=$(get kind) NAME=$(get name) DEVP=$(get dev)
	open_root
	mkdir -p $ROOT
	if mount -t ext4 -o noatime $RDEV $ROOT 2> /dev/null; then
		L=$ROOT/var/lib/vibeos/install/logs-$(date -u +%Y%m%d-%H%M%S)
		mkdir -p $L
		for f in /tmp/recovery.log $MEMLOG $P $T-*.err; do [ ! -f $f ] || cp $f $L/ 2> /dev/null; done
		chmod -R go-w $L 2> /dev/null
		sync
		umount -D $ROOT
		say "  this install's logs: /var/lib/vibeos/install/${L##*/}"
	else
		say "  (the install's logs could not go into the system)"
	fi
	close_root
	;;
*) die "usage: install.sh check|find|install|boot|bcb|logs" ;;
esac
exit 0
