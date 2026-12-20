#!/bin/bash
# zip-test.sh SYSZIP DEVZIP PRE SYSKEYS -- DEVICE: the VibeOS system zip, then a device zip, in ONE chroot of the
# S10e's own LineageOS recovery ramdisk (mksh/toybox, qemu-user; the copy in work/test/r), each run by its own
# update-binary and updater-script, as recovery runs two zips in one session (one /tmp), on a fake UFS LUN: a sparse
# copy of the S10e's real GPT (s10e-installer/gpt/sda-real.img), a loop device with 4096-byte sectors.
#   PRE      fresh | existing (an empty "linux" #32 of 40 GiB) | nested (#32 carries a GPT: ESP + root, the POCO's
#            layout) | wholed (userdata is "linux" already)
#   SYSKEYS  the keys the system zip's menus read: UP DOWN POWER
#   AGAIN    (environment) keys for a second session on the same disk, the system zip alone (spaces, commas or
#            underscores between them): see the end
#   NEWDEV   (environment) a device zip for a second session on the same disk, alone, over the system the first one
#            installed (a phone already on VibeOS): see the end
#   DEVICE   s10e | s5e | s20 (DEVZIP's device; "-" runs no device zip). The POCO's zips: zip-test-poco.sh (its
#            device zip writes boot, dtbo and vbmeta of the POCO's sizes, which this S10e table cannot hold)
#   s20 (DEVICE, or S20=1 with "-"): the Galaxy S20 FE's table instead (work/test/sda-real-s20.img: gpt-model.py
#            of the first MiB of a stock S20's UFS LUN 0, its GUIDs replaced), getprop answering r8s, and its
#            partition named vibeos: PRE fresh, existing (an empty "vibeos" #33) or wholed (userdata is "vibeos").
#            Its whole-phone install needs the device zip's first run before the system zip (PREDEV=1: it must
#            change nothing and leave /tmp/vibeos-ready-s20); without it the system zip must refuse
#            (EXPECT=refused: no keys, the table and every partition as they were, the error naming the device zip)
# DEVZIP "full": SYSZIP is a one-zip install (build-zips.sh full s10e|s20|s5e, vibeos-VERSION-DEVICE.zip): no keys
#   (it asks nothing), no device zip of its own; the device checks read its payload, debs and boot pieces. Besides
#   those: no question on the screen, the partition named PNAME up to the disk's last usable block (the whole
#   storage), BOOT = U-Boot (the S10e) or the boot image (the S20) and the rest of it zeros, RECOVERY and every other
#   partition but userdata/PNAME, up_param and the harness's metadata untouched.
#   ZT_MODEL=beyond1lte|beyond2lte, ZT_UBOOT=uboot-beyond1lte.img|uboot-beyond2lte.img (environment, the S10e's one-zip
#            built with those two boot images): getprop answers that codename, BOOT must hold that image, and up_param
#            must stay as it was (the S10's and S10+'s partition tables are not known here: the S10e's is used)
#   s5e (with full): the Galaxy Tab S5e Wi-Fi's table instead (work/test/sda-s5e.img: test/gpt-s5e.py, the 57
#            partitions a tablet on LineageOS has, as read from one, on 512-byte sectors), getprop answering
#            gts4lvwifi; PRE fresh, wholed or r3stuck. BOOT = U-Boot and the rest zeros; RECOVERY = the zip's
#            recovery.img (U-Boot, LineageOS's recovery, Linux), zeros up to its last 512 KiB, which hold the copy of
#            the table from before (also in the root's /var/lib/vibeos/install); misc boot-recovery (keepmisc); every
#            other partition but userdata and the harness's metadata untouched. The root goes into userdata itself
#            (mode inplace): the table byte for byte as before, both halves (the tablet's eMMC kept r3's rename of
#            userdata out, 2026-12-08), the root labelled gts4lv_root and its /etc/fstab mounting / by that label.
#            PRE wholed (a "linux" where userdata was: an install whose rename did stick) is used again (existing,
#            label vibeos). PRE r3stuck: the tablet as r3 left it, the primary table LineageOS's, the backup half
#            with userdata renamed linux, and r3's copy of the table from before in recovery's last 512 KiB: that copy
#            stays the one kept. Then the way back: the two dd lines of that copy, run with recovery's dd, must put
#            the table from before back byte for byte.
#            S5E_REC_BEFORE=FILE: RECOVERY holds FILE first (the 0.1.8 dual-boot recovery.img), and an extent list in
#            its last 512 KiB, as on a tablet with the dual-boot install: the LineageOS region must not be written
#   nabu (with full): the Xiaomi Pad 5's sda instead (work/test/sda-nabu32.img: test/gpt-nabu.py, 4096-byte sectors,
#            its table as a tablet's read on 2026-12-07: 32 entries, zeros between the backup's entries and header),
#            and on a second disk (work/test/luns-nabu.img, the same script) its other LUNs' boot and per-unit
#            partitions (harness numbers 101-114), getprop answering nabu and slot S (ZT_SLOT, _a by default; _b
#            the other: the zip installs into the slot its recovery runs in); PRE fresh (LineageOS alone) or existing
#            (a "linux" behind userdata: the dual boot), with HELD=1 as its recovery keeps a map over the encrypted
#            userdata: this chroot has no dmsetup, so nothing takes the map down, and the first run must stop
#            "Step 1 of 2", without "ERROR". bootS = the zip's boot_b.img, zeros up to its last 512 KiB, which hold
#            the copy of the table from before (also in the root); dtboS zeros; bootS and dtboS as they were before
#            the first run, whole, in the root's /var/lib/vibeos/install (bootS-before.img, dtboS-before.img,
#            boot-dtbo-before.txt; after HELD's two runs bootS made again from the second run's copy); vendor_boot_a
#            (LineageOS's recovery), vbmeta, the other slot, misc and every other partition but userdata (now linux)
#            and the harness's metadata untouched; the last two lines on the screen "VibeOS is written. Login: user,
#            password 147147." and "The tablet now restarts into VibeOS.", no fastboot step. Then the way back: the
#            copy read from bootS's end, its two dd lines run with recovery's dd, must put the table back byte for
#            byte
#   HELD=1    (environment, PRE fresh or existing) a dm map over userdata that the installer cannot remove, as a
#             LineageOS recovery with metadata encryption keeps after /data is unmounted: the first session must
#             stop with "restart into recovery and install ... again", and a second one (the restart drops the
#             map) must install
#   EXPECT=old (environment, with ZT_REC: a recovery whose dd has no O_DIRECT, LineageOS 22.2's) the one-zip must
#             stop at its first step, before anything changes: "This recovery is too old for this zip: use a
#             LineageOS 23 or newer recovery. Nothing was changed.", the vm settings and every partition as they were
#   FAGAIN=1  (environment) then a second session with the same zip over the VibeOS the first one installed, after
#             a file in /home/user and a NetworkManager connection went into its root: it must install again, without
#             a question, into the same partition (the table as the first left it), and both files must be gone
#   A one-zip's root is checked further (zip-test-full.sh fullroot): its divert and remove lists, the system's
#   directories 755 as in the image, Vibe's login entry, and on the S10e the restart fix. For a zip from 2026-12-07
#   on (the parts streamed by recovery's unzip, read back one by one) its memory log is checked too (memcheck)
# The test zips differ from the real ones in: vibeos-part (an x86-64 static build of the same source: qemu-user does
# not pass BLKPG_RESIZE_PARTITION), lines of vibeos-lib.sh (BY: the loop device's by-name links; SEF: no SELinux
# switch; pmsg: /t/pmsg0, not /dev/pmsg0, which in this chroot is the host's /dev, where it would be made as a file),
# and in the device zip's updater-script the device check and the final setprop. Touches only work/test and its
# loop/dm devices.
set -u
export PATH=$PATH:/usr/sbin:/sbin
T=$(cd "$(dirname "$0")/.." && pwd)
[ ! -f "$T/local.conf" ] || . "$T/local.conf"
O=${VIBEOS_OUT:?set VIBEOS_OUT (image/local.conf): the directory builds, work files and logs go to}
W=$O/work/test
ID=${ZT_ID:-}	# ZT_ID=NAME: a run beside others, with a chroot copy, a disk and a work folder of its own
# ZT_REC=NAME (with ZT_ID): that chroot copy made from work/test/NAME, another LineageOS recovery's ramdisk
# (nura/test/recovery-chroot.py), instead of the S10e's LineageOS 23 one (work/test/r): rpoco (LineageOS 22.2,
# toybox 0.8.11: dd has no O_DIRECT) for EXPECT=old, r-s20-los24 (the S20 FE's own LineageOS 24, toybox 0.8.13),
# r-s5e-los22base (the Tab S5e's own LineageOS 22.2, recovery.img's 4-34 MiB; toybox 0.8.11)
REC=${ZT_REC:-r}
[ $REC = r ] || [ -n "$ID" ] || { echo "ZT_REC needs a ZT_ID of its own" >&2; exit 2; }
R=$W/r${ID:+-$ID}
D=$W/disk${ID:+-$ID}.img D2=$W/disk2${ID:+-$ID}.img
SYSZIP=$(realpath $1) DEVZIP=$2 PRE=$3; shift 3
KEYS=
while [ $# -gt 0 ] && [ "$1" != -- ]; do KEYS="$KEYS $1"; shift; done
shift; DEVICE=${1:--}
case $DEVICE in
s10e|s5e|s20|nabu|-) ;;
poco) echo "the POCO's zips: zip-test-poco.sh (a POCO-shaped disk; its case existing is this table's nested)" >&2; exit 2 ;;
*) echo "DEVICE: s10e | s5e | s20 | nabu | -" >&2; exit 2 ;;
esac
FULL=
if [ "$DEVZIP" = full ]; then
	FULL=1 DEVZIP=$SYSZIP
	case $DEVICE in s10e|s20|s5e|nabu) ;; *) echo "full: DEVICE s10e, s20, s5e or nabu" >&2; exit 2 ;; esac
	[ -z "$KEYS" ] || { echo "full: no keys (it asks nothing)" >&2; exit 2; }
	[ -z "${AGAIN:-}${NEWDEV:-}${PREDEV:-}" ] || { echo "full: FAGAIN, not AGAIN, NEWDEV or PREDEV" >&2; exit 2; }
fi
[ -z "${HELD:-}${FAGAIN:-}" ] || [ -n "$FULL" ] || { echo "HELD and FAGAIN: with a one-zip install (full)" >&2; exit 2; }
# the table's partitions: efs, sec_efs and radio (EFSN), up_param, boot, recovery, misc, metadata, userdata, the one
# PRE existing makes (PNEW); the name the installers give VibeOS's partition (PNAME; HOSTN: the GPT tool's option)
GPTM=sda-real.img EFSN="3 7 16" PUP=5 PBOOT=14 PREC=15 PMISC=19 PMETA=29 PUD=31 PNEW=32 PNAME=linux HOSTN= TABLE=s10e
# GPTM2: a second disk (its partitions harness numbers 101 on, NE); EXGIB: the size PRE existing gives VibeOS's
GPTM2= NE= EXGIB=40
# RN, RLBL: the root's partition and label after the install (PNAME and vibeos but on the Tab S5e); S, PDTBO: the
# Xiaomi Pad 5's slot and the dtbo the zip clears
RN= RLBL=vibeos S= PDTBO=
BYN="3:efs 5:up_param 7:sec_efs 14:boot 15:recovery 16:radio 19:misc 29:omr 31:userdata"
if [ $DEVICE = s20 ] || [ "${S20:-}" = 1 ]; then
	GPTM=sda-real-s20.img EFSN="1 2 15" PUP=4 PBOOT=13 PREC=14 PMISC=19 PMETA=25 PUD=32 PNEW=33 PNAME=vibeos HOSTN="--name vibeos" TABLE=s20
	BYN="1:efs 2:sec_efs 3:param 4:up_param 13:boot 14:recovery 15:radio 19:misc 25:metadata 32:userdata"
	case $PRE in fresh|existing|wholed) ;; *) echo "the S20's table: PRE fresh, existing or wholed" >&2; exit 2 ;; esac
fi
# NP: the partitions looked at; SSZ: the fake disk's sector size; HSS: the GPT tool's option for it on the file
NP=40 SSZ=4096 HSS=
if [ -n "$FULL" ] && [ $DEVICE = s5e ]; then
	# efs, sec_efs, persist, modemst1/2 and modem never written (EFSN); no up_param; recovery 72,744,960 bytes
	GPTM=sda-s5e.img EFSN="26 27 30 31 33 46" PUP= PBOOT=48 PREC=49 PMISC=34 PMETA=55 PUD=57 PNEW=58 PNAME=linux TABLE=s5e
	BYN="26:modemst1 27:modemst2 30:persist 31:efs 33:sec_efs 34:misc 46:modem 48:boot 49:recovery 55:omr 57:userdata"
	NP=57 SSZ=512 HSS="--sector-size 512" HOSTN="--sector-size 512"
	case $PRE in fresh|wholed|r3stuck) ;; *) echo "the Tab S5e's table: PRE fresh, wholed or r3stuck" >&2; exit 2 ;; esac
	# the root: userdata itself, labelled gts4lv_root (inplace); an earlier install's "linux" is used again as it is
	RN=userdata RLBL=gts4lv_root; [ $PRE != wholed ] || RN=linux RLBL=vibeos
