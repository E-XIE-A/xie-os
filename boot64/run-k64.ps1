# Runs the Stage 2a test: XIE's real boot loader starting a tiny 64-bit C++ kernel.
# Expected: a colour gradient with four white lines of text, the first one "XIE 64-bit kernel: long mode OK".
qemu-system-x86_64 -cpu max -m 128 -drive format=raw,file="$PSScriptRoot\os64test.img"
