#!/bin/bash
# Builds os64test.img: the real boot loader plus the 64-bit test kernel. Run from the folder boot64.
set -e
cd "$(dirname "$0")"
nasm -f bin k64_entry.asm -o k64_entry.bin
g++ -m64 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -mcmodel=small -fcf-protection=none -nostdlib -O2 -c k64_main.cpp -o k64_main.o
nasm -f elf64 k64_isr.asm -o k64_isr.o
ld -m elf_x86_64 -N -Ttext 0x210200 -e k64_main --oformat binary k64_main.o k64_isr.o -o k64_main.bin
[ "$(nm k64_main.o 2>/dev/null | grep -c k64_main)" -ge 1 ]
cat k64_entry.bin k64_main.bin > k64.bin
SIZE=$(stat -c%s k64.bin)
[ "$SIZE" -le 16384 ] || { echo "k64.bin too big ($SIZE)"; exit 1; }
truncate -s 16384 k64.bin
nasm -f bin -DKCHUNKS=1 -DPROGLBA=41 ../boot.asm -o boot64.bin
truncate -s 16384 programs64.bin 2>/dev/null || : > programs64.bin && truncate -s 16384 programs64.bin
cat boot64.bin k64.bin programs64.bin > os64test.img
echo "built os64test.img ($SIZE bytes of kernel)"