fi
if [ -n "$FULL" ] && [ $DEVICE = nabu ]; then
	# the slot recovery runs in, S (ZT_SLOT): the zip writes its boot (PBOOT) and clears its dtbo (PDTBO). Never
	# written (EFSN): the other slot's boot and dtbo, vendor_boot_a (LineageOS's recovery, PREC), vbmeta_a;
	# modemst1/2, fsg, fsc, persist, persistbak, all on the second disk (the tablet's other LUNs). PRE existing: a
	# "linux" of 53 GiB, as the tablet's (2026-12-07)
	S=${ZT_SLOT:-_a}
	case $S in _a) PBOOT=101 PDTBO=105 OB=102 OD=106 ;; _b) PBOOT=102 PDTBO=106 OB=101 OD=105 ;; *) echo "ZT_SLOT: _a or _b" >&2; exit 2 ;; esac
	GPTM=sda-nabu32.img GPTM2=luns-nabu.img EFSN="$OB 103 $OD 107 109 110 111 112 113 114" PUP= PREC=103 PMISC=11 PMETA=19 PUD=31 PNEW=32 PNAME=linux TABLE=nabu
	BYN="1:switch 2:ssd 3:dbg 4:bk01 5:bk02 6:bk03 7:bk04 8:keystore 9:frp 10:countrycode 11:misc 12:vm-data 13:bk06
		14:logfs 15:ffu 16:oops 17:devinfo 18:oem_misc1 19:metadata 20:bk08 21:splash 22:bk09 23:super 24:vbmeta_system_a
		25:vbmeta_system_b 26:logdump 27:minidump 28:rawdump 29:cust 30:rescue 31:userdata
		101:boot_a 102:boot_b 103:vendor_boot_a 104:vendor_boot_b 105:dtbo_a 106:dtbo_b 107:vbmeta_a 108:vbmeta_b
		109:modemst1 110:modemst2 111:fsg 112:fsc 113:persist 114:persistbak"
	NP=32 NE=$(seq 101 114) EXGIB=53 SSZ=4096 HSS= HOSTN=
	case $PRE in fresh|existing) ;; *) echo "the Xiaomi Pad 5's table: PRE fresh or existing" >&2; exit 2 ;; esac
fi
# the partition the one-zip keeps the table from before in (its last 512 KiB), its name, and the table's sectors
# (the protective MBR, the primary header and entries; the backup entries and header)
GPN= GPP= GT0= GT1= NOTABLE=
case $TABLE in s5e) GPN=recovery GPP=$PREC GT0=34 GT1=33 ;; nabu) GPN=boot$S GPP=$PBOOT GT0=3 GT1=5 ;; esac
RN=${RN:-$PNAME}
[ "${EXPECT:-}" != slot ] || { echo "EXPECT=slot: gone with the Xiaomi Pad 5's r6 zip, which installs into the slot its recovery runs in (ZT_SLOT=_b: a case of its own)" >&2; exit 2; }
PNS="$(seq 1 $NP) $NE"	# every partition looked at, both disks'
[ "$DEVZIP" = - ] || DEVZIP=$(realpath $DEVZIP)
[ -z "${AGAIN:-}" ] || [ -z "${NEWDEV:-}" ] || { echo "AGAIN or NEWDEV, not both" >&2; exit 2; }
[ -z "${NEWDEV:-}" ] || { NEWDEV=$(realpath $NEWDEV); [ "$DEVZIP" != - ] || { echo "NEWDEV needs a first device zip" >&2; exit 2; }; }
HOST=${ZT_PART:-$W/s10e-part-x86static}	# ZT_PART: another static x86-64 build of src/s10e-part.c
[ -s $W/$GPTM ] || { echo "no $W/$GPTM (test/gpt-model.py makes the S20's, test/gpt-s5e.py the Tab S5e's)" >&2; exit 2; }
[ -z "$GPTM2" ] || [ -s $W/$GPTM2 ] || { echo "no $W/$GPTM2 (test/gpt-nabu.py makes it with $GPTM)" >&2; exit 2; }
F=$W/t${ID:+-$ID}; [ -z "${ZT_KEEP:-}" ] || [ ! -e $F ] || { echo "ZT_KEEP: $F exists: another ZT_ID" >&2; exit 2; }
rm -rf $F; mkdir -p $F
if [ -n "$ID" ] && [ ! -d $R ]; then
	sudo -n rsync -a --exclude='/sideload/*' --exclude='/tmp/*' $W/$REC/ $R.new/ &&
		{ [ $REC = r ] || echo $REC | sudo -n tee $R.new/.zt-rec > /dev/null; } && sudo -n mv $R.new $R || exit 1
fi
# (.zt-rec: the chroot a ZT_REC copy came from)
[ "$(sudo -n cat $R/.zt-rec 2>/dev/null || echo r)" = $REC ] || { echo "$R was not made from $REC: another ZT_ID" >&2; exit 2; }
FAILS=0
ok() { echo "  ok: $*"; }
bad() { echo "  FAIL: $*"; FAILS=$((FAILS + 1)); }
SUDO="sudo -n"
. "$T/test/zip-test-full.sh"
# The chroot's binds of /proc, /sys and /dev are made slaves at once: they see the host's mounts, and nothing mounted
# or unmounted in or on them reaches the host. As shared peers of the host's /dev, a bind left behind by a busy umount
# made the next run's bind of /dev land on the host's /dev too (2026-12-06: seven copies stacked there hid /dev/pts,
# /dev/shm and /dev/mqueue from every new process)
umnt() { for i in 1 2 3 4 5 6 7 8 9 10; do mountpoint -q "$1" || return 0; sudo -n umount "$1" 2>/dev/null && return 0; sleep 1; done; sudo -n umount -l "$1"; }
# The chroot's /proc/sys/vm is a tmpfs of its own, with the values LineageOS 23's recovery has on a Galaxy S10e
# (2026-12-06): the installer's vm settings and drop_caches (install.sh prepare, flush) never reach the desk's kernel,
# and vmcheck reads what the installer did there
VMDEF="dirty_background_ratio=5 dirty_background_bytes=0 dirty_ratio=20 dirty_bytes=0 min_free_kbytes=9193 drop_caches=0"
binds() {
	for m in proc sys dev; do sudo -n mount --bind /$m $R/$m; sudo -n mount --make-rslave $R/$m; done
	sudo -n mount -t tmpfs -o size=64k,mode=755 vtvm $R/proc/sys/vm || { echo "no tmpfs on $R/proc/sys/vm: not run" >&2; exit 2; }
	for kv in $VMDEF; do echo ${kv#*=} | sudo -n tee $R/proc/sys/vm/${kv%%=*} > /dev/null; done
}
unbinds() { umnt $R/proc/sys/vm; for m in dev sys proc; do umnt $R/$m; done; }
vmv() { sudo -n cat $R/proc/sys/vm/$1 2>/dev/null; }
vmback() {	# LABEL: the vm settings as recovery had them, and their saved copy gone
	[ "$(vmv dirty_ratio) $(vmv dirty_background_ratio) $(vmv min_free_kbytes)" = "20 5 9193" ] && [ ! -e $R/tmp/vibeos-vm.saved ] &&
		ok "$1: vm settings put back" ||
		bad "$1: vm settings now: dirty_ratio $(vmv dirty_ratio), dirty_background_ratio $(vmv dirty_background_ratio), min_free_kbytes $(vmv min_free_kbytes)$([ -e $R/tmp/vibeos-vm.saved ] && echo ', saved copy left')"
}
vmcheck() {	# LABEL ERRFILE: dirty pages capped before the parts, a flush after each, the settings put back after
	memcheck $1 $SYSZIP $R/tmp
	unzip -p $R/sideload/sys.zip install.sh 2>/dev/null | grep -q '^flush)' || return 0	# a zip from before 2026-12-06
	local n=$(unzip -p $R/sideload/sys.zip vibeos-sums.txt | awk '$1 == "chunks" {print $2}') f
	grep -q '^vibeos: vm: .*-> dirty_background_bytes=16777216 dirty_bytes=67108864 min_free_kbytes=65536$' $2 &&
		ok "$1: dirty pages capped before the parts (16 / 64 MiB, min_free_kbytes 65536)" || bad "$1: no vm settings before the parts"
	f=$(grep -c '^vibeos: flushed after part [0-9]*:' $2)
	[ "$f" = "$n" ] && ok "$1: after each of the $n parts the root's pages dropped (and, before 2026-12-07, its loop device let go)" || bad "$1: $f flushes for $n parts"
	grep '^vibeos: flushed after ' $2 | sed 's/^vibeos: /    /'	# (the desk's meminfo, not recovery's)
	! grep -q 'vibeos: flush: \|vibeos: vm: cannot' $2 || bad "$1: $(grep -m1 'vibeos: flush: \|vibeos: vm: cannot' $2)"
	[ "$(vmv drop_caches)" = 3 ] || bad "$1: the caches were never dropped"
	vmback $1
}
L= LD2= WATCH= HOLD= HOLD2=	# (LD2: the second disk's loop device; L1 and L2 are the way back's dd lines)
VTD=vtdata$$ VTM=vtmeta$$ VTT=vibeostest$$ VTH=vtheld$$	# dm names of this run only
inchroot() { sudo -n sh -c 'for p in /proc/[0-9]*; do case "$(readlink $p/root 2>/dev/null)" in '"$R"'|'"$R"'/*) echo ${p#/proc/} ;; esac; done'; }
cleanup() {
	set +e
	[ -z "$HOLD" ] || unhold	# (unhold is defined once the disk is held)
	[ -n "$WATCH" ] && kill $WATCH 2>/dev/null
	for k in $(inchroot); do sudo -n kill -9 $k 2>/dev/null; done
	sleep 1
	for m in $R/tmp/vibeos-mnt $R/data $R/metadata; do mountpoint -q $m && sudo -n umount $m; done
	for m in $VTD $VTM $VTH; do sudo -n dmsetup remove $m 2>/dev/null; done
	# only this run's: the device zip's dm map over this fake disk, loops over files in this chroot or this disk
	# (other sessions run zip tests of their own on this host)
	for d in $(sudo -n dmsetup ls 2>/dev/null | awk '/^vibeos[0-9]/{print $1}'); do
		[ -n "$L" ] && sudo -n dmsetup deps -o devname $d 2>/dev/null | grep -q "(${L##*/}p" && sudo -n dmsetup remove $d
	done
	for l in $(sudo -n losetup -a 2>/dev/null | grep -F -e "($R/" -e "($F/" -e "(${L:-/none}p" -e "(${LD2:-/none}p" | cut -d: -f1); do sudo -n losetup -d $l 2>/dev/null; done
	unbinds
	[ -d $F ] && mountpoint -q $R/tmp && sudo -n cp $R/tmp/vibeos.prop $F/ 2>/dev/null
	mountpoint -q $R/tmp && sudo -n umount $R/tmp
	[ -n "$L" ] && sudo -n losetup -d $L
	[ -n "$LD2" ] && sudo -n losetup -d $LD2
	sudo -n chown -R $(id -u):$(id -g) $R/tmp $R/t 2>/dev/null
	# ZT_KEEP=1: the fake disks and the test copies of the zips moved into this run's folder, not removed
	if [ -n "${ZT_KEEP:-}" ]; then for x in $D $D2 $R/sideload/sys.zip $R/sideload/dev.zip $R/sideload/dev2.zip; do [ ! -e $x ] || mv $x $F/; done
	else rm -f $D $D2 $R/sideload/sys.zip $R/sideload/dev.zip $R/sideload/dev2.zip; fi
}
trap cleanup EXIT
echo "==== $(basename $SYSZIP) + $(basename $DEVZIP) pre=$PRE keys=[$KEYS ] device=$DEVICE"
rm -f $D $D2; cp --sparse=always $W/$GPTM $D; [ -z "$GPTM2" ] || cp --sparse=always $W/$GPTM2 $D2
DS=$(($(stat -c %s $D) / SSZ))
# tbl IMG: the table (the protective MBR, the primary header and entries, the backup entries and header)
tbl() { dd if=$1 bs=$SSZ count=$GT0 status=none; dd if=$1 bs=$SSZ skip=$((DS - GT1)) count=$GT1 status=none; }
case $PRE in
fresh) ;;
existing|nested) $HOST $HOSTN apply $D $EXGIB | tail -n1 | sed 's/^/  pre: /' ;;
wholed) $HOST $HOSTN whole $D | tail -n1 | sed 's/^/  pre: /' ;;
r3stuck)
	# r3's whole on the tablet (2026-12-08): the eMMC took the backup half only. The table from before r3 is what r3
	# kept (in recovery's end: below, once the disk is up) and what the way back must put back
	[ $TABLE = s5e ] && [ -z "${S5E_REC_BEFORE:-}" ] || { echo "r3stuck: the Tab S5e's table, without S5E_REC_BEFORE" >&2; exit 2; }
	tbl $D > $F/gpt-orig.bin
	cp --sparse=always $D $F/r3-whole.img && $HOST $HOSTN whole $F/r3-whole.img | tail -n1 | sed 's/^/  pre, on a copy: /' &&
		dd if=$F/r3-whole.img of=$D bs=$SSZ skip=$((DS - GT1)) seek=$((DS - GT1)) count=$GT1 conv=notrunc status=none || exit 1
	echo "  pre: that copy's backup half (userdata renamed linux) over the disk's; the primary as it was" ;;
esac
# the table as it was before session 1: the Tab S5e's and the Xiaomi Pad 5's one-zips keep a copy, the way back
# puts it back (r3stuck: from before r3); and as the session finds it
[ -z "$GPN" ] || { [ $PRE = r3stuck ] || tbl $D > $F/gpt-orig.bin; tbl $D > $F/gpt-pre.bin; }
L=$(sudo -n losetup -f --show -P --sector-size $SSZ $D) || exit 1
case $L in /dev/loop[0-9]*) ;; *) echo "losetup gave $L" >&2; exit 1 ;; esac
if [ -n "$GPTM2" ]; then
	LD2=$(sudo -n losetup -f --show -P --sector-size $SSZ $D2) || exit 1
	case $LD2 in /dev/loop[0-9]*) ;; *) echo "losetup gave $LD2" >&2; exit 1 ;; esac
fi
sudo -n udevadm settle; sleep 1
# p N: partition N's device (N 101 on: the second disk's N - 100); vtn N: its node's name in vtblk
p() { if [ $1 -gt 100 ]; then echo ${LD2}p$(($1 - 100)); else echo ${L}p$1; fi; }
vtn() { basename $(p $1); }
psize() { echo $(($(cat /sys/class/block/$(basename $(p $1))/size) * 512)); }
if [ $PRE = nested ]; then
	printf 'label: gpt\nstart=2048, size=122880, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name=esp\nstart=124928, size=2621440, type=B921B045-1DF0-41C3-AF44-4C6F280D3FAE, name=root\n' |
		sudo -n sfdisk -q $(p 32) > /dev/null || { echo "sfdisk failed" >&2; exit 1; }
	ok "pre: #32 carries a GPT (ESP 480 MiB at block 2048, root 10 GiB at block 124928)"
