# Runs the Stage 1 test: a tiny boot sector that switches the CPU to 64-bit mode.
# Expected: a blue line at the top of the window that says "XIE 64 boot OK".
qemu-system-x86_64 -cpu max -drive format=raw,file="$PSScriptRoot\hello64.bin"
