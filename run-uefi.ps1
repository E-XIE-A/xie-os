# run-uefi.ps1 - starts XIE the way a modern PC does: through UEFI (the loader in esp\EFI\BOOT\BOOTX64.EFI).
# Needs QEMU with its UEFI firmware files (edk2-x86_64-code.fd, edk2-i386-vars.fd in QEMU's share folder).
param([switch]$Full)
Set-Location $PSScriptRoot
$q = (Get-Command qemu-system-x86_64).Source
$share = Join-Path (Split-Path $q) "share"
$code = Join-Path $share "edk2-x86_64-code.fd"
$vars = Join-Path $share "edk2-i386-vars.fd"
if (-not (Test-Path $code) -or -not (Test-Path $vars)) { Write-Host "Could not find the UEFI firmware files in $share"; exit 1 }
if (-not (Test-Path "uefi-vars.fd")) { Copy-Item $vars "uefi-vars.fd" }
if (-not (Test-Path "esp\EFI\BOOT\BOOTX64.EFI")) { Write-Host "esp folder missing"; exit 1 }
$qemuArgs = @(
    "-m", "256",
    "-drive", "if=pflash,format=raw,readonly=on,file=$code",
    "-drive", "if=pflash,format=raw,file=uefi-vars.fd",
    "-drive", "file=fat:rw:esp,format=raw,if=none,id=esp",
    "-device", "qemu-xhci", "-device", "usb-storage,drive=esp,bootindex=0",
    "-drive", "format=raw,file=disk.img,if=ide,index=1",
    "-nic", "user,model=e1000",
    "-device", "sb16", "-display", "sdl"
)
if (Test-Path "xie-drive.vhd") { $qemuArgs += @("-drive", "format=raw,file=xie-drive.vhd,if=ide,index=2") }
& qemu-system-x86_64 @qemuArgs