fi
for n in $PBOOT $PREC $PDTBO; do sudo -n dd if=/dev/urandom of=$(p $n) bs=1M count=1 status=none; done
if [ -n "${S5E_REC_BEFORE:-}" ]; then
	[ $TABLE = s5e ] || { echo "S5E_REC_BEFORE: the Tab S5e's table only" >&2; exit 2; }
	sudo -n dd if=$S5E_REC_BEFORE of=$(p $PREC) bs=1M conv=fsync status=none &&
		printf 'GTS4LV-EXTENTS 1\n0 1048576 4194304 0x0\nEND\n' | sudo -n dd of=$(p $PREC) bs=512 seek=$(($(psize $PREC) / 512 - 1024)) conv=notrunc,fsync status=none ||
		{ echo "harness: cannot write S5E_REC_BEFORE" >&2; exit 1; }
	echo "  (harness: recovery holds $(basename $S5E_REC_BEFORE) and an extent list, as after the dual-boot install)"
fi
if [ $PRE = r3stuck ]; then
	# r3's prepare kept the table from before in recovery's last 512 KiB, as gpt_save and gpt_stash write it
	{ echo "VIBEOS-GPT-BEFORE 1"; echo "# (harness: the copy r3's prepare kept)"; echo "disk $L"; echo "sector $SSZ"
	  echo "primary 0 $GT0"; echo "backup $((DS - GT1)) $GT1"; echo "bytes $(stat -c %s $F/gpt-orig.bin)"
	  echo "sha256 $(sha256sum < $F/gpt-orig.bin | cut -d' ' -f1)"
	  echo "dd if=/tmp/gpt-before.bin of=$L bs=$SSZ count=$GT0 conv=notrunc,fsync"
	  echo "dd if=/tmp/gpt-before.bin of=$L bs=$SSZ skip=$GT0 seek=$((DS - GT1)) count=$GT1 conv=notrunc,fsync"; echo END; } > $F/r3-stash.txt
	{ cat $F/r3-stash.txt; head -c $((4096 - $(stat -c %s $F/r3-stash.txt))) /dev/zero; cat $F/gpt-orig.bin; } > $F/r3-stash.blk
	sudo -n dd if=$F/r3-stash.blk of=$(p $PREC) bs=4096 seek=$(($(psize $PREC) / 4096 - 128)) conv=notrunc,fsync status=none ||
		{ echo "harness: cannot write r3's copy" >&2; exit 1; }
	echo "  (harness: recovery's last 512 KiB hold r3's copy of the table from before)"
fi
sudo -n dd if=/dev/zero of=$(p $PMISC) bs=1M count=1 status=none	# misc: no bootloader message (recovery cleared it)
# efs sec_efs radio ...: 1 MiB of random data, or the whole partition where it is smaller (the Xiaomi Pad 5's vbmeta, fsc)
for n in $EFSN; do sudo -n dd if=/dev/urandom of=$(p $n) bs=4096 count=$(( $(psize $n) < 1048576 ? $(psize $n) / 4096 : 256 )) status=none; done
# up_param (not on the Tab S5e): a copy of an S10e's (UP_PARAM_IMG), or a stand-in tar with the three pictures the
# device zip replaces
UPB=$F/up_param-before.img UPA=$F/up_param-after.img	# (this run's: ZT_ID runs side by side)
if [ -n "$PUP" ]; then
	UPP=${UP_PARAM_IMG:-}
	if [ -z "$UPP" ]; then
		UPP=$W/up_param-standin.img; mkdir -p $W/upp
		for j in logo.jpg svb_orange.jpg booting_warning.jpg other.jpg; do head -c 4096 /dev/urandom > $W/upp/$j; done
		tar -C $W/upp -cf $UPP logo.jpg svb_orange.jpg booting_warning.jpg other.jpg
	fi
	sudo -n dd if=$UPP of=$(p $PUP) bs=1M status=none conv=fsync
	sudo -n dd if=$(p $PUP) of=$UPB bs=1M status=none
fi
sumof() { sudo -n dd if=$1 bs=1M count=${2:-8} status=none | sha256sum | cut -d' ' -f1; }
declare -A BEFORE BEFOREW
for n in $PNS; do [ -b $(p $n) ] && BEFORE[$n]=$(sumof $(p $n)); done
# the Xiaomi Pad 5's bootS and dtboS, whole (the zip keeps them so)
[ $TABLE != nabu ] || for n in $PBOOT $PDTBO; do BEFOREW[$n]=$(sudo -n dd if=$(p $n) bs=1M status=none | sha256sum | cut -d' ' -f1); done
# (the halves on a 4 KiB boundary: a disk of 4096-byte sectors refuses any other, as the Xiaomi Pad 5's userdata does)
dm2() { local n=$(sudo -n blockdev --getsz $2) h; h=$((n / 2 / 8 * 8)); printf '0 %s linear %s 0\n%s %s linear %s %s\n' $h $2 $h $((n - h)) $2 $h | sudo -n dmsetup create $1; }
UDN=$PUD; [ $PRE = wholed ] && UDN=
if [ -n "$UDN" ]; then
	# Android's data: ext4 here (the S10e's is f2fs; the Tab S5e's ext4, which its image file needs)
	dm2 $VTD $(p $PUD) && sudo -n udevadm settle && sudo -n mkfs.ext4 -q -F -E nodiscard /dev/mapper/$VTD &&
		sudo -n mount /dev/mapper/$VTD $R/data && sudo -n mkdir -p $R/data/media/0 || { echo "harness: no /data on vtdata" >&2; exit 1; }
	echo "  (harness: /data on $VTD)"
fi
dm2 $VTM $(p $PMETA) && sudo -n udevadm settle && sudo -n mkfs.ext4 -q -F /dev/mapper/$VTM &&
	sudo -n mount /dev/mapper/$VTM $R/metadata || { echo "harness: no /metadata on vtmeta" >&2; exit 1; }
