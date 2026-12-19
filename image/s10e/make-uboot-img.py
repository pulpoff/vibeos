#!/usr/bin/env python3
# make-uboot-img.py RECOVERY.IMG U-BOOT.BIN OUT.IMG [STUB]: the boot image a Galaxy S10, S10+ or S10e starts U-Boot
# from (BOOT in a one-zip install), the first 4 MiB of an Android boot image of header version 1:
#
#   header          LineageOS's recovery image for that phone (RECOVERY.IMG): S-Boot starts what it finds there as
#                   it starts LineageOS's own, so the header (addresses, OS version, command line) is that phone's;
#                   only the kernel and ramdisk sizes, the id and the recovery dtbo's offset change
#   kernel          U-Boot (U-BOOT.BIN, one binary for the three phones: it picks the devicetree itself)
#   ramdisk         a 109-byte stub (STUB, a gzipped cpio with a README: s10e/uboot-ramdisk.cpio.gz), the recovery's
#                   ramdisk is not needed
#   recovery dtbo   that phone's, the one in RECOVERY.IMG (S-Boot lays it over the devicetree it passes)
#
# The id field is left zero, as in the S10e images of 0.1.4.3 to 0.1.9 (the recovery they were made from had it zero
# too): S-Boot did not check it there. Run with -I. `make-uboot-img.py --check` makes the S10e's image of 0.1.8 again
# from its recovery, its U-Boot and the stub, and compares it to the shipped one (sha256 0077c4ce...).
#
# make-uboot-img.py --into OLD.IMG U-BOOT.BIN OUT.IMG: OLD.IMG (an image made as above) with only its U-Boot replaced,
# zero-padded to OLD's kernel size, which it must not exceed: header, stub and recovery dtbo stay where they were,
# byte for byte. The S10e's images since 2026-12-07 are made so from 0.1.8's (0077c4ce...): with the U-Boot of
# patches 0001-0007, 0009 and 0010 (s10e/build-uboot.sh) that is 6fc361a5..., the S10e's uboot.img since 0.2.4.
import hashlib
import struct
import sys

PAGE = 2048
LIMIT = 4 * 1024 * 1024


def pad(n, page=PAGE):
    return (n + page - 1) // page * page


def make(recovery, uboot, stub):
    if recovery[:8] != b'ANDROID!':
        raise SystemExit('RECOVERY.IMG is not an Android boot image')
    ks, ka, rs, ra, ss, sa, ta, page, ver = struct.unpack_from('<9I', recovery, 8)
    if ver != 1 or page != PAGE or ss != 0:
        raise SystemExit('RECOVERY.IMG: not header version 1 with 2048-byte pages and no second stage')
    dsize, doff, hsz = struct.unpack_from('<IQI', recovery, 1632)
    if hsz != 1648 or not dsize or doff + dsize > len(recovery):
        raise SystemExit('RECOVERY.IMG: no recovery dtbo')
    dtbo = recovery[doff:doff + dsize]
    kpos = PAGE
    rpos = kpos + pad(len(uboot))
    dpos = rpos + pad(len(stub))
    end = dpos + pad(len(dtbo))
    if end > LIMIT:
        raise SystemExit('the image (%d bytes) does not fit in 4 MiB' % end)
    out = bytearray(LIMIT)
    out[:PAGE] = recovery[:PAGE]
    struct.pack_into('<I', out, 8, len(uboot))
    struct.pack_into('<I', out, 16, len(stub))
    out[576:608] = bytes(32)
    struct.pack_into('<IQI', out, 1632, dsize, dpos, hsz)
    out[kpos:kpos + len(uboot)] = uboot
    out[rpos:rpos + len(stub)] = stub
    out[dpos:dpos + len(dtbo)] = dtbo
    return bytes(out)


def into(old, uboot):
    if old[:8] != b'ANDROID!' or len(old) != LIMIT:
        raise SystemExit('OLD.IMG is not a 4 MiB Android boot image')
    ks, page = struct.unpack_from('<I', old, 8)[0], struct.unpack_from('<I', old, 36)[0]
    if page != PAGE or len(uboot) > ks:
        raise SystemExit('U-Boot (%d bytes) is larger than OLD.IMG\'s kernel (%d)' % (len(uboot), ks))
    out = bytearray(old)
    out[PAGE:PAGE + ks] = uboot + bytes(ks - len(uboot))
    return bytes(out)


def main(argv):
    if argv[1:2] == ['--into'] and len(argv) == 5:
        new = into(open(argv[2], 'rb').read(), open(argv[3], 'rb').read())
        with open(argv[4], 'xb') as f:
            f.write(new)
        print('%s: %s, U-Boot of %s in %s' % (argv[4], hashlib.sha256(new).hexdigest()[:16], argv[3], argv[2]))
        return 0
    if argv[1:2] == ['--check']:
        # RECOVERY: the recovery the 0.1.8 image was made from; UBOOT: its U-Boot (the kernel of the shipped image)
        shipped = open(argv[2], 'rb').read()
        recovery = open(argv[3], 'rb').read()
        ks = struct.unpack_from('<I', shipped, 8)[0]
        rs = struct.unpack_from('<I', shipped, 16)[0]
        uboot = shipped[PAGE:PAGE + ks]
        stub = shipped[PAGE + pad(ks):PAGE + pad(ks) + rs]
        new = make(recovery, uboot, stub)
        ok = new == shipped
        print('shipped %s again from %s: %s' % (hashlib.sha256(shipped).hexdigest()[:8], argv[3], 'identical' if ok else 'DIFFERENT'))
        return 0 if ok else 1
    if len(argv) not in (4, 5):
        raise SystemExit(__doc__)
    recovery = open(argv[1], 'rb').read()
    uboot = open(argv[2], 'rb').read()
    stub = open(argv[4], 'rb').read() if len(argv) == 5 else None
    if stub is None:
        raise SystemExit('give the ramdisk stub as the fourth argument')
    new = make(recovery, uboot, stub)
    with open(argv[3], 'xb') as f:
        f.write(new)
    print('%s: %s, U-Boot %d bytes' % (argv[3], hashlib.sha256(new).hexdigest()[:16], len(uboot)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
