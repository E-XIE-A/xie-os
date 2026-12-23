// xie_efi.c - XIE UEFI loader (BOOTX64.EFI).
// What it does, in order:
//   1. finds the FAT drive it was started from and reads \XIE\kernel64.bin, \XIE\programs.bin and \XIE\font.bin
//   2. asks the firmware for a graphics mode of at least 1440x900 (32 bits per pixel, blue-green-red order)
//   3. leaves the firmware ("ExitBootServices")
//   4. runs a small trampoline that copies the kernel to 0x210000, the programs to 0x3E0000 and the font to 0x6000,
//      writes the screen record at 0x5F00 (the same one the BIOS loader writes), drops back to 32-bit mode and jumps
//      to the kernel. From there XIE boots exactly as it does from the BIOS loader.
typedef unsigned long long u64; typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
typedef u64 UINTN; typedef u64 EFI_STATUS; typedef void* HANDLE; typedef u16 CHAR16;
typedef struct { u32 a; u16 b, c; u8 d[8]; } GUID;
typedef struct { u64 sig; u32 rev, hsize, crc, res; } THDR;
typedef struct { void* reset; EFI_STATUS (*out)(void*, CHAR16*); } CONOUT;
typedef struct {
    THDR hdr; CHAR16* vendor; u32 fwrev; HANDLE cin_h; void* cin; HANDLE cout_h; CONOUT* cout; HANDLE err_h; void* err;
    void* rt; void** bs; UINTN ntab; void* tab;
} SYSTAB;
// boot services are used by slot number (see the UEFI specification)
#define BS_ALLOC_PAGES 2
#define BS_GET_MMAP 4
#define BS_EXIT_BS 26
#define BS_OPEN_PROTOCOL 32
#define BS_LOCATE_PROTOCOL 37
typedef EFI_STATUS (*FN_ALLOC)(u32 type, u32 mem, UINTN pages, u64* addr);
typedef EFI_STATUS (*FN_MMAP)(UINTN* size, void* map, UINTN* key, UINTN* dsize, u32* dver);
typedef EFI_STATUS (*FN_EXIT)(HANDLE img, UINTN key);
typedef EFI_STATUS (*FN_OPEN)(HANDLE h, GUID* g, void** iface, HANDLE agent, HANDLE ctl, u32 attr);
typedef EFI_STATUS (*FN_LOCATE)(GUID* g, void* reg, void** iface);
static const GUID G_LOADED = { 0x5B1B31A1, 0x9562, 0x11d2, { 0x8E,0x3F,0x00,0xA0,0xC9,0x69,0x72,0x3B } };
static const GUID G_SFS    = { 0x964E5B22, 0x6459, 0x11D2, { 0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B } };
static const GUID G_GOP    = { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96,0xFB,0x7A,0xDE,0xD0,0x80,0x51,0x6A } };
typedef struct { u64 rev; EFI_STATUS (*open_volume)(void*, void**); } SFS;
typedef struct { u64 rev; EFI_STATUS (*open)(void*, void**, CHAR16*, u64, u64); EFI_STATUS (*close)(void*); void* del;
                 EFI_STATUS (*read)(void*, UINTN*, void*); } EFILE;
typedef struct { u32 ver, hres, vres, fmt; u32 mask[4]; u32 ppsl; } GINFO;
typedef struct { u32 max, mode; GINFO* info; UINTN isize; u64 fb, fbsize; } GMODE;
typedef struct { EFI_STATUS (*query)(void*, u32, UINTN*, GINFO**); EFI_STATUS (*set)(void*, u32); void* blt; GMODE* mode; } GOP;