# on the phone an unmount lets go of the partition; here the dm device would hold it (make_f2fs and mke2fs refuse
# a device in use), so it goes once the installer has unmounted its file system
( for m in data:$VTD metadata:$VTM; do
	sudo -n dmsetup info ${m#*:} > /dev/null 2>&1 || continue
	until ! mountpoint -q $R/${m%%:*}; do sleep 0.2; done
	until sudo -n dmsetup remove ${m#*:} 2>/dev/null; do sleep 0.2; done
	# what the dm device wrote went past the partition's own page cache, which still holds the blocks the sums
	# above read: dropped, as a phone (one block device for /data, no dm in between) never needs
	sudo -n blockdev --flushbufs $(p $( [ ${m%%:*} = data ] && echo $PUD || echo $PMETA))
	echo "  (harness: ${m%%:*} unmounted by the installer, ${m#*:} released)"
	# a later mount of /data (the S5e's device zip) sees userdata itself
  done ) &
WATCH=$!
# recovery's /tmp is a tmpfs (and VibeDev is nodev: the installers make device nodes in /tmp)
sudo -n mount -t tmpfs -o size=3g,mode=1777 tmpfs $R/tmp
sudo -n mkdir -p $R/t/bin $R/t/by-name; sudo -n chown -R $(id -u):$(id -g) $R/t $R/tmp
sudo -n sh -c "rm -rf $R/t/by-name/*"
# by-name as ueventd made it at boot: a partition the install makes or renames gets no link in this session
case $PRE in existing|nested) BYN="$BYN $PNEW:$PNAME" ;; wholed) BYN=$(echo $BYN | sed "s/$PUD:userdata/$PUD:$PNAME/") ;; esac
# The links lead to nodes of the harness's own in recovery's /tmp, named as the kernel names the partitions
# (vtblk/loop0pN), not to /dev/loop0pN: recovery's toybox umount frees the loop device of any file system whose
# device name starts with /dev/loop (LOOP_CLR_FD), and on the S10e's second session (AGAIN, 2026-11-24) the system
# zip's umount of the /data it had mounted from /dev/loop0p31 took the whole fake disk with it. A phone's partitions
# are never loop devices. vtblk () makes them again at a session's start and after each zip, as ueventd does after a
# table re-read: the system zip's new and whole re-read the table, the kernel gives every partition a new minor, and
# a node left from before points at nothing (the S20's device zip, 2026-11-24: "cannot write the boot partition") or,
# once a minor is given out again, at another partition
vtblk() {
	local n mm old
	old=$(ls -l $R/tmp/vtblk 2>/dev/null | awk '/^b/{print $NF, $5, $6}')
	sudo -n rm -rf $R/tmp/vtblk; sudo -n mkdir -p $R/tmp/vtblk
	for n in $PNS; do
		[ -b $(p $n) ] || continue
		mm=$(stat -L -c '%t %T' $(p $n))
		sudo -n mknod $R/tmp/vtblk/$(vtn $n) b $((0x${mm% *})) $((0x${mm#* })) || exit 1
	done
	[ -z "$old" ] || [ "$old" = "$(ls -l $R/tmp/vtblk | awk '/^b/{print $NF, $5, $6}')" ] ||
		echo "  (harness: the partitions' numbers changed: their nodes made again)"
}
vtblk
for n in $BYN; do ln -sfn /tmp/vtblk/$(vtn ${n%%:*}) $R/t/by-name/${n#*:}; done
# Recovery always has partitions in use, so nothing re-reads the table during its session (BLKRRPART fails with
# EBUSY): vibeos-part edits the kernel's table in place with BLKPG, and every other partition keeps its node. The
# host's udev re-reads a disk whose writer closed it, which gives every partition a new minor in the middle of a zip
# (the S10e's new partition, 2026-11-24: "cannot format userdata" on a node from before). A reader on partition 1 for
# each session keeps it from doing that, as recovery's mounts do; the checks from the host let go of it first
hold() {
	sudo -n sh -c "exec sleep infinity < $(p 1)" & HOLD=$!
	[ -z "$LD2" ] || { sudo -n sh -c "exec sleep infinity < $(p 101)" & HOLD2=$!; }
	sleep 1
}
unhold() {
	[ -z "$HOLD" ] || { kill $HOLD 2>/dev/null; wait $HOLD 2>/dev/null; HOLD=; }
	[ -z "$HOLD2" ] || { kill $HOLD2 2>/dev/null; wait $HOLD2 2>/dev/null; HOLD2=; }
}
hold
# a second recovery session (AGAIN, NEWDEV), as after a restart: the device zip's dm map over userdata (the Tab
# S5e's root, opened by its extents, which the zip leaves in place) is gone, and ueventd links the same partitions
# by the names they have now, the one the first session made or renamed to linux (vibeos) among them
new_session() {
	local n nm d
	vtblk; hold
	for d in $(sudo -n dmsetup ls 2>/dev/null | awk '/^vibeos[0-9]/{print $1}'); do
		sudo -n dmsetup deps -o devname $d 2>/dev/null | grep -q "(${L##*/}p" && sudo -n dmsetup remove $d && echo "  (harness: the restart drops the zip's dm map $d)"
	done
	sudo -n sh -c "rm -rf $R/t/by-name/*"
	for n in $( { for x in $BYN; do echo ${x%%:*}; done; $HOST $HSS show $D | awk -v n=$PNAME '$6==n{print $1}'; } | sort -nu); do
		if [ $n -gt 100 ]; then nm=$(for x in $BYN; do [ ${x%%:*} = $n ] && echo ${x#*:}; done)	# (the second disk: as named)
		else nm=$($HOST $HSS show $D | awk -v n=$n '$1==n{print $6}'); fi
		[ -z "$nm" ] || ln -sfn /tmp/vtblk/$(vtn $n) $R/t/by-name/$nm
	done
	echo "  (harness: by-name in the new session: $(ls $R/t/by-name | tr '\n' ' '))"
}
cat > $R/t/bin/getevent <<'EOF'
#!/system/bin/sh
k=$(head -n1 /t/keys 2>/dev/null)
[ -n "$k" ] || exec sleep 1000
sed -i 1d /t/keys
case $k in
UP)    echo "/dev/input/event2: EV_KEY       KEY_VOLUMEUP         DOWN" ;;
DOWN)  echo "/dev/input/event2: EV_KEY       KEY_VOLUMEDOWN       DOWN" ;;
POWER) echo "/dev/input/event0: EV_KEY       KEY_POWER            DOWN" ;;
esac
echo "/dev/input/event2: EV_SYN       SYN_REPORT           00000000"
EOF
chmod 755 $R/t/bin/getevent
rm -f $R/t/bin/getprop
# the device's name, as recovery's getprop gives it on the phone (the chroot has no property service): r8s on the S20's
# table; beyond0lte on the S10e's for a one-zip install (which refuses any other device). The S10e's table with
# another zip stays an unknown device, which every kind of install is offered to
GP=; [ $TABLE = s20 ] && GP=r8s; [ $TABLE = s10e ] && [ -n "$FULL" ] && GP=beyond0lte; [ $TABLE = s5e ] && GP=gts4lvwifi
[ $TABLE = nabu ] && GP=nabu
# ZT_MODEL=beyond1lte|beyond2lte: the S10e's one-zip as the Galaxy S10 or S10+ gets it (ZT_UBOOT: that phone's boot
# image in the zip, which BOOT must hold), on the S10e's partition table (the S10's and S10+'s are not known here)
[ -z "${ZT_MODEL:-}" ] || { [ $TABLE = s10e ] && [ -n "$FULL" ] || { echo "ZT_MODEL: only the S10e's one-zip" >&2; exit 1; }; GP=$ZT_MODEL; }
UBI=${ZT_UBOOT:-uboot.img}
if [ -n "$GP" ]; then
	# the Xiaomi Pad 5's recovery runs in slot a (ZT_SLOT: another, which its zip must refuse)
	SLOT=; [ $TABLE != nabu ] || SLOT=" ro.boot.slot_suffix) echo ${ZT_SLOT:-_a} ;;"
	printf '#!/system/bin/sh\ncase $1 in ro.product.device|ro.build.product) echo %s ;;%s *) exec /system/bin/getprop "$@" ;; esac\n' $GP "$SLOT" > $R/t/bin/getprop
	chmod 755 $R/t/bin/getprop
fi
: > $R/t/keys; for k in $KEYS; do echo $k >> $R/t/keys; done
# the test copies of the zips
redirect_lib() {
	python3 -I - $1 <<'EOF'
import sys
p=sys.argv[1]; s=open(p).read()
a='\t\t[ -e "$b/$n" ] && { BY=$b; break 2; }\n\tdone\ndone\n'
assert s.count(a)==1; s=s.replace(a,a+'BY=/t/by-name\n')
a='SEF=/sys/fs/selinux/enforce\n'	# never the host's SELinux switch (zip-test-poco.sh models recovery's)
assert s.count(a)<=1; s=s.replace(a,'SEF=/t/no-selinux\n')	# none: a zip from before the switch
a='\techo "$_pl" > /dev/pmsg0 2>/dev/null\n'	# the memory log's copy for after a panic: not into the host's /dev
assert s.count(a)<=1; s=s.replace(a,'\techo "$_pl" > /t/pmsg0 2>/dev/null\n'); open(p,'w').write(s)	# none: a zip from before it
EOF
}
# a device zip's updater-script (or a one-zip install's): no device check, no restart at the end
redirect_script() {
	sed -i -e 's#^assert(.*#assert("x" == "x" ||#' -e 's#^run_program("/system/bin/setprop", "sys.powerctl", "reboot\(,recovery\|,bootloader\)\{0,1\}");$#run_program("/system/bin/echo", "TEST: here recovery would restart");#' $1
	grep -q '^assert("x" == "x" ||' $1 && ! grep -q setprop $1 || { echo "updater-script not redirected" >&2; exit 1; }
}
Z=$F/sys; mkdir -p $Z
(cd $Z && unzip -q -o $SYSZIP vibeos-lib.sh)
redirect_lib $Z/vibeos-lib.sh
cp $HOST $Z/vibeos-part
ZX=
if [ -n "$FULL" ]; then
	(cd $Z && unzip -q -o $SYSZIP META-INF/com/google/android/updater-script)
	redirect_script $Z/META-INF/com/google/android/updater-script
	ZX=META-INF/com/google/android/updater-script
fi
# the zips as adb sideload serves them (/sideload, not recovery's /tmp: a big zip and what it unpacks would not
# both fit in this tmpfs)
sudo -n mkdir -p $R/sideload; sudo -n chown $(id -u):$(id -g) $R/sideload
cp $SYSZIP $R/sideload/sys.zip; chmod 644 $R/sideload/sys.zip
(cd $Z && zip -q $R/sideload/sys.zip vibeos-lib.sh vibeos-part $ZX)
unzip -p $SYSZIP META-INF/com/google/android/update-binary > $R/tmp/update-binary; chmod 755 $R/tmp/update-binary
prep_dev() {	# ZIP NAME: the test copy of a device zip, /sideload/NAME.zip
	local Y=$F/$2 U X
	mkdir -p $Y
	(cd $Y && unzip -q -o $1 vibeos-lib.sh META-INF/com/google/android/updater-script)
	redirect_lib $Y/vibeos-lib.sh
	redirect_script $Y/META-INF/com/google/android/updater-script
	# dmlinear: qemu-user garbles DM_TABLE_LOAD; an x86-64 static build of the same source runs here
	X=; unzip -Z1 $1 | grep -qx dmlinear && { cp $W/dmlinear-x86static $Y/dmlinear; X=dmlinear; }
	cp $1 $R/sideload/$2.zip; chmod 644 $R/sideload/$2.zip
	(cd $Y && zip -q $R/sideload/$2.zip vibeos-lib.sh META-INF/com/google/android/updater-script $X)
}
[ "$DEVZIP" = - ] || [ -n "$FULL" ] || prep_dev $DEVZIP dev
binds
run() {	# ZIP LABEL
	T0=$SECONDS
	sudo -n chroot $R /system/bin/sh -c "cd /tmp && PATH=/t/bin:/system/bin exec /tmp/update-binary 3 1 /sideload/$1" 2>$F/$2.err | cat > $F/$2.screen
	RC=${PIPESTATUS[0]}
	echo "  $2: update-binary exit $RC after $((SECONDS - T0)) s; screen:"
	sed -n 's/^ui_print \?//p' $F/$2.screen | grep -v -E '^-+$|Volume Up/Down|No key for 2' | sed 's/^/  | /' | tail -n 30
	grep -v -E 'linker|realpath|^$' $F/$2.err | tail -n 6 | sed 's/^/  stderr: /'
	return $RC
}
# partitions changed since BEFORE but userdata and metadata (the harness makes their file systems after it)
changed() { local n ch=; for n in $PNS; do [ -n "${BEFORE[$n]:-}" ] || continue
	case $n in $PUD|$PMETA) continue ;; esac; [ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || ch="$ch $n"; done; echo "$ch"; }
SHOW0=$($HOST $HSS show $D)
if [ -n "${PREDEV:-}" ]; then
	[ "$DEVZIP" != - ] || { echo "PREDEV needs a device zip" >&2; exit 2; }
	echo "---- pre: the device zip before the system zip"
	run dev.zip predevice; PRC=$?
	[ $PRC = 0 ] && ok "pre: device zip succeeded" || bad "pre: device zip failed: $(grep '^error=' $R/tmp/vibeos.prop)"
	grep -qx device=s20 $R/tmp/vibeos-ready-s20 2>/dev/null && ok "pre: /tmp/vibeos-ready-s20" || bad "pre: no /tmp/vibeos-ready-s20"
	sed -n 's/^ui_print \?//p' $F/predevice.screen | grep -q 'the VibeOS system zip' && ok "pre: it says the system zip comes next" || bad "pre: no word of the system zip"
	sudo -n blockdev --flushbufs $L
	ch=$(changed); [ -z "$ch" ] && [ "$($HOST $HSS show $D)" = "$SHOW0" ] && ok "pre: the table and every partition as they were" || bad "pre: changed: table or$ch"
	echo "---- the system zip"
fi
# restart: a new recovery session on this disk (this zip's update-binary, an empty /tmp, by-name as after a boot)
restart() {
	for k in $(inchroot); do bad "$1: left a process: $(tr '\0' ' ' < /proc/$k/cmdline)"; sudo -n kill -9 $k; done
	unbinds
	unhold
	sudo -n cp $R/tmp/vibeos.prop $F/vibeos-$1.prop 2>/dev/null
	sudo -n umount $R/tmp
	sudo -n mount -t tmpfs -o size=3g,mode=1777 tmpfs $R/tmp; sudo -n chown $(id -u):$(id -g) $R/tmp
	unzip -p $SYSZIP META-INF/com/google/android/update-binary > $R/tmp/update-binary; chmod 755 $R/tmp/update-binary
	sudo -n blockdev --flushbufs $L
	new_session
	: > $R/t/keys
	binds
}
if [ -n "${HELD:-}" ]; then
	[ $PRE != wholed ] || { echo "HELD: PRE fresh or existing (a userdata to map)" >&2; exit 2; }
	echo "0 $(sudo -n blockdev --getsz $(p $PUD)) linear $(p $PUD) 0" | sudo -n dmsetup create $VTH || exit 1
	echo "  (harness: $VTH maps userdata and stays, as a recovery with metadata encryption keeps its map)"
	run sys.zip held; SRC=$?
	echo "  prop: $(tr '\n' ' ' < $R/tmp/vibeos.prop)"
	# a recovery that can restart into itself: restart into recovery and install again; the Pad 5's TWRP, which is
	# booted from the computer (0.1.8's wording, checked in full with the held run's screen below): "Step 1 of 2 is
	# done (not an error)", and sideload the same zip again
	[ $SRC != 0 ] && grep -q -e '^error=.*restart into recovery and install' \
		-e '^error=Step 1 of 2 is done (not an error): .*sideload the same zip' $R/tmp/vibeos.prop &&
		ok "held: stopped, telling to restart and install again: $(grep '^error=' $R/tmp/vibeos.prop | cut -c7-80)..." ||
		bad "held: exit $SRC, $(grep '^error=' $R/tmp/vibeos.prop)"
	ch=$(changed | tr ' ' '\n' | grep -vx -e "$PNEW" -e '' | tr '\n' ' ')	# (PRE existing: the earlier PNAME behind userdata is gone)
	[ -z "$ch" ] && ok "held: no partition but userdata touched yet" || bad "held: partitions changed: $ch"
	grep -q '^vibeos: vm: .*-> dirty_background_bytes=16777216' $F/held.err && vmback held
	SHOWH=$($HOST $HSS show $D); echo "  held table: $(echo "$SHOWH" | grep -E " (userdata|$PNAME) " | awk '{printf "#%s %s; ", $1, $6}')"
	sudo -n dmsetup remove $VTH && echo "  (harness: the restart drops $VTH)"
	restart held
	echo "---- the same zip after the restart"
fi
[ "${EXPECT:-}" != old ] || UD0=$(sumof $(p $PUD))
run sys.zip system; SRC=$?
echo "  prop: $(tr '\n' ' ' < $R/tmp/vibeos.prop)"
if [ "${EXPECT:-}" = old ]; then
	OLDMSG="This recovery is too old for this zip: use a LineageOS 23 or newer recovery. Nothing was changed."
	sudo -n chroot $R /system/bin/dd if=/dev/null of=/dev/null count=0 iflag=direct 2>&1 | grep -q 'bad iflag' &&
		ok "this recovery's own dd has no O_DIRECT ($(sudo -n chroot $R /system/bin/toybox --version 2>/dev/null | grep -v linker))" ||
		bad "this recovery's dd takes iflag=direct: not an old recovery"
	# (die ends the line with the space its echo's newline became)
	[ $SRC != 0 ] && [ "$(grep '^error=' $R/tmp/vibeos.prop | tail -n 1 | sed 's/ *$//')" = "error=$OLDMSG" ] && ok "stopped: $OLDMSG" ||
		bad "not stopped as too old (exit $SRC): $(grep '^error=' $R/tmp/vibeos.prop)"
	sed -n 's/^ui_print \?//p' $F/system.screen | grep -qF "$OLDMSG" && ok "the screen says so" || bad "the screen does not say it"
	! grep -q -E '^(mode|kind|name|full)=' $R/tmp/vibeos.prop && ok "it stopped at the check, before choosing anything" || bad "it went past the check"
	[ "$(vmv dirty_ratio) $(vmv dirty_background_ratio) $(vmv min_free_kbytes)" = "20 5 9193" ] && [ ! -e $R/tmp/vibeos-vm.saved ] &&
		ok "vm settings never touched" || bad "vm settings: $(vmv dirty_ratio) $(vmv dirty_background_ratio) $(vmv min_free_kbytes)"
	for k in $(inchroot); do bad "left a process: $(tr '\0' ' ' < /proc/$k/cmdline)"; sudo -n kill -9 $k; done
	unbinds
	sudo -n blockdev --flushbufs $L
	ch=$(changed); [ -z "$ch" ] && [ "$($HOST show $D)" = "$SHOW0" ] && ok "the table and every partition as they were" || bad "changed: table or$ch"
	[ "$(sumof $(p $PUD))" = "$UD0" ] && ok "userdata as it was" || bad "userdata changed"
	echo "== $FAILS failures"
	exit $((FAILS > 0))
fi
[ $SRC != 0 ] || vmcheck system $F/system.err
if [ -n "$FULL" ]; then
	grep -q -E 'Volume Up/Down|Power: choose' $F/system.screen && bad "a question on the screen" || ok "no question asked"
	[ "$(grep '^full=' $R/tmp/vibeos.prop | tail -n1)" = full=1 ] && ok "full=1" || bad "no full=1 in the prop"
	WM=whole; [ $PRE = wholed ] || [ -n "${HELD:-}" ] && WM=existing
	[ $TABLE != s5e ] || [ $PRE = wholed ] || WM=inplace	# (the Tab S5e: userdata itself, the table not written)
	[ "$(grep '^mode=' $R/tmp/vibeos.prop | tail -n1)" = mode=$WM ] && ok "mode $WM" || bad "mode: $(grep '^mode=' $R/tmp/vibeos.prop | tail -n1), want $WM"
fi
if [ "${EXPECT:-}" = refused ]; then
	[ -z "$(cat $R/t/keys)" ] && ok "every key was read" || bad "keys left over: $(cat $R/t/keys | tr '\n' ' ')"
	[ $SRC != 0 ] && grep -q '^error=.*device zip' $R/tmp/vibeos.prop && ok "system zip refused: $(grep '^error=' $R/tmp/vibeos.prop | cut -c7-90)..." ||
		bad "system zip not refused (exit $SRC): $(grep '^error=' $R/tmp/vibeos.prop)"
	[ ! -e $R/tmp/vibeos-ready-s20 ] || bad "a /tmp/vibeos-ready-s20 that no device zip wrote"
	for k in $(inchroot); do bad "left a process: $(tr '\0' ' ' < /proc/$k/cmdline)"; sudo -n kill -9 $k; done
	unbinds
	sudo -n blockdev --flushbufs $L
	ch=$(changed); [ -z "$ch" ] && [ "$($HOST $HSS show $D)" = "$SHOW0" ] && ok "the table and every partition as they were" || bad "changed: table or$ch"
	echo "== $FAILS failures"
	exit $((FAILS > 0))
fi
[ -z "$(cat $R/t/keys)" ] && ok "every key was read" || bad "keys left over: $(cat $R/t/keys | tr '\n' ' ')"
[ $SRC = 0 ] && ok "system zip succeeded" || bad "system zip failed: $(grep '^error=' $R/tmp/vibeos.prop)"
DRC=-
vtblk
if [ -n "$FULL" ]; then DRC=$SRC
elif [ $SRC = 0 ] && [ "$DEVZIP" != - ]; then run dev.zip device; DRC=$?; [ $DRC = 0 ] && ok "device zip succeeded" || bad "device zip failed: $(grep '^error=' $R/tmp/vibeos.prop)"; fi
# data_free WHAT STRICT: Android's data can still be mounted in this session: nothing of the zips' holds userdata
# (the Tab S5e's device zip opens its image file by a dm map over it, and must remove it), and, after an image install,
# it mounts. Not STRICT (the first session's older device zip under NEWDEV): said, not failed
data_free() {
	local h held=
	[ "$($HOST $HSS show $D | awk -v n=$PUD '$1==n{print $6}')" = userdata ] || return 0
	for h in $(ls /sys/class/block/${L##*/}p$PUD/holders 2>/dev/null); do
		[ "$(cat /sys/class/block/$h/dm/name 2>/dev/null)" = $VTD ] || held="$held $h($(cat /sys/class/block/$h/dm/name 2>/dev/null))"
	done
	if [ -n "$held" ]; then
		if [ -n "$2" ]; then bad "$1: userdata still held:$held (/data cannot be mounted in this session)"
		else echo "  ($1: userdata held:$held, as that zip leaves it; the restart drops it)"; fi
		return 0
	fi
	ok "$1: userdata held by nothing of the zips"
	if [ "$(grep '^kind=' $R/tmp/vibeos.prop | tail -n1 | cut -d= -f2)" = image ]; then
		mkdir -p $F/mdata
		if sudo -n mount -o ro $(p $PUD) $F/mdata 2>/dev/null; then sudo -n umount $F/mdata; ok "$1: Android's data mounts in the same session"
		else bad "$1: Android's data does not mount in the same session"; fi
	fi
}
[ "$DRC" != 0 ] || data_free "after the device zip" "$( [ -z "${NEWDEV:-}" ] && echo strict)"
for k in $(inchroot); do case "$(tr '\0' ' ' < /proc/$k/cmdline)" in *vibeos-km-run*) echo "  (keepmisc running: $k, killed)" ;; *) bad "left a process: $(tr '\0' ' ' < /proc/$k/cmdline)" ;; esac; sudo -n kill -9 $k; done
unbinds
prop() { grep "^$1=" $R/tmp/vibeos.prop 2>/dev/null | tail -n1 | cut -d= -f2-; }
KIND=$(prop kind) MODE=$(prop mode)
# ---- checks from the host
unhold
sudo -n blockdev --flushbufs $L; sudo -n blockdev --rereadpt $L 2>/dev/null; sudo -n udevadm settle; sleep 1
SHOW=$($HOST $HSS show $D)
echo "  table: $(echo "$SHOW" | grep -E " (userdata|$PNAME) " | awk '{printf "#%s %s %s %s; ", $1, $6, $4, $5}')"
for n in $EFSN; do [ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || bad "partition $n (efs/sec_efs/radio) changed"; done
ok "efs, sec_efs, radio untouched"
if [ -n "$FULL" ]; then
	UE=$(echo "$SHOW" | sed -n 's/.*, usable [0-9]*-\([0-9]*\),.*/\1/p'); PE=$(echo "$SHOW" | awk -v n=$RN '$6==n{print $3}')
	[ -n "$UE" ] && [ "$PE" = "$UE" ] && [ "$(echo "$SHOW" | grep -c " $RN ")" = 1 ] &&
		ok "one $RN, up to the disk's last usable block ($UE): the whole storage" || bad "$RN ends at '$PE', the disk at '$UE'"
fi
grep -i -E '([0-9a-f]{2}:){5}[0-9a-f]{2}|imei|serial' $F/*.screen && bad "an identifier on the screen" || ok "no identifiers on the screen"
# the root, as the device would see it (RD), and its files for fullroot (zip-test-full.sh)
RD=
rstat() { sudo -n debugfs -R "stat $1" $RD 2>/dev/null; }
rcat() { sudo -n debugfs -R "cat $1" $RD 2>/dev/null; }
rmode() { rstat "$1" | sed -n 's/.*Mode: *0*\([0-7][0-7]*\) .*/\1/p' | head -n 1; }
rtype() { rstat "$1" | sed -n 's/.*Type: *\([a-z][a-z]*\) .*/\1/p' | head -n 1; }
rinfo() { sudo -n debugfs -R "rdump /var/lib/dpkg/info $1" $RD 2>/dev/null; sudo -n chown -R $(id -u):$(id -g) $1; }
case $KIND in
part) RD=$(p $(echo "$SHOW" | awk -v n=$RN '$6==n{print $1}')) ;;
nested) RD=$(sudo -n losetup -f --show -o $((124928 * 4096)) --sizelimit $((2621440 * 4096)) $(p 32)) ;;
image)
	# as the Tab S5e's initramfs: the extents the device zip wrote at the end of recovery, dm-linear over userdata
	if [ "$DRC" = 0 ]; then
		RP=$(p $PREC); n=$(cat /sys/class/block/$(basename $RP)/size)
		sudo -n dd if=$RP bs=512 skip=$((n - 1024)) count=1024 status=none | tr -d '\000' > $F/tail.txt
		[ "$(head -n1 $F/tail.txt)" = "GTS4LV-EXTENTS 1" ] && grep -qx END $F/tail.txt && ok "extent list at the end of recovery ($(($(wc -l < $F/tail.txt) - 2)) extents)" || bad "no extent list"
		sed '1d;/^END$/d' $F/tail.txt | awk -v d=$(p $PUD) 'BEGIN{s=0} {printf "%d %d linear %s %d\n", s, $3/512, d, $2/512; s+=$3/512}' | sudo -n dmsetup create $VTT && RD=/dev/mapper/$VTT
	else
		sudo -n mount -o ro $(p $PUD) $F/m 2>/dev/null || { mkdir -p $F/m; sudo -n mount -o ro $(p $PUD) $F/m; }
		RD=$(sudo -n losetup -f --show -r $F/m/lost+found/vibeos/rootfs.img)
	fi ;;
esac
if [ -n "$RD" ]; then
	LBL=$(sudo -n blkid -o value -s LABEL $RD); [ "$LBL" = $RLBL ] && ok "root $RD: label $RLBL" || bad "root label '$LBL', want $RLBL"
	FS=$(rcat /etc/fstab | grep -E '^[^#][^[:space:]]*[[:space:]]+/[[:space:]]')
	[ "$(echo "$FS" | wc -l)" = 1 ] && [ "$(echo "$FS" | awk '{print $1}')" = "LABEL=$RLBL" ] && ok "fstab: / by LABEL=$RLBL, the root's own" ||
		bad "fstab's root line: '$FS', want LABEL=$RLBL"
	sudo -n e2fsck -fn $RD > $F/fsck.log 2>&1 && ok "e2fsck -fn clean" || bad "e2fsck: $(tail -n 3 $F/fsck.log)"
	IT=$(sudo -n debugfs -R "cat /etc/vibeos/installed-to" $RD 2>/dev/null | tr '\n' ' ')
	echo "$IT" | grep -q "kind=$KIND " && ok "installed-to: $IT" || bad "installed-to: '$IT'"
	if [ "$DRC" = 0 ]; then
		DD=$(sudo -n debugfs -R "ls /var/lib/vibeos/device/debs" $RD 2>/dev/null | tr -s ' ' '\n' | grep '\.deb$' | sort | tr '\n' ' ')
		WANT=$(unzip -Z1 $DEVZIP | sed -n 's|^debs/\(.*\.deb\)$|\1|p' | sort | tr '\n' ' ')
		[ "$DD" = "$WANT" ] && ok "debs for the first boot: $(echo $DD | wc -w)" || bad "debs: '$DD' want '$WANT'"
		for d in $DD; do [ "$(sudo -n debugfs -R "cat /var/lib/vibeos/device/debs/$d" $RD 2>/dev/null | sha256sum)" = "$(unzip -p $DEVZIP debs/$d | sha256sum)" ] || bad "$d differs"; done
		NP=$(unzip -p $DEVZIP payload.tar | tar -t | grep -v '/$' | wc -l)
		X=$(unzip -p $DEVZIP payload.tar | tar -t | grep -v '/$' | shuf -n 20 --random-source=<(yes))
		miss=0; for x in $X; do sudo -n debugfs -R "stat ${x#.}" $RD 2>/dev/null | grep -q '^Inode:' || { miss=$((miss + 1)); echo "    missing ${x#.}"; }; done
		[ $miss = 0 ] && ok "payload unpacked (20 of its $NP files looked up)" || bad "$miss payload files missing"
		sudo -n debugfs -R "stat /lib" $RD 2>/dev/null | grep -q 'Type: symlink' && ok "/lib is still the usr/lib symlink" || bad "/lib is no symlink any more"
		[ "$(sudo -n debugfs -R "cat /etc/vibeos/device" $RD 2>/dev/null)" = "device=$DEVICE" ] && ok "/etc/vibeos/device" || bad "/etc/vibeos/device"
		if [ -n "$FULL" ]; then
			unzip -p $DEVZIP payload.tar > $F/payload.tar
			fullroot $DEVICE $F/payload.tar
			rm -f $F/payload.tar
		fi
	fi
fi
case $KIND in nested) sudo -n losetup -d $RD ;; image) [ "$DRC" = 0 ] && sudo -n dmsetup remove $VTT || { sudo -n losetup -d $RD; sudo -n umount $F/m; } ;; esac
# what the system zip did to the table and Android's data
case $MODE in
new) echo "$SHOW" | grep -q " $PNEW .* $PNAME " && ok "new $PNAME #$PNEW" || bad "no $PNAME #$PNEW"
     [ "$(sudo -n dd if=$(p $PUD) bs=1 skip=1080 count=2 status=none | od -An -tx1 | tr -d ' ')" = 53ef ] && ok "userdata formatted again (ext4, as it was)" || bad "userdata not formatted" ;;
