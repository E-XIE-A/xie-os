#!/usr/bin/env python3
"""Makes xie-stick.img: a disk image you write to a USB stick (Rufus in "DD image" mode, balenaEtcher, or dd). The stick then
boots XIE on a PC through UEFI and keeps your profile, settings and files on the stick itself.

    python tools/mkstick.py                      uses esp/ (from uefi/build_uefi.sh), disk.img (your profile) and xie-drive.vhd if present
    python tools/mkstick.py --size 1024          total image size in MB (default 1024; the data partition gets what is left)

Layout (MBR):  1 = EFI system partition, FAT32, 48 MB (loader, kernel)   2 = XIE system area, type 0xDA, 8 MB (profiles, settings)
               3 = FAT32 data partition (your files; this is what Files shows)
WARNING: writing the image erases everything on the stick.
"""
import argparse, os, shutil, struct, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xiedrive

SECTOR = 512
def payload(vhd):
    """The FAT32 partition inside a xiedrive .vhd file (without the MBR gap and the VHD footer)."""
    d = open(vhd, "rb"); mbr = d.read(512)
    start, size = struct.unpack_from("<II", mbr, 446 + 8)
    d.seek(start * SECTOR); data = bytearray(d.read(size * SECTOR)); d.close()
    return data, size

def set_hidden(part, start):
    for off in (0, 6 * SECTOR):
        struct.pack_into("<I", part, off + 28, start)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--size", type=int, default=1024); ap.add_argument("--out", default="xie-stick.img")
    ap.add_argument("--esp", default="esp"); ap.add_argument("--system", default="disk.img"); ap.add_argument("--data", default="xie-drive.vhd")
    a = ap.parse_args()
    if not os.path.exists(os.path.join(a.esp, "EFI", "BOOT", "BOOTX64.EFI")): sys.exit("esp/ is missing: run uefi/build_uefi.sh first")
    if not os.path.exists(a.system): sys.exit(a.system + " is missing")
    tmp = tempfile.mkdtemp()
    # 1. the ESP
    esp_mb = 48
    ev = os.path.join(tmp, "esp.vhd"); xiedrive.create(ev, esp_mb, label="XIE ESP")
    d = xiedrive.Drive(ev)
    for root, dirs, files in os.walk(a.esp):
        rel = os.path.relpath(root, a.esp).replace("\\", "/")
        folder = "/" if rel == "." else "/" + rel
        for f in files: d.put_file(folder, f, os.path.join(root, f))
    d.close()
    esp, esp_sec = payload(ev)
    # 2. system area
    sysdata = open(a.system, "rb").read()
    sys_sec = 16384                                                 # 8 MB
    if len(sysdata) > sys_sec * SECTOR: sys.exit("system disk image too big")
    sysdata = sysdata + bytes(sys_sec * SECTOR - len(sysdata))
    # 3. data partition
    p1, p2 = 2048, 2048 + esp_sec
    p3 = p2 + sys_sec
    total = a.size * 1024 * 1024 // SECTOR
    if os.path.exists(a.data):
        data, data_sec = payload(a.data)
        print("using your data drive", a.data)
    else:
        mb = max(40, (total - p3) * SECTOR // (1024 * 1024) - 2)
        dv = os.path.join(tmp, "data.vhd"); xiedrive.create(dv, mb); data, data_sec = payload(dv)
    total = max(total, p3 + data_sec + 8)
    set_hidden(esp, p1); set_hidden(data, p3)
    mbr = bytearray(512)
    mbr[446:462] = struct.pack("<BBBBBBBBII", 0x80, 0xFE, 0xFF, 0xFF, 0xEF, 0xFE, 0xFF, 0xFF, p1, esp_sec)
    mbr[462:478] = struct.pack("<BBBBBBBBII", 0x00, 0xFE, 0xFF, 0xFF, 0xDA, 0xFE, 0xFF, 0xFF, p2, sys_sec)
    mbr[478:494] = struct.pack("<BBBBBBBBII", 0x00, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, p3, data_sec)
    mbr[510:512] = b"\x55\xaa"
    with open(a.out, "wb") as f:
        f.truncate(total * SECTOR)
        f.seek(0); f.write(mbr)
        f.seek(p1 * SECTOR); f.write(esp)
        f.seek(p2 * SECTOR); f.write(sysdata)
        f.seek(p3 * SECTOR); f.write(data)
    shutil.rmtree(tmp)
    print("made %s (%d MB). Write it to a USB stick with Rufus (DD image mode) or balenaEtcher. This ERASES the stick." % (a.out, total * SECTOR // 1048576))

if __name__ == "__main__":
    main()
