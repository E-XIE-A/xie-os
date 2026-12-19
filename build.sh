#!/bin/bash
set -e

PFLAGS="-m32 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fcf-protection=none -nostdlib -O0"   # user programs (ring 3): no canary
# kernel: stack canary on every function with an array/address-taken buffer; the guard is a plain global (__stack_chk_guard), random per boot
FLAGS="-m32 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fstack-protector-strong -mstack-protector-guard=global -fno-asynchronous-unwind-tables -fcf-protection=none -nostdlib -O0"

# The pixel desktop code (gfx*.cpp, gapp*.cpp) is built with -O2 so it runs fast. kernel.cpp stays at -O0 (beginner friendly).
# Extra flags that keep optimised code safe in a freestanding 32-bit kernel:
#   -fno-builtin                     do not assume what memcpy/memset/... do (we define them ourselves in gfx.cpp)
#   -fno-tree-loop-distribute-patterns  never turn a plain loop into a memset/memcpy call (could recurse into our own memset)
#   -fno-strict-aliasing -fwrapv     older-style, forgiving rules for pointer casts and integer overflow
#   -fno-delete-null-pointer-checks  keep null checks even when the compiler thinks they are "impossible"
#   -mno-sse -mno-mmx -mno-sse2 -fno-tree-vectorize  never use SSE/MMX registers (the kernel does not enable them)
GFXFLAGS="${FLAGS%-O0}-O2 -fno-builtin -fno-tree-loop-distribute-patterns -fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks -mno-sse -mno-mmx -mno-sse2 -fno-tree-vectorize $KERNEL_EXTRA"

# ---- the page renderer (ring 3, see sbx.h): html_engine + PNG + JPEG + URL helpers + font, linked on its own at 0x4000000 ----
# -ffunction-sections + --gc-sections throw away everything the renderer does not use (network, disk ...), so it cannot even contain that code.
SBXFLAGS="$GFXFLAGS -DSBX_BUILD $SBX_EXTRA -ffunction-sections -fdata-sections"   # (SBX_EXTRA=-DSBX_TEST makes the attack-test renderer)
nasm -f elf32 sbx_entry.asm -o sbx_entry.o
SBXOBJS="sbx_entry.o"
for f in sbx_main html_engine gfx_png gfx_jpeg gfx_web gfx_font_aa; do
    g++ $SBXFLAGS -c $f.cpp -o sbx_$f.o
    SBXOBJS="$SBXOBJS sbx_$f.o"
done
ld -m elf_i386 --gc-sections -Ttext 0x4000000 -Tbss 0x4080000 -e _start --defsym __stack_chk_guard=0x4100010 $SBXOBJS -o /tmp/renderer_probe.elf
objcopy -O binary -j .text -j .rodata -j .data /tmp/renderer_probe.elf renderer.bin
RBSS=$(nm /tmp/renderer_probe.elf | awk '$3=="_end"{print $1}')
if [ $((16#$RBSS)) -gt $((16#4100000)) ] || [ "$(stat -c%s renderer.bin)" -gt 524288 ]; then echo "ERROR: renderer too big (end 0x$RBSS)"; exit 1; fi
echo "renderer.bin is $(stat -c%s renderer.bin) bytes, memory ends at 0x$RBSS"
ld -r -m elf_i386 -b binary renderer.bin -o renderer_bin.o

nasm -f bin rm_thunk.asm -o rm_thunk.bin
nasm -f elf32 kernel_entry.asm -o kernel_entry.o
nasm -f elf32 kernel_sec.asm -o kernel_sec.o
g++ ${FLAGS%-O0}-Os -c kernel.cpp -o kernel.o
OBJS=""
for f in gfx*.cpp gapp*.cpp; do
    [ -f "$f" ] || continue
    g++ $GFXFLAGS -c $f -o ${f%.cpp}.o
    OBJS="$OBJS ${f%.cpp}.o"
done
ld -m elf_i386 -Ttext 0x210000 -Tbss 0x100000 -e 0x210000 --oformat binary kernel_entry.o kernel.o kernel_sec.o renderer_bin.o $OBJS -o kernel.bin

# memory: BSS 0x100000..0x1F0000 (zeroed at start-up) | audio DMA 0x200000 | kernel image 0x210000..0x3D0000 (loaded above 1 MB by boot.asm) | programs 0x3E0000
END=$(ld -m elf_i386 -Ttext 0x210000 -Tbss 0x100000 -e 0x210000 -o /tmp/xie_probe_merge.elf kernel_entry.o kernel.o kernel_sec.o renderer_bin.o $OBJS 2>/dev/null; nm /tmp/xie_probe_merge.elf | awk '$3=="_end"{print $1}')
if [ -n "$END" ] && [ $((16#$END)) -gt $((16#1F0000)) ]; then
    echo "ERROR: kernel BSS ends at 0x$END, above 0x1F0000"
    exit 1
fi
KERNEL_SIZE=$(stat -c%s kernel.bin)
echo "kernel.bin is $KERNEL_SIZE bytes (limit 1015808)"
if [ "$KERNEL_SIZE" -gt 1015808 ]; then
    echo "ERROR: kernel.bin is too big"
    exit 1
fi
KCHUNKS=$(( (KERNEL_SIZE + 16383) / 16384 ))
truncate -s $((KCHUNKS * 16384)) kernel.bin
PROGLBA=$((9 + KCHUNKS * 32))
nasm -f bin -DKCHUNKS=$KCHUNKS -DPROGLBA=$PROGLBA boot.asm -o boot.bin

nasm -f elf32 prog_entry.asm -o prog_entry.o
: > programs.bin
for name in hello countdown guess evil; do   # (up to 8 programs of 2 KB: see program_names in kernel.cpp)
    g++ $PFLAGS -c $name.cpp -o $name.o
    ld -m elf_i386 -N -Ttext 0x400000 -e 0x400000 --oformat binary prog_entry.o $name.o -o $name.bin
    SIZE=$(stat -c%s $name.bin)
    if [ "$SIZE" -gt 2048 ]; then
        echo "ERROR: $name.bin is too big ($SIZE bytes, limit 2048)"
        exit 1
    fi
    truncate -s 2048 $name.bin
    cat $name.bin >> programs.bin
done

truncate -s 16384 programs.bin
cat boot.bin kernel.bin programs.bin > os.img

[ -f disk.img ] || truncate -s 1M disk.img