whole) [ "$(echo "$SHOW" | awk -v n=$PNAME '$6==n{print $1}')" = $PUD ] && ! echo "$SHOW" | grep -q ' userdata ' && ok "userdata became $PNAME #$PUD" || bad "table" ;;
inplace) tbl $D | cmp -s - $F/gpt-pre.bin && [ "$SHOW" = "$SHOW0" ] && [ "$(echo "$SHOW" | awk -v n=$PUD '$1==n{print $6}')" = userdata ] &&
	ok "inplace: the table byte for byte as the session found it (both halves), #$PUD still userdata" || bad "inplace: the table changed" ;;
existing|image) if [ -n "${HELD:-}" ]; then	# the held session wrote the table (userdata became PNAME), this one kept it
	[ "$SHOW" = "$SHOWH" ] && [ "$(echo "$SHOW" | awk -v n=$PNAME '$6==n{print $1}')" = $PUD ] && ! echo "$SHOW" | grep -q ' userdata ' &&
		ok "userdata became $PNAME #$PUD in the held session; the table as it left it" || bad "table: not as the held session left it"
	else [ "$(echo "$SHOW" | grep -c " $PNAME ")" = "$( [ $PRE = fresh ] && echo 0 || echo 1)" ] && ok "table unchanged" || bad "table changed"; fi ;;
