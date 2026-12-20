#!/usr/bin/env python3
"""Makes xie-usb.img: ONE disk image holding XIE itself plus its FAT32 data drive. Write it to a USB stick and boot it on a PC,
or run it in QEMU with a single -drive.

    python tools/mkimage.py                       (uses os.img and xie-drive.vhd, writes xie-usb.img)
    python tools/mkimage.py --os os.img --drive xie-drive.vhd --out xie-usb.img

How it is laid out:  sector 0 = XIE boot sector + partition table, sectors 1..~800 = the kernel, and from sector 2048 the FAT32
partition (the same one Windows sees as a normal drive). Writing it to a USB stick: Rufus ("DD Image" mode), balenaEtcher or
`dd`; this ERASES the stick.
"""
import argparse, os, shutil, sys
ap = argparse.ArgumentParser()
ap.add_argument("--os", default="os.img")
ap.add_argument("--drive", default="xie-drive.vhd")
ap.add_argument("--out", default="xie-usb.img")
a = ap.parse_args()
osimg = open(a.os, "rb").read()
if len(osimg) > 2048 * 512:
    sys.exit("os.img is too big (%d bytes): the FAT partition starts at sector 2048" % len(osimg))
shutil.copyfile(a.drive, a.out)
with open(a.out, "r+b") as f:
    mbr = bytearray(f.read(512))
    if mbr[510:512] != b"\x55\xaa" or mbr[450] not in (0x0B, 0x0C):
        sys.exit("%s has no FAT32 partition in its first sector (make it with tools/xiedrive.py)" % a.drive)
    boot = bytearray(osimg[:512])
    boot[446:512] = mbr[446:512]                      # keep our boot code, take over the partition table
    f.seek(0); f.write(boot)
    f.seek(512); f.write(osimg[512:])
print("wrote %s (%d MB): boot XIE from it, or copy it to a USB stick" % (a.out, os.path.getsize(a.out) // 1048576))
