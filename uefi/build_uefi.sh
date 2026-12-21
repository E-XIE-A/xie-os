#!/bin/bash
# Builds the UEFI loader and fills the esp/ folder (the files for a FAT32 USB stick or the QEMU test).
# Run it AFTER build.sh and k64/build64k.sh (it needs kernel64.bin and programs.bin).
set -e
cd "$(dirname "$0")"
clang -target x86_64-unknown-windows -ffreestanding -fshort-wchar -mno-red-zone -fno-stack-protector -fno-builtin -O2 -c xie_efi.c -o /tmp/xie_efi.o
lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /out:BOOTX64.EFI /tmp/xie_efi.o
cd ..
rm -rf esp; mkdir -p esp/EFI/BOOT esp/XIE
cp uefi/BOOTX64.EFI esp/EFI/BOOT/BOOTX64.EFI
cp kernel64.bin programs.bin esp/XIE/
cp uefi/font.bin esp/XIE/font.bin
echo "esp/ is ready: copy its contents (EFI and XIE folders) to the root of a FAT32 USB stick"
