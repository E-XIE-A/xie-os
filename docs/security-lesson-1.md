# Security lesson 1: rings, paging, system calls

**What this step does:** programs started with `run hello`, `run countdown`, `run guess` and `run evil` in the Terminal no longer
run with full power. They run in **ring 3** (user mode), inside a small memory window, and can only ask the kernel for help
through one door (`int 0x80`). If a program does something forbidden, the CPU stops it, the kernel prints a message, and
XIE keeps running.

## How to run it

```
cd /mnt/c/XIE          # in WSL
bash build.sh          # builds everything (needs nasm + g++)
```
then in PowerShell: `.\run.ps1`, log on, open **Terminal** (Start menu), and try:

```
run hello          (a normal program: works)
run countdown      (a normal program that waits 5 seconds)
run evil           (then press 1 .. 8: each is an attack that must FAIL safely)
```
For the single-disk USB-style image: `python tools\mkimage.py` then `.\run-usb.ps1`.

---

## 1. The big idea: rings

An x86 CPU has 4 privilege levels called **rings**. XIE uses two:

| Ring | Name | Who runs there | What it may do |
|---|---|---|---|
| 0 | kernel mode | the kernel, drivers, (still) the GUI apps | everything: any memory, any port, any instruction |
| 3 | user mode | `hello`, `countdown`, `guess`, `evil` | only its own memory; no ports; no privileged instructions |

The CPU itself enforces this. A ring 3 program that tries something forbidden causes an **exception** (a "fault"), and control
jumps to the kernel. That is why this is real security and not just "please behave".

## 2. The GDT: telling the CPU what the rings are (`init_security()` in `kernel.cpp`)

The **Global Descriptor Table** is a list of "segments". In 32-bit flat mode every segment covers all memory, but each entry
still says *which ring* it belongs to. XIE's table has 6 entries (8 bytes each, selector = index x 8):

| Selector | Entry | Meaning |
|---|---|---|
| 0x00 | null | required, unused |
| 0x08 | kernel code | ring 0 code |
| 0x10 | kernel data | ring 0 data / stack |
| 0x1B | user code | ring 3 code (0x18 + 3: the "+3" is the requested ring) |
| 0x23 | user data | ring 3 data / stack (0x20 + 3) |
| 0x28 | TSS | the Task State Segment (below) |

Line by line:

```cpp
struct GdtEntry { ... } __attribute__((packed));
```
`struct` groups fields. `packed` tells the compiler "no padding between fields", because the CPU expects exactly 8 bytes.
`limit_low`/`base_low`/`base_mid`/`base_high` are pieces of the start address and size (the CPU splits them for historic
reasons). `access` holds: present bit, ring number, and type. `granularity` holds the top bits of the size and the flags
"size is counted in 4 KB units" and "32-bit".

```cpp
static void gdt_set(int i, unsigned int base, unsigned int limit, unsigned char access, unsigned char gran)
```
Fills entry number `i`: it chops `base` and `limit` into the pieces with shifts (`>> 16`, `>> 24`) and masks (`& 0xFF`).

```cpp
gdt_set(1, 0, 0xFFFFF, 0x9A, 0xCF);   // kernel code
gdt_set(2, 0, 0xFFFFF, 0x92, 0xCF);   // kernel data
gdt_set(3, 0, 0xFFFFF, 0xFA, 0xCF);   // user code
gdt_set(4, 0, 0xFFFFF, 0xF2, 0xCF);   // user data
```
Base 0 and limit 0xFFFFF x 4 KB = the whole 4 GB. The `access` byte: `0x9A` = binary `1001 1010`: present, ring 0 (bits 5-6 = 00),
code, readable. `0xFA` = `1111 1010`: the same but ring 3 (bits 5-6 = 11). `0x92`/`0xF2` are data segments (writable).
`0xCF` = 4 KB units + 32-bit + limit bits 16-19 = 0xF.

Then the table is loaded:

```cpp
asm volatile ("lgdt %0 \n ljmp $0x08, $1f \n 1: mov $0x10,%%ax \n mov %%ax,%%ds ... mov %%ax,%%ss" ...);
```
`lgdt` hands the CPU the table's address. `ljmp` ("far jump") reloads the code segment register CS with selector 0x08 (the only
way to change CS). `$1f` means "the label `1:` just below, going forward". Then `ds, es, fs, gs, ss` are reloaded with 0x10.

