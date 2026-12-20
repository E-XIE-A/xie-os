# Runs the Stage 2a test: XIE's real boot loader starting a tiny 64-bit C++ kernel.
# Expected: a gradient, a tick counter, a console box with heap and disk test lines, and a mouse arrow you can move and click. Type to echo keys; Esc shows a red crash report.
qemu-system-x86_64 -cpu max -m 128 -drive format=raw,file="$PSScriptRoot\os64test.img"
