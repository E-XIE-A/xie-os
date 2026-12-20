#!/bin/bash
set -e

FLAGS="-m32 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fcf-protection=none -nostdlib -O0"

nasm -f bin boot.asm -o boot.bin
nasm -f elf32 kernel_entry.asm -o kernel_entry.o
g++ $FLAGS -c kernel.cpp -o kernel.o
ld -m elf_i386 -Ttext 0x10000 -e 0x10000 --oformat binary kernel_entry.o kernel.o -o kernel.bin

KERNEL_SIZE=$(stat -c%s kernel.bin)
echo "kernel.bin is $KERNEL_SIZE bytes (limit 131072)"
if [ "$KERNEL_SIZE" -gt 131072 ]; then
    echo "ERROR: kernel.bin is too big"
    exit 1
fi
truncate -s 131072 kernel.bin

nasm -f elf32 prog_entry.asm -o prog_entry.o
: > programs.bin
for name in hello countdown guess; do
    g++ $FLAGS -c $name.cpp -o $name.o
    ld -m elf_i386 -N -Ttext 0x400000 -e 0x400000 --oformat binary prog_entry.o $name.o -o $name.bin
    SIZE=$(stat -c%s $name.bin)
    if [ "$SIZE" -gt 2048 ]; then
        echo "ERROR: $name.bin is too big ($SIZE bytes, limit 2048)"
        exit 1
    fi
    truncate -s 2048 $name.bin
    cat $name.bin >> programs.bin
done

cat boot.bin kernel.bin programs.bin > os.img
truncate -s 150528 os.img

[ -f disk.img ] || truncate -s 1M disk.img