static SYSTAB* ST; static void** BS;
static void say(const char* s) {
    CHAR16 b[2]; for (; *s; s++) { if (*s == '\n') { b[0] = '\r'; b[1] = 0; ST->cout->out(ST->cout, b); } b[0] = (u8)*s; b[1] = 0; ST->cout->out(ST->cout, b); }
}
static void sayn(u64 v) { char t[24]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = '0' + v % 10; v /= 10; } char o[25]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; say(o); }
static void sayh(u64 v) { const char* h = "0123456789ABCDEF"; char o[19]; o[0]='0'; o[1]='x'; for (int i = 0; i < 16; i++) o[2+i] = h[(v >> (60 - i*4)) & 15]; o[18]=0; say(o); }
static void hang(const char* why) { say("\nXIE loader stopped: "); say(why); say("\n"); for (;;) __asm__ volatile ("hlt"); }
// A plain start-up picture: black screen with a big XIE in grey (grey looks the same in either pixel order). Drawn right before the
// kernel takes over, so the screen is not left showing loader text while the kernel starts. Put a file \XIE\verbose.txt on the stick to
// skip it and keep the loader text (useful when something does not start).
static void splash(u64 lfb, u32 pitch, u32 w, u32 h) {
    volatile u32* base = (volatile u32*)lfb; u32 ps = pitch / 4;
    for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) base[y * ps + x] = 0x00101010;
    static const u8 glyph[3][7] = { { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F }, { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } };
    u32 s = h / 36; if (s < 4) s = 4;
    u32 x0 = (w - 17 * s) / 2, y0 = (h - 7 * s) / 2 - 2 * s;
    for (int g = 0; g < 3; g++) for (int r = 0; r < 7; r++) for (int c = 0; c < 5; c++)
        if (glyph[g][r] & (0x10 >> c))
            for (u32 dy = 0; dy < s; dy++) for (u32 dx = 0; dx < s; dx++) base[(y0 + r * s + dy) * ps + x0 + (g * 6 + c) * s + dx] = 0x00D0D0D0;
    u32 by = y0 + 7 * s + 3 * s, bw = 17 * s;                                    // a thin line under the letters
    for (u32 dy = 0; dy < 3; dy++) for (u32 dx = 0; dx < bw; dx++) base[(by + dy) * ps + x0 + dx] = 0x00606060;
}

static EFI_STATUS read_file(void* root, const char* name, void* buf, UINTN max, UINTN* got) {
    CHAR16 w[40]; int i = 0; for (; name[i] && i < 38; i++) w[i] = (u8)name[i]; w[i] = 0;
    EFILE* f = 0; EFI_STATUS s = ((EFILE*)root)->open(root, (void**)&f, w, 1, 0);
    if (s) return s;
    UINTN n = max; s = f->read(f, &n, buf); f->close(f); *got = n; return s;
}

// ---- the trampoline: position independent, copied to a page below 4 GB; parameters at +0x800, GDT at +0x900 ----
__asm__(
".text\n.globl tramp_start\n.globl tramp_end\n.intel_syntax noprefix\n"
"tramp_start:\n"
"  cli\n"
"  lea rbx, [rip + tramp_start]\n"
"  mov rsi, [rbx + 0x800]\n   mov rdi, 0x210000\n   mov rcx, [rbx + 0x808]\n   cld\n   rep movsb\n"       // kernel
"  mov rsi, [rbx + 0x810]\n   mov rdi, 0x3E0000\n   mov rcx, [rbx + 0x818]\n   rep movsb\n"                 // programs
"  mov rsi, [rbx + 0x820]\n   mov rdi, 0x6000\n   mov rcx, 4096\n   rep movsb\n"                           // font
"  mov dword ptr [0x5F00], 0x21455856\n"
"  mov rax, [rbx + 0x828]\n   mov [0x5F04], eax\n   shr rax, 32\n   mov [0x5F0C], eax\n"                 // screen record: address (low, high)
"  mov rax, [rbx + 0x830]\n   mov [0x5F08], eax\n"                                                   // bytes per row
"  mov rax, [rbx + 0x838]\n   mov [0x5F10], eax\n   shr rax, 32\n   mov [0x5F14], eax\n"                 // width, height
"  mov rax, [rbx + 0x840]\n   mov [0x5F18], eax\n   mov dword ptr [0x5F1C], 0x32524353\n"                // flags, "SCR2" = these fields are valid
"  mov rax, [rbx + 0x848]\n   mov [0x5F20], eax\n   shr rax, 32\n   mov [0x5F24], eax\n"                 // where the ACPI tables start (0 = unknown)
"  lgdt [rbx + 0x940]\n"
"  lea rax, [rip + code32]\n"
"  push 0x08\n  push rax\n  retfq\n"
".code32\n"
"code32:\n"
"  mov ax, 0x10\n  mov ds, ax\n  mov es, ax\n  mov ss, ax\n  mov fs, ax\n  mov gs, ax\n"
// PCID must be off BEFORE paging is switched off (the CPU refuses the other order)
"  mov eax, cr4\n  and eax, 0xFFFDFFFF\n  mov cr4, eax\n"
"  mov eax, cr0\n  and eax, 0x7FFFFFFF\n  mov cr0, eax\n"
"  mov ecx, 0xC0000080\n  rdmsr\n  and eax, 0xFFFFFEFF\n  wrmsr\n"
"  mov esp, 0x3F0000\n  mov eax, 0x210000\n  jmp eax\n"
".code64\n"
"tramp_end:\n"
".att_syntax prefix\n");
extern u8 tramp_start[], tramp_end[];

