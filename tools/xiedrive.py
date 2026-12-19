#!/usr/bin/env python3
"""XIE drive tool: makes and fills the FAT32 drive that XIE (and Windows) can read.

The drive is a normal FAT32 volume inside a "fixed VHD" file (a raw disk image + a 512-byte footer):
  * XIE reads and writes it (it is the second QEMU data drive).
  * Windows can mount it: double-click the .vhd in File Explorer (or Disk Management -> Action -> Attach VHD),
    copy files in and out like on a USB stick, then eject it BEFORE starting XIE.

    python tools/xiedrive.py create xie-drive.vhd --size 256         make a new empty 256 MB drive
    python tools/xiedrive.py add xie-drive.vhd photo.jpg /Pictures   copy a file into a folder (folder is created if missing)
    python tools/xiedrive.py ls xie-drive.vhd /Music                 list a folder
Used as a library by pack_media.py:  from xiedrive import Drive
"""
import argparse, os, struct, sys, time

SECTOR = 512
PART_START = 2048                     # the partition starts at 1 MB (the usual alignment)


def _vhd_footer(size_bytes):
    """Footer of a fixed VHD (Microsoft's Virtual Hard Disk format, version 1.0)."""
    total = size_bytes // SECTOR
    if total > 65535 * 16 * 255:
        total = 65535 * 16 * 255
    if total >= 65535 * 16 * 63:
        spt, heads, cth = 255, 16, total // 255
    else:
        spt = 17; cth = total // spt; heads = (cth + 1023) // 1024
        if heads < 4: heads = 4
        if cth >= heads * 1024 or heads > 16:
            spt = 31; heads = 16; cth = total // spt
        if cth >= heads * 1024:
            spt = 63; heads = 16; cth = total // spt
    cyl = cth // heads
    stamp = int(time.time()) - 946684800          # seconds since 2000-01-01
    f = bytearray(512)
    f[0:8] = b"conectix"
    struct.pack_into(">I", f, 8, 2)
    struct.pack_into(">I", f, 12, 0x00010000)
    struct.pack_into(">Q", f, 16, 0xFFFFFFFFFFFFFFFF)
    struct.pack_into(">I", f, 24, stamp)
    f[28:32] = b"xie "
    struct.pack_into(">I", f, 32, 0x00010000)
    f[36:40] = b"Wi2k"
    struct.pack_into(">Q", f, 40, size_bytes)
    struct.pack_into(">Q", f, 48, size_bytes)
    struct.pack_into(">HBB", f, 56, cyl, heads, spt)
    struct.pack_into(">I", f, 60, 2)              # disk type 2 = fixed
    f[68:84] = os.urandom(16)
    struct.pack_into(">I", f, 64, (~sum(f)) & 0xFFFFFFFF)
    return bytes(f)


def _short_ok(name):
    base, dot, ext = name.partition(".")
    ok = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789$%'-_@~`!(){}^#&")
    return (name == name.upper() and 1 <= len(base) <= 8 and len(ext) <= 3 and "." not in ext
            and all(c in ok for c in base + ext) and name.count(".") <= 1)


def _lfn_checksum(short11):
    s = 0
    for c in short11:
        s = (((s & 1) << 7) + (s >> 1) + c) & 0xFF
    return s


