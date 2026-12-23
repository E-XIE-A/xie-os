#!/bin/bash
# Builds os64.img: the REAL XIE kernel as a 64-bit program (the app boxes stay 32-bit and run in compatibility mode).
# Run it from the XIE folder, after "bash build.sh" (that makes the 32-bit app boxes and the renderer, which are reused as they are).
set -e
cd "$(dirname "$0")/.."
UA_APPS="notepad calc clock mines paint help pictures code explorer image media video taskmgr sysinfo control assist tls beats pdf units cal todo"
F64="-m64 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fstack-protector-strong -mstack-protector-guard=global -fno-asynchronous-unwind-tables -fcf-protection=none -nostdlib -mno-red-zone -mgeneral-regs-only -mcmodel=small -fno-builtin -fno-tree-loop-distribute-patterns -fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks -fno-tree-vectorize"
O=/tmp/k64obj; rm -rf $O; mkdir -p $O
nasm -f elf64 k64/k64core.asm -o $O/k64core.o
g++ $F64 -Os -w -c kernel.cpp -o $O/kernel.o
OBJS=""
for f in gfx*.cpp gapp*.cpp; do
    [ -f "$f" ] || continue
    case "$f" in gapp_image.cpp|gapp_image_fx.cpp|gapp_video.cpp|gapp_beats.cpp|gapp_code.cpp|gfx_tls.cpp|gfx_tls_prim.cpp|gfx_tls_x509.cpp|gfx_tls_roots.cpp|gapp_assist.cpp|gfx_assist_core.cpp|gfx_assist_intent.cpp|gfx_assist_nlu.cpp|gfx_assist_skills.cpp) continue;; esac
    RENAME=""
    for app in $UA_APPS; do [ "$f" = "gapp_$app.cpp" ] && [ "$app" != notepad ] && RENAME="-Dgapp_$app=gapp_${app}_k"; done
    g++ $F64 -O2 -w $RENAME -c $f -o $O/${f%.cpp}.o
    OBJS="$OBJS $O/${f%.cpp}.o"
done
# the 32-bit app boxes and the page renderer are ready-made programs: wrap their bytes in 64-bit object files
BLOBS=""
for b in renderer $(for a in $UA_APPS; do echo ${a}_app; done); do
    ld -r -m elf_x86_64 -b binary $b.bin -o $O/${b}_bin.o
    BLOBS="$BLOBS $O/${b}_bin.o"
done
ld -m elf_x86_64 -T k64/k64.ld --oformat binary -o kernel64.bin $O/k64core.o $O/kernel.o $BLOBS $OBJS
ld -m elf_x86_64 -T k64/k64.ld -o /tmp/k64.elf $O/k64core.o $O/kernel.o $BLOBS $OBJS
END=$(nm /tmp/k64.elf | awk '$3=="_end"{print $1}')
[ $((16#$END)) -le $((16#1F0000)) ] || { echo "ERROR: BSS ends at 0x$END"; exit 1; }
SIZE=$(stat -c%s kernel64.bin)
echo "kernel64.bin is $SIZE bytes (limit 1900544)"
[ "$SIZE" -le 1900544 ] || exit 1
KCHUNKS=$(( (SIZE + 16383) / 16384 ))
truncate -s $((KCHUNKS * 16384)) kernel64.bin
PROGLBA=$((9 + KCHUNKS * 32))
nasm -f bin -DKCHUNKS=$KCHUNKS -DPROGLBA=$PROGLBA boot.asm -o boot64k.bin
cat boot64k.bin kernel64.bin programs.bin > os64.img
echo "built os64.img"