static void copy(void* d, const void* s, UINTN n) { u8* a = d; const u8* b = s; while (n--) *a++ = *b++; }

EFI_STATUS efi_main(HANDLE image, SYSTAB* st) {
    ST = st; BS = (void**)st->bs; u64 *bsraw = (u64*)st->bs; (void)bsraw;
    BS = (void**)((u8*)st->bs + 24);
    FN_ALLOC alloc = (FN_ALLOC)BS[BS_ALLOC_PAGES]; FN_MMAP getmap = (FN_MMAP)BS[BS_GET_MMAP]; FN_EXIT xit = (FN_EXIT)BS[BS_EXIT_BS];
    FN_OPEN openp = (FN_OPEN)BS[BS_OPEN_PROTOCOL]; FN_LOCATE locate = (FN_LOCATE)BS[BS_LOCATE_PROTOCOL];
    say("XIE UEFI loader\n");
    // keep the places the kernel needs free of our own buffers
    u64 a;
    int warn = 0;
    a = 0x200000; if (alloc(2, 2, 0x400, &a)) warn |= 1;              // 2 MB .. 6 MB: kernel, programs, stack
    a = 0x5000;   if (alloc(2, 2, 3, &a)) warn |= 2;                  // 0x5000..0x7FFF: screen record and font
    // 1. files
    u8* lo = 0; void* img = 0;
    if (openp(image, (GUID*)&G_LOADED, (void**)&lo, image, 0, 1)) hang("no loaded-image protocol");
    HANDLE dev = *(HANDLE*)(lo + 24);
    SFS* sfs = 0; if (openp(dev, (GUID*)&G_SFS, (void**)&sfs, image, 0, 1)) hang("the start-up drive is not FAT");
    void* root = 0; if (sfs->open_volume(sfs, &root)) hang("cannot open the drive");
    u64 kb = 0, pb = 0, fb = 0; (void)img;
    kb = 0x7FFFFFFF; if (alloc(1, 2, 0x300, &kb)) hang("out of memory (kernel)");     // 3 MB: kernel buffer (max 1.9 MB)
    pb = 0x7FFFFFFF; if (alloc(1, 2, 8, &pb)) hang("out of memory (programs)");
    fb = 0x7FFFFFFF; if (alloc(1, 2, 2, &fb)) hang("out of memory (font)");
    UINTN klen = 0, plen = 0, flen = 0;
    if (read_file(root, "XIE\\kernel64.bin", (void*)kb, 0x300000, &klen) || klen < 4096) hang("cannot read \\XIE\\kernel64.bin");
    if (read_file(root, "XIE\\programs.bin", (void*)pb, 0x8000, &plen) || plen == 0) hang("cannot read \\XIE\\programs.bin");
    if (read_file(root, "XIE\\font.bin", (void*)fb, 0x2000, &flen) || flen < 4096) hang("cannot read \\XIE\\font.bin");
    say("kernel bytes: "); sayn(klen); say("\n");
    // 2. graphics
    GOP* gop = 0; if (locate((GUID*)&G_GOP, 0, (void**)&gop)) hang("no graphics output");
    // The desktop is drawn at 1440x900. Best: exactly that. Next: the smallest bigger mode (the desktop sits in the middle).
    // Last: the biggest smaller mode, e.g. 1366x768 on many laptops (the kernel shrinks the picture to fit).
    // Pixels may be blue-green-red (fmt 1) or red-green-blue (fmt 0); the kernel swaps them if needed.
    u32 best = 0xFFFFFFFF, small = 0xFFFFFFFF; u64 bestarea = ~0ULL, smallarea = 0;
    for (u32 m = 0; m < gop->mode->max; m++) {
        UINTN sz; GINFO* gi = 0; if (gop->query(gop, m, &sz, &gi)) continue;
        if (gi->fmt > 1 || gi->hres > 4096 || gi->vres > 4096) continue;
        u64 ar = (u64)gi->hres * gi->vres;
        if (gi->hres >= 1440 && gi->vres >= 900) { if (ar < bestarea) { bestarea = ar; best = m; } }
        else if (gi->hres >= 800 && gi->vres >= 600 && ar > smallarea) { smallarea = ar; small = m; }
    }
    if (best == 0xFFFFFFFF) best = small;
#ifdef XIE_TEST_W
    // test builds only (never in the real loader): force one size, to try how the kernel handles screens of other sizes
    for (u32 m = 0; m < gop->mode->max; m++) { UINTN sz; GINFO* gi = 0; if (!gop->query(gop, m, &sz, &gi) && gi->hres == XIE_TEST_W && gi->vres == XIE_TEST_H) best = m; }
#endif
    if (best == 0xFFFFFFFF) hang("no usable graphics mode (needs at least 800x600, 32-bit pixels)");
    if (gop->set(gop, best)) hang("the graphics mode could not be set");
    u64 lfb = gop->mode->fb; u32 pitch = gop->mode->info->ppsl * 4;
    u64 size = (u64)gop->mode->info->hres | ((u64)gop->mode->info->vres << 32), flags = gop->mode->info->fmt == 0 ? 1 : 0;
    say("screen "); sayn(gop->mode->info->hres); say("x"); sayn(gop->mode->info->vres); say("\n");
    say("screen memory at "); sayh(lfb); say(lfb >= 0x100000000ULL ? " (above 4 GB)\n" : "\n");
    if (warn) { say("note: the firmware did not give us the usual low memory ("); sayn(warn); say("). Trying anyway.\n"); ((EFI_STATUS(*)(UINTN))BS[28])(4000000); }
    if (!warn) { u8 vtmp[16]; UINTN vlen = 0; if (read_file(root, "XIE\\verbose.txt", vtmp, 16, &vlen)) splash(lfb, pitch, (u32)gop->mode->info->hres, (u32)gop->mode->info->vres); }
    // 3. the trampoline page and its parameters
    u64 t = 0xFFFFFFFF; if (alloc(1, 2, 1, &t)) hang("out of memory (trampoline)");
    u8* tp = (u8*)t; for (int i = 0; i < 4096; i++) tp[i] = 0;
    copy(tp, tramp_start, (UINTN)(tramp_end - tramp_start));
    u64* par = (u64*)(tp + 0x800);
    par[0] = kb; par[1] = (klen + 7) & ~7ULL; par[2] = pb; par[3] = (plen + 7) & ~7ULL; par[4] = fb; par[5] = lfb; par[6] = pitch; par[7] = size; par[8] = flags;
    // ACPI: the firmware's description of the hardware (the kernel reads it to find touchpads and such). Prefer ACPI 2.0, else 1.0.
    par[9] = 0;
    for (UINTN i = 0; i < st->ntab; i++) {
        const u8* e = (const u8*)st->tab + i * 24; const GUID* g = (const GUID*)e; u64 p = *(const u64*)(e + 16);
        if (g->a == 0x8868E871 && g->b == 0xE4F1 && g->c == 0x11D3) par[9] = p;
        else if (g->a == 0xEB9D2D30 && g->b == 0x2D88 && g->c == 0x11D3 && !par[9]) par[9] = p;
    }
    u64* gdt = (u64*)(tp + 0x900); gdt[0] = 0; gdt[1] = 0x00cf9a000000ffffULL; gdt[2] = 0x00cf92000000ffffULL;
    u8* gp = tp + 0x940; *(u16*)gp = 23; *(u64*)(gp + 2) = (u64)(tp + 0x900);
    // 4. leave the firmware
    UINTN msz = 0, key = 0, dsz = 0; u32 dv = 0; static u8 mm[65536];
    for (int tries = 0; tries < 8; tries++) {
        msz = sizeof(mm); if (getmap(&msz, mm, &key, &dsz, &dv)) continue;
        if (!xit(image, key)) break;
    }
    ((void (*)(void))tp)();
    for (;;) __asm__ volatile ("hlt");
    return 0;
}