esac
# the Tab S5e's one-zip install: BOOT = U-Boot and zeros; RECOVERY zeros after recovery.img up to its last 512 KiB,
# which hold the table from before (as the root does); every other partition but userdata, misc and the harness's
# metadata untouched
s5e_full() {
	local UB RP RS TB GB ch n	# (GH: the table's sha256, for fagain too)
	UB=$(unzip -p $DEVZIP uboot.img | wc -c)
	[ "$(unzip -p $DEVZIP uboot.img | sha256sum)" = "$(unzip -p $DEVZIP recovery.img | head -c 4194304 | sha256sum)" ] &&
		ok "uboot.img is recovery.img's first 4 MiB" || bad "uboot.img is not recovery.img's first 4 MiB"
	same $(p $PBOOT) uboot.img $UB && [ -z "$(sudo -n tail -c +$((UB + 1)) $(p $PBOOT) | tr -d '\000' | head -c 1)" ] &&
		ok "boot = U-Boot ($UB bytes), the rest zeros" || bad "boot"
	RP=$(p $PREC) RS=$(psize $PREC); TB=$((RS / 4096 - 128))
	[ -z "$(sudo -n head -c $((RS - 524288)) $RP | tail -c +$((RB + 1)) | tr -d '\000' | head -c 1)" ] &&
		ok "recovery: zeros after recovery.img up to its last 512 KiB" || bad "recovery: not zeros between recovery.img and its last 512 KiB"
	if [ -n "${S5E_REC_BEFORE:-}" ]; then
		grep -q 'LineageOS recovery and Linux to recovery (blocks.* 1024-8704' $F/system.screen &&
			bad "the LineageOS region (blocks 1024-8704) written although it was the same" ||
			ok "the LineageOS region, the same before, not written: $(sed -n 's/^ui_print *//p' $F/system.screen | grep 'Linux to recovery' | sed 's/^ *//')"
	fi
	ch=; for n in $PNS; do
		[ -n "${BEFORE[$n]:-}" ] || continue
		case $n in $PBOOT|$PREC|$PMISC|$PMETA|$PUD|$PNEW) continue ;; esac
		[ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || ch="$ch $n"
	done
	[ -z "$ch" ] && ok "every other partition untouched" || bad "partitions changed:$ch"
	[ "$MODE" != inplace ] || { sed -n 's/^ui_print *//p' $F/system.screen | grep -qx "Android's data partition (userdata) becomes VibeOS's, the whole storage. The partition table is not changed." &&
		ok "the screen: userdata becomes VibeOS's, the table not changed" || bad "the screen: no word that the table stays"; }
	case $PRE in fresh|r3stuck) ;; *) echo "  (PRE $PRE: no table from before to keep)"; NOTABLE=1; return 0 ;; esac
	[ -s $F/gpt-orig.bin ] || { bad "no gpt-orig.bin"; return 0; }
	GH=$(sha256sum < $F/gpt-orig.bin | cut -d' ' -f1) GB=$(stat -c %s $F/gpt-orig.bin)
	sudo -n dd if=$RP bs=4096 skip=$TB count=1 status=none | tr -d '\000' > $F/gpt-stash.txt
	sudo -n dd if=$RP bs=4096 skip=$((TB + 1)) count=$(((GB + 4095) / 4096)) status=none | head -c $GB > $F/gpt-stash.bin
	[ "$(head -n 1 $F/gpt-stash.txt)" = "VIBEOS-GPT-BEFORE 1" ] && [ "$(tail -n 1 $F/gpt-stash.txt)" = END ] &&
		[ "$(grep -E '^(disk|sector|primary|backup|bytes|sha256) ' $F/gpt-stash.txt | tr '\n' ';')" = "disk $L;sector 512;primary 0 34;backup $((DS - 33)) 33;bytes $GB;sha256 $GH;" ] &&
		cmp -s $F/gpt-stash.bin $F/gpt-orig.bin &&
		ok "the last 512 KiB of recovery: the table from before (sectors 0-33 and $((DS - 33))-$((DS - 1)), $GB bytes, sha256 $(echo $GH | cut -c1-16)...) and its txt" ||
		bad "the last 512 KiB of recovery: $(grep -v '^#' $F/gpt-stash.txt | head -n 8 | tr '\n' ';')"
	cmp -s <(rcat /var/lib/vibeos/install/gpt-before.bin) $F/gpt-orig.bin && cmp -s <(rcat /var/lib/vibeos/install/gpt-before.txt) $F/gpt-stash.txt &&
		[ "$(rmode /var/lib/vibeos/install/gpt-before.bin)" = 644 ] && ok "in the root: /var/lib/vibeos/install/gpt-before.bin and .txt, the same" ||
		bad "in the root: /var/lib/vibeos/install/gpt-before.* missing or not the same"
	n=system; [ -z "${HELD:-}" ] || n=held
	if [ $PRE = r3stuck ]; then
		sed -n 's/^ui_print *//p' $F/$n.screen | grep -q "The partition table from before VibeOS is still kept in the end of recovery (sha256 $(echo $GH | cut -c1-16)\.\.\.)" &&
			ok "the screen ($n): r3's copy of the table from before kept, its sha256" || bad "the screen ($n): $(grep -i 'partition table' $F/$n.screen | tr '\n' ';')"
	else
		sed -n 's/^ui_print *//p' $F/$n.screen | grep -q "The partition table as it is now is kept (sha256 $(echo $GH | cut -c1-16)\.\.\.), for the way back: INSTALL-s5e.txt" &&
			ok "the screen ($n): the table kept, its sha256, INSTALL-s5e.txt" || bad "the screen ($n): $(grep -i 'partition table' $F/$n.screen | tr '\n' ';')"
	fi
	[ -z "${HELD:-}" ] || { sed -n 's/^ui_print *//p' $F/system.screen | grep -q "The partition table from before VibeOS is still kept in the end of recovery (sha256 $(echo $GH | cut -c1-16)\.\.\.)" &&
		ok "the run after the restart: the table from before found at the end of recovery" || bad "after the restart: $(grep -i 'partition table' $F/system.screen | tr '\n' ';')"; }
}
# the Xiaomi Pad 5's one-zip install (r6): bootS = the zip's boot_b.img, zeros up to its last 512 KiB, which hold the
# table from before (as the root does); dtboS zeros; bootS and dtboS as they were before the first run, whole, in the
# root; every other partition but userdata (now linux), the one PRE existing made and the harness's metadata
# untouched: the other slot, vendor_boot_a (the recovery), vbmeta and misc among them; the last two lines on the screen
# "VibeOS is written ..." and "The tablet now restarts into VibeOS.", no fastboot step; a held first run stopped as
# step 1 of 2, without "ERROR"
nabu_full() {
	local BB RP RS TB GB ch n last f w t	# (GH: the table's sha256, for fagain too)
	BB=$(unzip -p $DEVZIP boot_b.img | wc -c)
	RP=$(p $PBOOT) RS=$(psize $PBOOT); TB=$((RS / 4096 - 128))
	same $RP boot_b.img $BB && [ -z "$(sudo -n head -c $((RS - 524288)) $RP | tail -c +$((BB + 1)) | tr -d '\000' | head -c 1)" ] &&
		ok "boot$S = the zip's boot_b.img ($BB bytes), zeros up to its last 512 KiB" || bad "boot$S"
	[ -z "$(sudo -n cat $(p $PDTBO) | tr -d '\000' | head -c 1)" ] && ok "dtbo$S: zeros ($(psize $PDTBO) bytes)" || bad "dtbo$S not cleared"
	ch=; for n in $PNS; do
		[ -n "${BEFORE[$n]:-}" ] || continue
		case $n in $PBOOT|$PDTBO|$PMETA|$PUD|$PNEW) continue ;; esac
		[ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || ch="$ch $n"
	done
	[ -z "$ch" ] && ok "every other partition untouched (the other slot, vendor_boot_a, vbmeta; misc; super; the per-unit ones)" || bad "partitions changed:$ch"
	last=$(sed -n 's/^ui_print *//p' $F/system.screen | grep -v -e '^ *$' -e '^script succeeded: result was' | tail -n 1)	# (the updater's own last line)
	[ "$last" = "The tablet now restarts into VibeOS." ] && ok "the last line on the screen: $last" || bad "the last line on the screen: '$last'"
	sed -n 's/^ui_print *//p' $F/system.screen | grep -qx 'VibeOS is written. Login: user, password 147147.' &&
		! sed -n 's/^ui_print *//p' $F/system.screen | grep -q '^Done\.' && ok "'VibeOS is written. Login: user, password 147147.', no 'Done.'" ||
		bad "the screen says Done, or not 'VibeOS is written'"
	! grep -q -i 'fastboot set_active\|restarts into fastboot' $F/system.screen && ok "no fastboot step" || bad "the screen still has a fastboot step"
	grep -qx 'TEST: here recovery would restart' $F/system.screen || grep -q 'TEST: here recovery would restart' $F/system.err &&
		ok "it restarts (reboot in the updater-script)" || bad "no restart at the end"
	# bootS and dtboS from before the first run, whole, and their record
	for f in boot dtbo; do
		n=$PBOOT; [ $f = boot ] || n=$PDTBO
		w=$(rcat /var/lib/vibeos/install/$f$S-before.img | sha256sum | cut -d' ' -f1)
		[ "$w" = "${BEFOREW[$n]}" ] && [ "$(rmode /var/lib/vibeos/install/$f$S-before.img)" = 644 ] &&
			ok "in the root: /var/lib/vibeos/install/$f$S-before.img, $f$S as it was before (whole, sha256 $(echo $w | cut -c1-16)...)" ||
			bad "in the root: $f$S-before.img missing or not $f$S as it was ($(echo $w | cut -c1-16) vs $(echo ${BEFOREW[$n]} | cut -c1-16))"
	done
	rcat /var/lib/vibeos/install/boot-dtbo-before.txt > $F/boot-dtbo-before.txt
	[ "$(grep -v '^#' $F/boot-dtbo-before.txt | tr '\n' ';')" = "slot ${S#_};boot$S $(psize $PBOOT) ${BEFOREW[$PBOOT]};dtbo$S $(psize $PDTBO) ${BEFOREW[$PDTBO]};" ] &&
		ok "boot-dtbo-before.txt: slot ${S#_}, boot$S and dtbo$S, their sizes and sha256" || bad "boot-dtbo-before.txt: $(grep -v '^#' $F/boot-dtbo-before.txt | tr '\n' ';')"
	if [ -n "${HELD:-}" ]; then
		t=$(sed -n 's/^ui_print *//p' $F/held.screen)
		echo "$t" | grep -q '^Step 1 of 2 is done (not an error): .*In TWRP tap Reboot, then Bootloader;.*tap Advanced, ADB Sideload, and sideload the same zip' &&
			ok "the held run: 'Step 1 of 2 is done (not an error)', Reboot, Bootloader, ADB Sideload" || bad "the held run's screen: $(echo "$t" | tail -n 2 | tr '\n' ';')"
		echo "$t" | grep -q '^ERROR: Step 1' && bad "the held run says ERROR" || ok "the held run's stop without ERROR"
		grep -qx 'again=1' $F/vibeos-held.prop && ok "the held run: again=1" || bad "the held run: no again=1"
		grep -q "^# (a second run: the first run's copy of the partition table was taken out of boot$S's copy again;" $F/boot-dtbo-before.txt &&
			ok "the second run: boot$S's copy made again from the first run's record" || bad "the second run: boot-dtbo-before.txt does not say the copy was made again"
	fi
	[ -s $F/gpt-orig.bin ] || { echo "  (no table from before to keep)"; NOTABLE=1; return 0; }
	GH=$(sha256sum < $F/gpt-orig.bin | cut -d' ' -f1) GB=$(stat -c %s $F/gpt-orig.bin)
	sudo -n dd if=$RP bs=4096 skip=$TB count=1 status=none | tr -d '\000' > $F/gpt-stash.txt
	sudo -n dd if=$RP bs=4096 skip=$((TB + 1)) count=$(((GB + 4095) / 4096)) status=none | head -c $GB > $F/gpt-stash.bin
	[ "$(head -n 1 $F/gpt-stash.txt)" = "VIBEOS-GPT-BEFORE 1" ] && grep -qx END $F/gpt-stash.txt &&
		[ "$(grep -E '^(disk|sector|primary|backup|bytes|sha256) ' $F/gpt-stash.txt | tr '\n' ';')" = "disk $L;sector 4096;primary 0 $GT0;backup $((DS - GT1)) $GT1;bytes $GB;sha256 $GH;" ] &&
		cmp -s $F/gpt-stash.bin $F/gpt-orig.bin &&
		ok "the last 512 KiB of boot$S: the table from before (sectors 0-$((GT0 - 1)) and $((DS - GT1))-$((DS - 1)), $GB bytes, sha256 $(echo $GH | cut -c1-16)...) and its txt" ||
		bad "the last 512 KiB of boot$S: $(grep -v '^#' $F/gpt-stash.txt | head -n 8 | tr '\n' ';')"
	# (the text block carries one more line after END: boot's sha from before, for a second run)
	sed -n '1,/^END$/p' $F/gpt-stash.txt > $F/gpt-stash-txt.txt
	cmp -s <(rcat /var/lib/vibeos/install/gpt-before.bin) $F/gpt-orig.bin && cmp -s <(rcat /var/lib/vibeos/install/gpt-before.txt) $F/gpt-stash-txt.txt &&
		[ "$(rmode /var/lib/vibeos/install/gpt-before.bin)" = 644 ] && ok "in the root: /var/lib/vibeos/install/gpt-before.bin and .txt, the same" ||
		bad "in the root: /var/lib/vibeos/install/gpt-before.* missing or not the same"
	n=system; [ -z "${HELD:-}" ] || n=held
	sed -n 's/^ui_print *//p' $F/$n.screen | grep -q "The partition table as it is now is kept (sha256 $(echo $GH | cut -c1-16)\.\.\.), for the way back: INSTALL-nabu.txt" &&
		ok "the screen ($n): the table kept, its sha256, INSTALL-nabu.txt" || bad "the screen ($n): $(grep -i 'partition table' $F/$n.screen | tr '\n' ';')"
	[ -z "${HELD:-}" ] || { sed -n 's/^ui_print *//p' $F/system.screen | grep -q "The partition table from before VibeOS is still kept in the end of boot$S (sha256 $(echo $GH | cut -c1-16)\.\.\.)" &&
		ok "the run after the restart: the table from before found at the end of boot$S" || bad "after the restart: $(grep -i 'partition table' $F/system.screen | tr '\n' ';')"; }
}
# the boot pieces
same() { [ "$(sudo -n head -c $3 $1 | sha256sum)" = "$(unzip -p $DEVZIP $2 | head -c $3 | sha256sum)" ]; }
if [ "$DRC" = 0 ]; then
	case $DEVICE in
	s10e|s20)
		if [ $DEVICE = s10e ] && [ -n "$FULL" ]; then
			# the one-zip install: BOOT = U-Boot, the rest zeros; LineageOS recovery stays in RECOVERY
			same $(p $PBOOT) $UBI 4194304 && [ -z "$(sudo -n tail -c +$((4194304 + 1)) $(p $PBOOT) | tr -d '\000' | head -c 1)" ] &&
				ok "boot = U-Boot ($UBI, 4 MiB), the rest zeros" || bad "boot"
			[ "$(sumof $(p $PREC))" = "${BEFORE[$PREC]}" ] && ok "recovery (LineageOS recovery) untouched" || bad "recovery changed"
			ch=; for n in $PNS; do
				[ -n "${BEFORE[$n]:-}" ] || continue
				case $n in $PBOOT|$PUP|$PMETA|$PUD|$PNEW) continue ;; esac
				[ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || ch="$ch $n"
			done
			[ -z "$ch" ] && ok "every other partition untouched" || bad "partitions changed:$ch"
		elif [ $DEVICE = s10e ]; then
			same $(p $PREC) uboot.img 4194304 && ok "recovery = U-Boot" || bad "recovery"
			if [ $MODE = whole ] || [ $PRE = wholed ]; then same $(p $PBOOT) uboot.img 4194304 && ok "boot = U-Boot (no Android)" || bad "boot"
			else [ "$(sumof $(p $PBOOT))" = "${BEFORE[$PBOOT]}" ] && ok "boot (Android's) untouched" || bad "boot changed"; fi
		else
			# the S20: BOOT = the zip's boot image (U-Boot and the kernel), the rest of BOOT zeros; LineageOS Recovery
			# stays in RECOVERY; nothing else of the table changes but userdata (now vibeos), up_param and the
			# harness's metadata
			BB=$(unzip -p $DEVZIP boot.img | wc -c)
			same $(p $PBOOT) boot.img $BB && [ -z "$(sudo -n tail -c +$((BB + 1)) $(p $PBOOT) | tr -d '\000' | head -c 1)" ] &&
				ok "boot = the zip's boot.img ($BB bytes), the rest zeros" || bad "boot"
			[ "$(sumof $(p $PREC))" = "${BEFORE[$PREC]}" ] && ok "recovery (LineageOS Recovery) untouched" || bad "recovery changed"
			ch=; for n in $PNS; do
				[ -n "${BEFORE[$n]:-}" ] || continue
				case $n in $PBOOT|$PUP|$PMETA|$PUD|$PNEW) continue ;; esac
				[ "$(sumof $(p $n))" = "${BEFORE[$n]}" ] || ch="$ch $n"
			done
			[ -z "$ch" ] && ok "every other partition untouched" || bad "partitions changed:$ch"
		fi
		# up_param, byte for byte: the zip's three pictures in, every other one, the order and the last KiB as before;
		# an up_param that had them already is not written at all
		sudo -n dd if=$(p $PUP) of=$UPA bs=1M status=none
		pics() { local k=0 j; for j in logo.jpg svb_orange.jpg booting_warning.jpg; do
			[ "$(tar -xOf $1 $j 2>/dev/null | sha256sum)" = "$(unzip -p $DEVZIP boot-logo/$j | sha256sum)" ] && k=$((k + 1)); done; echo $k; }
		if [ -n "${ZT_UBOOT:-}" ]; then
			# the S10 and S10+: the S10e's pictures are the wrong size, so up_param stays as the phone had it
			cmp -s $UPB $UPA && ok "up_param: not written (the S10 and S10+ keep their own pictures)" || bad "up_param was written"
		elif [ "$(pics $UPB)" = 3 ]; then
			cmp -s $UPB $UPA && ok "up_param: Debian's pictures already, nothing written" || bad "up_param written although it had them"
		else
			[ "$(pics $UPA)" = 3 ] && ok "up_param: logo.jpg, svb_orange.jpg and booting_warning.jpg are the zip's" ||
				bad "up_param: $(pics $UPA) of the zip's 3 pictures"
			o=$(tar -tf $UPB | grep -v -x -e logo.jpg -e svb_orange.jpg -e booting_warning.jpg | while read -r m; do
				[ "$(tar -xOf $UPB "$m" | sha256sum)" = "$(tar -xOf $UPA "$m" | sha256sum)" ] || echo "$m"; done | wc -l)
			[ "$o" = 0 ] && [ "$(tar -tf $UPB)" = "$(tar -tf $UPA)" ] &&
				ok "up_param: the other $(($(tar -tf $UPB | wc -l) - 3)) pictures and the order kept" || bad "up_param: $o other pictures changed, or the order"
			[ "$(tail -c 1024 $UPB | sha256sum)" = "$(tail -c 1024 $UPA | sha256sum)" ] && ok "up_param: its last KiB kept" || bad "up_param: its last KiB changed"
		fi ;;
	s5e)
		RB=$(unzip -p $DEVZIP recovery.img | wc -c)
		same $(p $PREC) recovery.img $RB && ok "recovery = U-Boot + LineageOS recovery + Linux ($RB bytes)" || bad "recovery"
		[ "$(sudo -n dd if=$(p $PMISC) bs=32 count=1 status=none | tr -d '\000')" = boot-recovery ] && ok "misc: boot-recovery (keepmisc)" || bad "misc"
		[ -n "$FULL" ] && s5e_full ;;
	nabu) nabu_full ;;
	esac
