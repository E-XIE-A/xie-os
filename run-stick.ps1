# run-stick.ps1 - tests xie-stick.img in QEMU exactly like a PC would see it: UEFI boot, USB keyboard, USB mouse, no PS/2, no IDE disk.
Set-Location $PSScriptRoot
$q = (Get-Command qemu-system-x86_64).Source
$share = Join-Path (Split-Path $q) "share"
$code = Join-Path $share "edk2-x86_64-code.fd"
$vars = Join-Path $share "edk2-i386-vars.fd"
if (-not (Test-Path "xie-stick.img")) { Write-Host "xie-stick.img is missing: run .\make-stick.ps1 first"; exit 1 }
if (-not (Test-Path "uefi-vars.fd")) { Copy-Item $vars "uefi-vars.fd" }
& qemu-system-x86_64 -m 256 -machine "pc,i8042=off" `
    -drive "if=pflash,format=raw,readonly=on,file=$code" -drive "if=pflash,format=raw,file=uefi-vars.fd" `
    -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0 `
    -drive "if=none,id=stick,format=raw,file=xie-stick.img" -device "usb-storage,bus=xhci.0,drive=stick,bootindex=0" `
    -nic "user,model=e1000" -display sdl