class Drive:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "r+b")
        mbr = self._rd(0, 512)
        self.base = struct.unpack_from("<I", mbr, 446 + 8)[0] * SECTOR
        bs = self._rd(self.base, 512)
        (self.bps, self.spc, self.reserved, self.nfats) = struct.unpack_from("<HBHB", bs, 11)
        self.total = struct.unpack_from("<I", bs, 32)[0]
        self.fatsz = struct.unpack_from("<I", bs, 36)[0]
        self.root = struct.unpack_from("<I", bs, 44)[0]
        self.fat_off = self.base + self.reserved * SECTOR
        self.data_off = self.fat_off + self.nfats * self.fatsz * SECTOR
        self.clusters = (self.total - self.reserved - self.nfats * self.fatsz) // self.spc
        self.csize = self.spc * SECTOR
        self.fat = bytearray(self._rd(self.fat_off, self.fatsz * SECTOR))
        self.hint = 3

    # ---- raw access ----
    def _rd(self, off, n):
        self.f.seek(off); return self.f.read(n)

    def _wr(self, off, data):
        self.f.seek(off); self.f.write(data)

    def close(self):
        free = sum(1 for c in range(2, self.clusters + 2) if self.get(c) == 0)
        for off in (1, 7):                                   # FSInfo sector and its backup: free cluster count + next free hint
            self._wr(self.base + off * SECTOR + 488, struct.pack("<II", free, self.hint))
        for i in range(self.nfats):
            self._wr(self.fat_off + i * self.fatsz * SECTOR, bytes(self.fat))
        self.f.close()

    # ---- FAT ----
    def get(self, c): return struct.unpack_from("<I", self.fat, c * 4)[0] & 0x0FFFFFFF
    def put(self, c, v): struct.pack_into("<I", self.fat, c * 4, v)

    def alloc(self):
        for c in list(range(self.hint, self.clusters + 2)) + list(range(2, self.hint)):
            if self.get(c) == 0:
                self.put(c, 0x0FFFFFFF); self.hint = c + 1
                return c
        raise SystemExit("drive is full - make it bigger with: create --size MB")

    def chain(self, c):
        out = []
        while 2 <= c < 0x0FFFFFF8:
            out.append(c); c = self.get(c)
        return out

    def coff(self, c): return self.data_off + (c - 2) * self.csize

    # ---- directories ----
    def read_dir_bytes(self, c):
        return b"".join(self._rd(self.coff(x), self.csize) for x in self.chain(c))

    def list_dir(self, c):
        data = self.read_dir_bytes(c)
        out, lfn = [], []
        for i in range(0, len(data), 32):
            e = data[i:i + 32]
            if e[0] == 0: break
            if e[0] == 0xE5: lfn = []; continue
            if e[11] == 0x0F:
                lfn.append(e); continue
            if e[11] & 0x08: lfn = []; continue
            if lfn:
                chars = b""
                for l in reversed(lfn):
                    chars += l[1:11] + l[14:26] + l[28:32]
                name = chars.decode("utf-16le", "ignore").split("\0")[0]
            else:
                name = (e[0:8].decode("latin-1").rstrip() + ("." + e[8:11].decode("latin-1").rstrip() if e[8:11].strip() else ""))
            lfn = []
            cl = struct.unpack_from("<H", e, 20)[0] << 16 | struct.unpack_from("<H", e, 26)[0]
            out.append((name, bool(e[11] & 0x10), cl, struct.unpack_from("<I", e, 28)[0]))
        return out

    def find(self, c, name):
        for n, d, cl, sz in self.list_dir(c):
            if n.lower() == name.lower():
                return (n, d, cl, sz)
        return None

    def add_entry(self, dir_c, name, is_dir, first, size):
        nm = name
        short = None
        if _short_ok(nm):
            b, _, e = nm.partition(".")
            short = b.ljust(8).encode() + e.ljust(3).encode(); lfn_needed = False
        else:
            lfn_needed = True
            base, _, ext = nm.rpartition(".") if "." in nm else (nm, "", "")
            clean = lambda s: "".join(ch for ch in s.upper() if ch.isalnum() or ch in "$%'-_@~`!(){}^#&")
            b8, e3 = clean(base)[:6] or "FILE", clean(ext)[:3]
            existing = {n for n, *_ in self._short_names(dir_c)}
            k = 1
            while True:
                cand = ("%s~%d" % (b8, k)).ljust(8)[:8] + e3.ljust(3)
                if cand not in existing: break
                k += 1
            short = cand.encode()
        entries = []
        if lfn_needed:
            u = nm.encode("utf-16le") + b"\0\0"
            u = u.ljust(((len(u) + 25) // 26) * 26, b"\xff")
            chunks = [u[i:i + 26] for i in range(0, len(u), 26)]
            ck = _lfn_checksum(short)
            for idx in range(len(chunks) - 1, -1, -1):
                ch = chunks[idx]
                order = (idx + 1) | (0x40 if idx == len(chunks) - 1 else 0)
                entries.append(bytes([order]) + ch[0:10] + b"\x0f\x00" + bytes([ck]) + ch[10:22] + b"\x00\x00" + ch[22:26])
        t = time.localtime()
        dt = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
        tm = (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2)
        e = bytearray(32)
        e[0:11] = short; e[11] = 0x10 if is_dir else 0x20
        struct.pack_into("<HHHHHHHI", e, 14, tm, dt, dt, first >> 16, tm, dt, first & 0xFFFF, 0 if is_dir else size)
        entries.append(bytes(e))
        blob = b"".join(entries)
        # find room (free slots) in the directory, extend with a new cluster if needed
        chain = self.chain(dir_c)
        data = self.read_dir_bytes(dir_c)
        need = len(entries) * 32
        pos = 0
        while True:
            if pos + need > len(data):
                nc = self.alloc(); self.put(chain[-1], nc); chain.append(nc)
                self._wr(self.coff(nc), b"\0" * self.csize); data += b"\0" * self.csize
            if all(data[pos + i] in (0, 0xE5) for i in range(0, need, 32)):
                break
            pos += 32
        ci, off = divmod(pos, self.csize)
        if off + need > self.csize:                      # never split a name over two clusters: skip to the next cluster
            self._wr(self.coff(chain[ci]) + off, b"\xe5" + b"\0" * 31 if False else b"".join(b"\xe5" + b"\0" * 31 for _ in range((self.csize - off) // 32)))   # mark the unused tail "deleted" so a reader does not stop here
            pos = (ci + 1) * self.csize
            if pos + need > len(data):
                nc = self.alloc(); self.put(chain[-1], nc); chain.append(nc)
                self._wr(self.coff(nc), b"\0" * self.csize)
            ci, off = divmod(pos, self.csize)
        self._wr(self.coff(chain[ci]) + off, blob)

    def _short_names(self, c):
        data = self.read_dir_bytes(c)
        for i in range(0, len(data), 32):
            if data[i] == 0: break
            if data[i] != 0xE5 and data[i + 11] != 0x0F:
                yield (data[i:i + 8].decode("latin-1") + data[i + 8:i + 11].decode("latin-1"),)

    def mkdir(self, path):
        c = self.root
        for part in [p for p in path.split("/") if p]:
            hit = self.find(c, part)
            if hit:
                c = hit[2]; continue
            nc = self.alloc()
            self._wr(self.coff(nc), b"\0" * self.csize)
            self.add_entry(c, part, True, nc, 0)
            # "." and ".." entries
            t = time.localtime(); dt = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
            def ent(name, first):
                e = bytearray(32); e[0:11] = name; e[11] = 0x10
                struct.pack_into("<HHHHHHHI", e, 14, 0, dt, dt, first >> 16, 0, dt, first & 0xFFFF, 0)
                return bytes(e)
            self._wr(self.coff(nc), ent(b".          ", nc) + ent(b"..         ", 0 if c == self.root else c))
            c = nc
        return c

    def put_file(self, folder, name, src):
        """Copies a file (path on this computer, or bytes) into a folder of the drive."""
        dir_c = self.mkdir(folder)
        old = self.find(dir_c, name)
        if old and not old[1]:
            raise SystemExit("%s already exists in %s" % (name, folder))
        data_f = open(src, "rb") if isinstance(src, str) else None
        size = os.path.getsize(src) if isinstance(src, str) else len(src)
        first, prev, done = 0, 0, 0
        while done < size or (size == 0 and False):
            chunk = data_f.read(self.csize) if data_f else src[done:done + self.csize]
            c = self.alloc()
            if prev: self.put(prev, c)
            else: first = c
            self._wr(self.coff(c), chunk.ljust(self.csize, b"\0"))
            prev = c; done += len(chunk)
        if data_f: data_f.close()
        self.add_entry(dir_c, name, False, first, size)


def create(path, size_mb, label="XIE DRIVE"):
    total = size_mb * 1024 * 1024 // SECTOR
    part_sectors = total - PART_START
    spc = 1
    for s in (1, 2, 4, 8, 16, 32, 64):
        if (part_sectors - 32) // s >= 66000: spc = s
    # FAT size: iterate until it covers all clusters
    fatsz = 1
    while True:
        clusters = (part_sectors - 32 - 2 * fatsz) // spc
        need = ((clusters + 2) * 4 + 511) // 512
        if need <= fatsz: break
        fatsz = need
    if clusters < 65525:
        sys.exit("--size is too small (minimum about 34 MB)")
    img = open(path, "wb")
    img.truncate(total * SECTOR)
    mbr = bytearray(512)
    mbr[446:462] = struct.pack("<BBBBBBBBII", 0x80, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, PART_START, part_sectors)
    mbr[510:512] = b"\x55\xaa"
    img.seek(0); img.write(mbr)
    base = PART_START * SECTOR
    bs = bytearray(512)
    bs[0:3] = b"\xeb\x58\x90"; bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<HBHBHHBHHHII", bs, 11, 512, spc, 32, 2, 0, 0, 0xF8, 0, 63, 255, PART_START, part_sectors)
    struct.pack_into("<IHHIHH", bs, 36, fatsz, 0, 0, 2, 1, 6)
    bs[64] = 0x80; bs[66] = 0x29
    struct.pack_into("<I", bs, 67, int(time.time()) & 0xFFFFFFFF)
    bs[71:82] = label.ljust(11).encode(); bs[82:90] = b"FAT32   "
    bs[510:512] = b"\x55\xaa"
    fsi = bytearray(512)
    fsi[0:4] = b"RRaA"; fsi[484:488] = b"rrAa"
    struct.pack_into("<II", fsi, 488, 0xFFFFFFFF, 0xFFFFFFFF)
    fsi[508:512] = b"\x00\x00\x55\xaa"
    for off in (0, 6):
        img.seek(base + off * 512); img.write(bs)
        img.seek(base + (off + 1) * 512); img.write(fsi)
    fat = bytearray(fatsz * 512)
    struct.pack_into("<III", fat, 0, 0x0FFFFFF8, 0x0FFFFFFF, 0x0FFFFFFF)
    for i in range(2):
        img.seek(base + (32 + i * fatsz) * 512); img.write(fat)
    lab = bytearray(32); lab[0:11] = label.ljust(11).encode(); lab[11] = 0x08          # the volume label entry (Windows shows it as the drive name)
    img.seek(base + (32 + 2 * fatsz) * 512); img.write(lab)
    img.seek(total * SECTOR)
    img.write(_vhd_footer(total * SECTOR))
    img.close()
    print("made %s: %d MB, FAT32, %d bytes per cluster" % (path, size_mb, spc * 512))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("create"); c.add_argument("path"); c.add_argument("--size", type=int, default=256)
    a = sub.add_parser("add"); a.add_argument("path"); a.add_argument("file"); a.add_argument("folder", nargs="?", default="/")
    l = sub.add_parser("ls"); l.add_argument("path"); l.add_argument("folder", nargs="?", default="/")
    args = ap.parse_args()
    if args.cmd == "create":
        create(args.path, args.size)
    elif args.cmd == "add":
        d = Drive(args.path); d.put_file(args.folder, os.path.basename(args.file), args.file); d.close()
    else:
        d = Drive(args.path)
        c = d.mkdir(args.folder) if args.folder != "/" else d.root
        for n, isd, cl, sz in d.list_dir(c):
            print("%-5s %10d  %s" % ("<DIR>" if isd else "", sz, n))
        d.close()


if __name__ == "__main__":
    main()