fi
# AGAIN="KEYS": a second recovery session on this disk, the system zip alone, as when the device zip is left out or
# stops. After an image install its extent list at the end of recovery must be gone (the Tab S5e's initramfs would
# map the old file's blocks, Android's now), the rest of recovery as the device zip wrote it. TAIL_OUT=FILE: recovery's
# last 512 KiB after it, for init-test.sh (INIT_RECOVERY_TAIL)
if [ -n "${AGAIN:-}" ]; then
	AGAIN=$(echo "$AGAIN" | tr '_,' '  ')
	echo "---- again: the system zip alone, keys [$AGAIN ]"
	RP=$(p $PREC); n=$(cat /sys/class/block/$(basename $RP)/size)
	tail512() { sudo -n dd if=$RP bs=512 skip=$((n - 1024)) count=1024 status=none; }
	HAD=; [ "$(tail512 | head -c 14 | tr -d '\000')" = GTS4LV-EXTENTS ] && HAD=1
	B15=$(sudo -n head -c $((n * 512 - 524288)) $RP | sha256sum)
	B19=$(sumof $(p $PMISC))
	sudo -n cp $R/tmp/vibeos.prop $F/vibeos-1.prop 2>/dev/null
	sudo -n umount $R/tmp
	sudo -n mount -t tmpfs -o size=3g,mode=1777 tmpfs $R/tmp; sudo -n chown $(id -u):$(id -g) $R/tmp
	unzip -p $SYSZIP META-INF/com/google/android/update-binary > $R/tmp/update-binary; chmod 755 $R/tmp/update-binary
	new_session
	: > $R/t/keys; for k in $AGAIN; do echo $k >> $R/t/keys; done
	binds
	run sys.zip system2; SRC2=$?
	for k in $(inchroot); do bad "again: left a process: $(tr '\0' ' ' < /proc/$k/cmdline)"; sudo -n kill -9 $k; done
	[ $SRC2 != 0 ] || vmcheck again $F/system2.err
	unbinds
	[ $SRC2 = 0 ] && ok "again: system zip succeeded" || bad "again: system zip failed: $(grep '^error=' $R/tmp/vibeos.prop)"
	[ -z "$(cat $R/t/keys)" ] && ok "again: every key was read" || bad "again: keys left over: $(cat $R/t/keys | tr '\n' ' ')"
	echo "  again prop: $(tr '\n' ' ' < $R/tmp/vibeos.prop)"
	grep -i -E '([0-9a-f]{2}:){5}[0-9a-f]{2}|imei|serial' $F/system2.screen && bad "again: an identifier on the screen" || true
	sudo -n blockdev --flushbufs $L
	if [ -n "$HAD" ]; then
		[ -z "$(tail512 | tr -d '\000' | head -c 1)" ] && ok "again: the extent list at the end of recovery is gone" || bad "again: an extent list is still at the end of recovery"
		grep -q "extent list cleared" $F/system2.screen && ok "again: the screen says so" || bad "again: the screen does not say the extent list was cleared"
	else
		echo "  (again: there was no extent list in recovery)"
	fi
	[ "$(sudo -n head -c $((n * 512 - 524288)) $RP | sha256sum)" = "$B15" ] && ok "again: the rest of recovery untouched" || bad "again: recovery changed before its last 512 KiB"
	[ "$(sumof $(p $PMISC))" = "$B19" ] && ok "again: misc untouched" || bad "again: misc changed"
	for n2 in $EFSN; do [ "$(sumof $(p $n2))" = "${BEFORE[$n2]}" ] || bad "again: partition $n2 (efs/sec_efs/radio) changed"; done
	if [ "$(prop kind)" = image ]; then
		mkdir -p $F/m2; sudo -n mount -o ro $(p $PUD) $F/m2 && {
			IF=$F/m2/lost+found/vibeos/rootfs.img
			sudo -n lsattr $IF 2>/dev/null | cut -d' ' -f1 | grep -q i && ok "again: the new image file is pinned" || bad "again: no pinned image file"
			RD2=$(sudo -n losetup -f --show -r $IF) && { LBL=$(sudo -n blkid -o value -s LABEL $RD2); sudo -n losetup -d $RD2; }
			[ "${LBL:-}" = vibeos ] && ok "again: the new image's label vibeos" || bad "again: the new image's label '${LBL:-}'"
			sudo -n umount $F/m2; }
	fi
	[ -z "${TAIL_OUT:-}" ] || { tail512 > "$TAIL_OUT" && echo "  (recovery's last 512 KiB in $TAIL_OUT)"; }
fi
# NEWDEV=ZIP: a second session on this disk, the device zip ZIP alone, as on a phone already on VibeOS whose files
# must stay. First a file in /home/user and a NetworkManager connection go into the root; after ZIP they must be as
# they were (with installed-to and system-image), the root must hold ZIP's payload (files compared byte for byte, the
# S10e's initramfs among them) and its debs, and the boot pieces must be ZIP's
open_rd() {	# TAG: the root as the device sees it, in RD
	RD=
	case $KIND in
	part) RD=$(p $($HOST $HSS show $D | awk -v n=$RN '$6==n{print $1}')) ;;
	image)
		local RP=$(p $PREC) n
		n=$(cat /sys/class/block/$(basename $RP)/size)
		sudo -n dd if=$RP bs=512 skip=$((n - 1024)) count=1024 status=none | tr -d '\000' > $F/tail-$1.txt
		[ "$(head -n1 $F/tail-$1.txt)" = "GTS4LV-EXTENTS 1" ] && grep -qx END $F/tail-$1.txt || return 1
		sed '1d;/^END$/d' $F/tail-$1.txt | awk -v d=$(p $PUD) 'BEGIN{s=0} {printf "%d %d linear %s %d\n", s, $3/512, d, $2/512; s+=$3/512}' |
			sudo -n dmsetup create $VTT && RD=/dev/mapper/$VTT ;;
	esac
	[ -n "$RD" ]
}
close_rd() { [ $KIND != image ] || sudo -n dmsetup remove $VTT; sudo -n blockdev --flushbufs $(p $PUD) 2>/dev/null; sudo -n blockdev --flushbufs $L; }
marks() {	# the planted files and two of the system's, with owner, mode and content, from the root mounted at $F/mr
	sudo -n sh -c "cd $F/mr && for f in home/user/vibeos-test-marker etc/NetworkManager/system-connections/vibeos-test.nmconnection \
		etc/vibeos/installed-to etc/vibeos/system-image; do echo \"\$f \$(stat -c '%u:%g %a' \$f) \$(sha256sum < \$f | cut -d' ' -f1)\"; done"
}
if [ -n "${NEWDEV:-}" ]; then
	echo "---- newdev: $(basename $NEWDEV) alone, over the system the first session installed"
	mkdir -p $F/mr
	if [ "$DRC" != 0 ] || ! open_rd before; then
		bad "newdev: no installed system to start from"
	elif ! sudo -n mount -t ext4 $RD $F/mr; then
		bad "newdev: cannot mount the root"; close_rd
	else
		echo "vibeos test file $$" | sudo -n tee $F/mr/home/user/vibeos-test-marker > /dev/null
		sudo -n chown 1000:1000 $F/mr/home/user/vibeos-test-marker; sudo -n chmod 600 $F/mr/home/user/vibeos-test-marker
		printf '[connection]\nid=vibeos-test\ntype=wifi\n\n[wifi]\nssid=vibeos-test\n' |
			sudo -n tee $F/mr/etc/NetworkManager/system-connections/vibeos-test.nmconnection > /dev/null
		sudo -n chmod 600 $F/mr/etc/NetworkManager/system-connections/vibeos-test.nmconnection
		marks > $F/marks-before.txt
		sudo -n umount $F/mr; close_rd
		echo "  planted: $(cut -d' ' -f1 $F/marks-before.txt | head -n 2 | tr '\n' ' ')"
		sudo -n cp $R/tmp/vibeos.prop $F/vibeos-1.prop 2>/dev/null
		sudo -n umount $R/tmp
		sudo -n mount -t tmpfs -o size=3g,mode=1777 tmpfs $R/tmp; sudo -n chown $(id -u):$(id -g) $R/tmp
		unzip -p $NEWDEV META-INF/com/google/android/update-binary > $R/tmp/update-binary; chmod 755 $R/tmp/update-binary
		: > $R/t/keys
		new_session
		prep_dev $NEWDEV dev2
		binds
		run dev2.zip device2; DRC2=$?
		for k in $(inchroot); do case "$(tr '\0' ' ' < /proc/$k/cmdline)" in *vibeos-km-run*) ;; *) bad "newdev: left a process: $(tr '\0' ' ' < /proc/$k/cmdline)" ;; esac; sudo -n kill -9 $k; done
		unbinds
		[ $DRC2 = 0 ] && ok "newdev: the device zip alone succeeded" || bad "newdev: device zip failed: $(grep '^error=' $R/tmp/vibeos.prop)"
		[ $DRC2 != 0 ] || data_free "newdev: after the device zip" strict
		echo "  newdev prop: $(tr '\n' ' ' < $R/tmp/vibeos.prop)"
		grep -i -E '([0-9a-f]{2}:){5}[0-9a-f]{2}|imei|serial' $F/device2.screen && bad "newdev: an identifier on the screen" || true
		[ "$(sudo -n dd if=$(p $PMISC) bs=32 count=1 status=none | tr -d '\000')" = "$( [ $DEVICE = s5e ] && echo boot-recovery)" ] ||
			bad "newdev: misc: '$(sudo -n dd if=$(p $PMISC) bs=32 count=1 status=none | tr -d '\000')'"
		for n2 in $EFSN; do [ "$(sumof $(p $n2))" = "${BEFORE[$n2]}" ] || bad "newdev: partition $n2 (efs/sec_efs/radio) changed"; done
		if [ $DRC2 = 0 ] && open_rd after && sudo -n mount -o ro -t ext4 $RD $F/mr; then
			marks > $F/marks-after.txt; sudo -n umount $F/mr
			cmp -s $F/marks-before.txt $F/marks-after.txt && ok "newdev: the user's file and NetworkManager connection kept (owner, mode, content), installed-to and system-image too" ||
				bad "newdev: $(diff $F/marks-before.txt $F/marks-after.txt | tr '\n' ' ')"
			sudo -n e2fsck -fn $RD > $F/fsck2.log 2>&1 && ok "newdev: e2fsck -fn clean" || bad "newdev: e2fsck: $(tail -n 3 $F/fsck2.log)"
			DD=$(sudo -n debugfs -R "ls /var/lib/vibeos/device/debs" $RD 2>/dev/null | tr -s ' ' '\n' | grep '\.deb$' | sort | tr '\n' ' ')
			WANT=$(unzip -Z1 $NEWDEV | sed -n 's|^debs/\(.*\.deb\)$|\1|p' | sort | tr '\n' ' ')
			[ "$DD" = "$WANT" ] && ok "newdev: the new zip's debs for the next boot: $(echo $DD | grep -o 'vibeos-device-[^ ]*')" || bad "newdev: debs '$DD' want '$WANT'"
			for d in $DD; do [ "$(sudo -n debugfs -R "cat /var/lib/vibeos/device/debs/$d" $RD 2>/dev/null | sha256sum)" = "$(unzip -p $NEWDEV debs/$d | sha256sum)" ] || bad "newdev: $d differs"; done
			# the payload's regular files: 30 at random, and the S10e's initramfs, compared byte for byte
			unzip -p $NEWDEV payload.tar > $F/newpayload.tar
			{ python3 -I - $F/newpayload.tar <<'EOF'
import hashlib, random, sys, tarfile
t = tarfile.open(sys.argv[1])
regs = [m for m in t.getmembers() if m.isreg() and ' ' not in m.name]
pick = random.Random(1).sample(regs, min(30, len(regs))) + [m for m in regs if m.name == './boot/s10e/initramfs.cpio.gz']
for m in pick:
    print(hashlib.sha256(t.extractfile(m).read()).hexdigest(), m.name[1:])
EOF
			} > $F/newpayload.sums
			miss=0; for x in $(cut -d' ' -f2 $F/newpayload.sums); do
				[ "$(sudo -n debugfs -R "cat $x" $RD 2>/dev/null | sha256sum | cut -d' ' -f1)" = "$(grep " $x\$" $F/newpayload.sums | head -n1 | cut -d' ' -f1)" ] ||
					{ miss=$((miss + 1)); echo "    differs: $x"; }
			done
			[ $miss = 0 ] && ok "newdev: the payload's files are the new zip's ($(wc -l < $F/newpayload.sums) compared)" || bad "newdev: $miss payload files not the new zip's"
			if [ $DEVICE = s10e ]; then
				I_OLD=$(unzip -p $DEVZIP payload.tar | tar -xO ./boot/s10e/initramfs.cpio.gz | sha256sum | cut -c1-16)
				I_NEW=$(grep ' /boot/s10e/initramfs.cpio.gz$' $F/newpayload.sums | cut -c1-16)
				[ "$I_OLD" != "$I_NEW" ] && ok "newdev: the root's initramfs is the new zip's ($I_NEW, was $I_OLD)" ||
					echo "  (newdev: the two zips' initramfs are the same: $I_NEW)"
			fi
			rm -f $F/newpayload.tar
			[ "$(sudo -n debugfs -R "cat /etc/vibeos/device" $RD 2>/dev/null)" = "device=$DEVICE" ] && ok "newdev: /etc/vibeos/device" || bad "newdev: /etc/vibeos/device"
			close_rd
			[ $KIND != image ] || { cmp -s $F/tail-before.txt $F/tail-after.txt && ok "newdev: the extent list the same (the same file)" || bad "newdev: the extent list changed"; }
		else
			bad "newdev: the root does not open or mount after it"
		fi
		case $DEVICE in
		s10e) DEVZIP=$NEWDEV same $(p $PREC) uboot.img 4194304 && ok "newdev: recovery = the new zip's U-Boot" || bad "newdev: recovery" ;;
		s20) BB=$(unzip -p $NEWDEV boot.img | wc -c)
			DEVZIP=$NEWDEV same $(p $PBOOT) boot.img $BB && ok "newdev: boot = the new zip's boot.img" || bad "newdev: boot"
			[ "$(sumof $(p $PREC))" = "${BEFORE[$PREC]}" ] && ok "newdev: recovery (LineageOS Recovery) untouched" || bad "newdev: recovery changed" ;;
		s5e) RB=$(unzip -p $NEWDEV recovery.img | wc -c)
			DEVZIP=$NEWDEV same $(p $PREC) recovery.img $RB && ok "newdev: recovery = the new zip's U-Boot + LineageOS recovery + Linux" || bad "newdev: recovery"
			[ "$(unzip -p $NEWDEV recovery.img | sha256sum)" != "$(unzip -p $DEVZIP recovery.img | sha256sum)" ] && ok "newdev: (its recovery.img differs from the first zip's: the new init)" ;;
		esac
	fi