### The TSS and `ltr`

When a ring 3 program is interrupted, the CPU must switch to a **kernel stack** (ring 3's stack must not be trusted). The
**TSS** holds that stack address in `esp0` (and its segment `ss0 = 0x10`). We set `iomap = sizeof(Tss)`, which means "no I/O
permission bitmap", so ring 3 may use **no hardware ports at all**. `ltr` ("load task register") with 0x28 tells the CPU where
the TSS is. `enter_user` writes the real `esp0` each time a program starts.

## 3. Paging: the memory window (`build_page_tables()`)

**Paging** maps addresses through tables. Each page entry has flags: *present*, *writable*, and *user* (may ring 3 touch it?).
XIE uses an **identity map** (address X maps to X), so the kernel keeps working, but every page is **supervisor only** except:

```
0x400000 .. 0x41FFFF   (128 KB)  <- the ONLY memory a program may touch: its code + its stack
```
* Page directory at `0x3F8000`, two page tables at `0x3F9000` (0-4 MB) and `0x3FA000` (4-8 MB), all made at start-up.
* `pt0[i] = (i << 12) | 0x03` : entry i points to address `i x 4096`; `0x03` = present + writable (no user bit).
* `pt1[i] |= 0x04` for the first 32 pages: bit 2 is the **user bit**: that is the window.
* `pd[1] = PT1_ADDR | 0x07` : the directory entry needs the user bit too.
* Everything above 8 MB uses 4 MB "big pages" (`| 0x83` = present + writable + big page). Above 64 MB we also set `0x18`
  (cache-disable bits) because that area holds the screen memory and hardware.

Paging is **only turned on while a program runs** (in `enter_user`) and off again in `leave_user`. Why? The rest of XIE
(the BIOS-disk "thunk" that goes back to 16-bit real mode, for example) is written for paging off. Later steps will keep it on
all the time.

## 4. Starting a program: `run_program()` and `enter_user` (`kernel_sec.asm`)

1. `run_program` finds the program, **wipes the whole 128 KB window with zeros** (no leftovers from the last program), copies
   the 2 KB program to `0x400000`, remembers its name, and calls `enter_user(0x400000, 0x41FFF0)`.
2. `enter_user` (assembly, line by line):
   * `push ebp / ebx / esi / edi` and `mov [saved_esp], esp`: remember where we are. When the program ends, `leave_user`
     restores this and "returns" from `enter_user`.
   * `mov eax,[esp+20]`, `mov ebx,[esp+24]`: read the two C++ arguments off the stack (entry point, program stack top).
   * `mov [g_tss+4], esp`: TSS field `esp0` is at byte offset 4.
   * `cr4 |= 0x10`: turns on "big pages". `cr3 = 0x3F8000`: where the page directory is. `cr0 |= 0x80000000`: **paging on**.
   * Five `push`es build the frame that `iretd` expects: SS, ESP, EFLAGS, CS, EIP. We say `CS = 0x1B`, `SS = 0x23` (ring 3),
     `EFLAGS = 0x202` (interrupts on, IOPL 0), `EIP` = start of the program.
   * `mov ds/es/fs/gs, 0x23`, then `iretd`: "return from interrupt" into a different ring, which is how you *enter* ring 3.

## 5. System calls: the only door (`api.h`, `syscall_stub`, `syscall_handler`)

A program cannot call kernel functions (their pages are supervisor-only). It uses the instruction `int 0x80`. The IDT entry for
0x80 has type `0xEE` (the `E` = "ring 3 may use this gate"), unlike every other entry (`0x8E`).

* **Program side (`api.h`)**: `API::sys(number, argument)` loads `eax` = number and `ebx` = argument, runs `int $0x80`, reads
  the answer from `eax`. `print`, `put_char`, `read_key`, `print_number`, `get_ticks`, `set_color`, `exit` are 1-line wrappers
  (numbers 1, 2, 3, 4, 5, 6, 0). They are `static`, so the old source `api->print("hi")` still compiles.
* **`prog_entry.asm`**: calls `program_main`, then automatically does system call 0 (`exit`) when it returns.
* **`syscall_stub`**: `pushad` saves all registers into a block on the kernel stack, passes a pointer to it to C,
  `popad` restores them (so a changed saved `eax` becomes the return value), `iretd` goes back to ring 3.
* **`syscall_handler`** (`kernel.cpp`): `regs[7]` is the saved `eax` (number), `regs[4]` is `ebx` (argument).

### Never trust a pointer from user mode

`print(text)` receives an address chosen by the program. If the kernel just read it, a program could say "print the bytes at
address 0x10000" and leak kernel memory. So the handler checks **every byte's address** with `user_range_ok()`
(inside `0x400000-0x41FFFF`) before reading it, reads at most 4096 characters, and if the pointer is bad it kills the program
("gave the kernel a bad pointer"). This is the most common mistake in real kernels.

## 6. Exceptions: when a program misbehaves (`isr_common`, `exception_handler`)

The CPU has 32 built-in exceptions (divide by zero, invalid instruction, page fault = vector 14, general protection fault =
vector 13, ...). `kernel_sec.asm` creates 32 tiny stubs with a macro: some exceptions push an **error code**, the others do
not, so the stubs push a fake `0` to make the stack look the same. All jump to `isr_common`, which saves registers and calls
`exception_handler`.

* From ring 3 (`cs & 3 == 3`) while a program runs: `kill_user()` prints the red message (name, reason, address of the
  instruction, and for a page fault the forbidden address read from register **CR2**, and whether it was a read or write),
  then calls `leave_user(-1)`: paging off, kernel segments back, stack restored, `sti`, and `run_program` returns. The Terminal
  prompt comes back.
* From ring 0 (a bug in the kernel itself): `reboot_now()` (same behaviour as before: a restart instead of a hang).
* If the program's window is closed while it still runs, `kt_cleanup()` calls `paging_off()` so the rest of the desktop is not
  left running with paging on.

## 7. The attack list: `run evil`

| Key | Attempt | What stops it |
|---|---|---|
| 1 | write to kernel memory `0x10000` | page fault: page is supervisor-only |
| 2 | read the screen back buffer `0x2100000` | page fault |
| 3 | `cli` (turn off interrupts) | general protection fault (privileged instruction) |
| 4 | `hlt` (stop the CPU) | general protection fault |
| 5 | `in 0x60` (spy on the keyboard) | general protection fault (no I/O permission) |
| 6 | jump into the kernel at `0x10000` | page fault on the instruction fetch |
| 7 | give `print` a pointer into the kernel | kernel's pointer check |
| 8 | write just past its own window (`0x420000`) | page fault |

Test results (QEMU): all 8 are caught; after each, `run hello` still works and the desktop (Files, windows, disk) is fine.

## 8. The BIOS thunk fix (`rm_thunk.asm`)

The code that talks to the USB stick through the BIOS used to leave **its own 5-entry GDT** active when it returned, which
would have thrown away the ring 3 segments and the TSS. It now saves the kernel's GDT with `sgdt` at the start and restores it
with `lgdt` at the end, and it also saves CR0, clears the paging bit while it is in real mode, and puts it back afterwards (so
a disk read still works while a program is waiting for a key and the desktop is running with paging on).

## 9. What is NOT protected yet (be honest about it)

* The **GUI apps** (Files, Notepad, Paint, ...) are linked into the kernel and still run in **ring 0**. A bug in any of them is
  still a bug in the kernel. Moving apps to ring 3 needs a bigger system-call API (windows, files, drawing): step 2.
* Only **one** user program at a time, no separate address spaces per program yet (all use the same window).
* **No NX bit**: 32-bit non-PAE paging cannot mark pages "not executable", so data in the window can be executed. W^X needs PAE.
* No randomization (ASLR), the heap is at a fixed address, kernel pages are mapped while the program runs (but not accessible).
* No time limit: a program can loop forever (it can still be interrupted, but there is no scheduler preemption yet).
* The kernel itself has no stack canaries and no per-user permissions on files.

## 10. Roadmap

1. (this lesson) ring 3 + paging + syscalls + exceptions.
2. A real process abstraction: per-program page tables, several programs at once, syscalls for files, windows and drawing,
   then move the GUI apps to ring 3.
3. PAE paging with the NX bit (W^X), stack canaries, ASLR, a time-slice scheduler.
4. Capabilities / permissions per app (for example "may read /Documents, may not use the network").
5. Encrypted storage and strong password hashing; signed boot.