fi
# FAGAIN: the same one-zip install again, over the VibeOS the first session installed (the user's files planted
# first must be gone, the partition the same)
if [ -n "${FAGAIN:-}" ]; then
	echo "---- fagain: the same zip again, over the VibeOS the first session installed"
	mkdir -p $F/mr
	if [ "$DRC" != 0 ] || ! open_rd before; then
		bad "fagain: no installed system to start from"
	elif ! sudo -n mount -t ext4 $RD $F/mr; then
		bad "fagain: cannot mount the root"; close_rd
	else
		echo "vibeos test file $$" | sudo -n tee $F/mr/home/user/vibeos-test-marker > /dev/null
		printf '[connection]\nid=vibeos-test\ntype=wifi\n\n[wifi]\nssid=vibeos-test\n' |
			sudo -n tee $F/mr/etc/NetworkManager/system-connections/vibeos-test.nmconnection > /dev/null
		sudo -n umount $F/mr; close_rd
		echo "  planted: home/user/vibeos-test-marker, a NetworkManager connection"
		SHOW1=$($HOST $HSS show $D)
		BOOT1=$(sumof $(p $PBOOT) 64) REC1=$(sumof $(p $PREC) 80)
		restart first
		run sys.zip system2; SRC2=$?
		for k in $(inchroot); do bad "fagain: left a process: $(tr '\0' ' ' < /proc/$k/cmdline)"; sudo -n kill -9 $k; done
		[ $SRC2 != 0 ] || vmcheck fagain $F/system2.err
		unbinds
		unhold
		[ $SRC2 = 0 ] && ok "fagain: succeeded" || bad "fagain: failed: $(grep '^error=' $R/tmp/vibeos.prop)"
		echo "  fagain prop: $(tr '\n' ' ' < $R/tmp/vibeos.prop)"
		grep -q -E 'Volume Up/Down|Power: choose' $F/system2.screen && bad "fagain: a question on the screen" || ok "fagain: no question asked"
		FM=existing; [ "$MODE" != inplace ] || FM=inplace	# (the Tab S5e: userdata labelled gts4lv_root, inplace again)
		[ "$(prop mode)" = $FM ] && ok "fagain: mode $FM ($(prop name))" || bad "fagain: mode $(prop mode), want $FM"
		sudo -n blockdev --flushbufs $L
		[ "$($HOST $HSS show $D)" = "$SHOW1" ] && ok "fagain: the table as the first session left it" || bad "fagain: the table changed"
		for n2 in $EFSN; do [ "$(sumof $(p $n2))" = "${BEFORE[$n2]}" ] || bad "fagain: partition $n2 (efs/sec_efs/radio) changed"; done
		if [ $TABLE = s5e ]; then
			[ "$(sumof $(p $PREC) 80)" = "$REC1" ] && ok "fagain: recovery as the first session wrote it (the whole partition, the table's copy too)" || bad "fagain: recovery differs"
			grep -q 'LineageOS recovery and Linux in recovery: there already' $F/system2.screen && ok "fagain: the screen says recovery was there already" ||
				bad "fagain: recovery written again: $(grep 'Linux to recovery' $F/system2.screen)"
			[ -z "${GH:-}" ] || { grep -q "still kept in the end of recovery (sha256 $(echo $GH | cut -c1-16)" $F/system2.screen &&
				ok "fagain: the table from before found at the end of recovery" || bad "fagain: $(grep -i 'partition table' $F/system2.screen | tr '\n' ';')"; }
		elif [ $TABLE = nabu ]; then
			[ "$(sumof $(p $PREC))" = "${BEFORE[$PREC]}" ] && ok "fagain: vendor_boot_a (LineageOS's recovery) untouched" || bad "fagain: vendor_boot_a changed"
			[ -z "${GH:-}" ] || { grep -q "still kept in the end of boot$S (sha256 $(echo $GH | cut -c1-16)" $F/system2.screen &&
				ok "fagain: the table from before found at the end of boot$S" || bad "fagain: $(grep -i 'partition table' $F/system2.screen | tr '\n' ';')"; }
			grep -q "boot$S holds a VibeOS kernel already: no Android boot image there to keep" $F/system2.screen &&
				ok "fagain: boot$S's VibeOS kernel not kept as Android's" || bad "fagain: no word that boot$S holds VibeOS's kernel"
		else
			[ "$(sumof $(p $PREC))" = "${BEFORE[$PREC]}" ] && ok "fagain: recovery untouched" || bad "fagain: recovery changed"
		fi
		[ "$(sumof $(p $PBOOT) 64)" = "$BOOT1" ] && ok "fagain: boot as the first session wrote it" || bad "fagain: boot differs"
		if open_rd after; then
			sudo -n e2fsck -fn $RD > $F/fsck2.log 2>&1 && ok "fagain: e2fsck -fn clean" || bad "fagain: e2fsck: $(tail -n 3 $F/fsck2.log)"
			[ "$(sudo -n blkid -o value -s LABEL $RD)" = $RLBL ] && [ "$(rcat /etc/fstab | grep -c "^LABEL=$RLBL[[:space:]]")" = 1 ] &&
				ok "fagain: the root labelled $RLBL, its fstab by that label" || bad "fagain: label '$(sudo -n blkid -o value -s LABEL $RD)', want $RLBL"
			# (said, not failed: a reinstall over VibeOS finds VibeOS's kernel in bootS and keeps no copy of it; the
			# first install's copy of Android's bootS and dtboS went with the old root)
			[ $TABLE != nabu ] || { rstat /var/lib/vibeos/install/boot$S-before.img | grep -q '^Inode:' && echo "  (fagain: boot$S-before.img in the root)" ||
				echo "  (fagain: NOTE no boot$S-before.img in the root any more: the first install's copy of Android's boot$S went with the old root)"; }
			for f in /home/user/vibeos-test-marker /etc/NetworkManager/system-connections/vibeos-test.nmconnection; do
				sudo -n debugfs -R "stat $f" $RD 2>/dev/null | grep -q '^Inode:' && bad "fagain: $f is still there" || ok "fagain: $f gone"
			done
			DD=$(sudo -n debugfs -R "ls /var/lib/vibeos/device/debs" $RD 2>/dev/null | tr -s ' ' '\n' | grep '\.deb$' | sort | tr '\n' ' ')
			WANT=$(unzip -Z1 $DEVZIP | sed -n 's|^debs/\(.*\.deb\)$|\1|p' | sort | tr '\n' ' ')
			[ "$DD" = "$WANT" ] && ok "fagain: debs for the first boot: $(echo $DD | wc -w)" || bad "fagain: debs '$DD' want '$WANT'"
			[ "$(sudo -n debugfs -R "cat /etc/vibeos/device" $RD 2>/dev/null)" = "device=$DEVICE" ] && ok "fagain: /etc/vibeos/device" || bad "fagain: /etc/vibeos/device"
			close_rd
		else
			bad "fagain: the root does not open after it"
		fi
	fi
fi
# ---- the way back (the Tab S5e's one-zip, PRE fresh; the Xiaomi Pad 5's): INSTALL-s5e.txt's GOING BACK, steps 2b to
# 4 (INSTALL-nabu.txt's alike, from boot_b), as adb shell runs them, with recovery's own toybox in its chroot: the copy
# read from the end of recovery (boot_b) (blockdev, dd, tr), its sha256 checked, then its two dd lines, must put the
# table back byte for byte as it was before session 1. WBACK: it came to its verdict (an error in a word of the block
# would leave it without one, silently). NOTABLE: the case keeps no table from before (s5e_full, nabu_full), so it
# has no way back to check
WBACK=
if [ -n "$GPN" ] && [ "${DRC:-}" = 0 ] && [ -s $F/gpt-stash.txt ]; then
	L1=$(grep '^dd ' $F/gpt-stash.txt | sed -n 1p) L2=$(grep '^dd ' $F/gpt-stash.txt | sed -n 2p)
	TB=$(($(psize $GPP) / 4096 - 128)) GB=$(stat -c %s $F/gpt-orig.bin)
	if [ "$(grep -c '^dd ' $F/gpt-stash.txt)" = 2 ] && [ "$L1" = "dd if=/tmp/gpt-before.bin of=$L bs=$SSZ count=$GT0 conv=notrunc,fsync" ] &&
		[ "$L2" = "dd if=/tmp/gpt-before.bin of=$L bs=$SSZ skip=$GT0 seek=$((DS - GT1)) count=$GT1 conv=notrunc,fsync" ]; then
		# the host's checks let go of the disk (unhold), and its re-read gave every partition a new minor: the
		# nodes made again and the disk held, as at a session's start
		vtblk; hold
		binds
		sudo -n chroot $R /system/bin/sh -c "cd /tmp && rm -f gpt-before.bin gpt-before.txt && R=/t/by-name/$GPN &&
			B=\$(( \$(blockdev --getsize64 \$R) / 4096 - 128 )) && echo B=\$B &&
			dd if=\$R bs=4096 skip=\$B count=1 | tr -d '\\000' > gpt-before.txt && grep -q '^VIBEOS-GPT-BEFORE 1' gpt-before.txt &&
			dd if=\$R of=gpt-before.bin bs=$SSZ skip=\$(( (B + 1) * 4096 / $SSZ )) count=$((GB / SSZ)) &&
			[ \"\$(sha256sum < gpt-before.bin | cut -d' ' -f1)\" = \"\$(grep '^sha256 ' gpt-before.txt | cut -d' ' -f2)\" ] && echo sha-ok &&
			$L1 && $L2" > $F/gpt-back.log 2>&1; GRC=$?
		unbinds; unhold
		sudo -n blockdev --flushbufs $L
		{ dd if=$D bs=$SSZ count=$GT0 status=none; dd if=$D bs=$SSZ skip=$((DS - GT1)) count=$GT1 status=none; } | cmp -s - $F/gpt-orig.bin &&
			[ $GRC = 0 ] && [ "$($HOST $HSS show $D)" = "$SHOW0" ] && /usr/sbin/sfdisk --verify $D > $F/verify-back.txt 2>&1 &&
			grep -qx "B=$TB" $F/gpt-back.log && grep -qx sha-ok $F/gpt-back.log &&
			ok "the way back: the copy read from $GPN's block $TB as INSTALL-$DEVICE.txt says ($((GB / SSZ)) sectors, sha256 the same), its two dd lines put the table back byte for byte (userdata #$PUD again; sfdisk --verify)" ||
			bad "the way back: rc $GRC, $(tr '\n' ' ' < $F/gpt-back.log) $(diff <(echo "$SHOW0") <($HOST $HSS show $D) | tr '\n' ' ')"
		WBACK=1
	else
		bad "the way back: the copy's dd lines are not the ones expected: '$L1' '$L2'"; WBACK=1
	fi
fi
[ -z "$GPN" ] || [ "${DRC:-}" != 0 ] || [ -n "$WBACK" ] || [ -n "$NOTABLE" ] || bad "the way back did not come to a verdict (no copy of the table read, or an error in the harness)"
echo "== $FAILS failures"
[ $FAILS = 0 ]
