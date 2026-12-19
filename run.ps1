param([switch]$Full, [switch]$NoSound, [string]$Audio = "")

Set-Location $PSScriptRoot

Add-Type -AssemblyName System.Windows.Forms
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class XieWin {
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int ht, bool repaint);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
}
'@

# Pick the sound backend. QEMU's old "dsound" backend can freeze the whole window on Windows while a song plays, so prefer wasapi or sdl.
$audioDrv = $Audio
if (-not $audioDrv) {
    $have = (& qemu-system-x86_64 -audiodev help 2>&1 | Out-String)
    if ($have -match "wasapi") { $audioDrv = "wasapi" } elseif ($have -match "sdl") { $audioDrv = "sdl" } else { $audioDrv = "dsound" }
}
if ($NoSound) { $audioDrv = "none" }
Write-Host "XIE sound backend: $audioDrv  (use -NoSound to turn sound off, or -Audio dsound/sdl/wasapi to choose)"
# QEMU's GTK window freezes completely while a Sound Blaster plays (a known QEMU bug), so use the SDL window when this QEMU has it.
$dispHelp = (& qemu-system-x86_64 -display help 2>&1 | Out-String)
if ($dispHelp -match "(?m)^\s*sdl") { $dispArg = "sdl" } else { $dispArg = "gtk,zoom-to-fit=on" }
Write-Host "XIE display: $dispArg"
$qemuArgs = @(
    "-m", "128",
    "-drive", "format=raw,file=os.img,if=ide,index=0",
    "-drive", "format=raw,file=disk.img,if=ide,index=1",
    "-audiodev", "$audioDrv,id=snd0",
    "-machine", "pcspk-audiodev=snd0",
    "-device", "sb16,audiodev=snd0",
    "-display", $dispArg
)

# the data drive: a FAT32 drive (xie-drive.vhd) with your files, music and videos.
# Make it with  python tools/pack_media.py  (or  python tools/xiedrive.py create xie-drive.vhd --size 256 ). Windows can open the .vhd too.
if (Test-Path "xie-drive.vhd") {
    $qemuArgs += @("-drive", "format=raw,file=xie-drive.vhd,if=ide,index=2")
}

$p = Start-Process qemu-system-x86_64 -ArgumentList $qemuArgs -PassThru

for ($i = 0; $i -lt 50 -and $p.MainWindowHandle -eq 0; $i++) {
    Start-Sleep -Milliseconds 200
    $p.Refresh()
}

if ($p.MainWindowHandle -eq 0) {
    Write-Host "XIE started, but I could not find its window to resize it. Drag the corner or press the maximize button."
}
elseif ($Full) {
    [XieWin]::ShowWindow($p.MainWindowHandle, 3) | Out-Null
}
else {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    $w = [Math]::Min(1440, $area.Width)
    $h = [Math]::Min(840, $area.Height)
    $x = $area.X + [int](($area.Width - $w) / 2)
    $y = $area.Y + [int](($area.Height - $h) / 2)
    [XieWin]::MoveWindow($p.MainWindowHandle, $x, $y, $w, $h, $true) | Out-Null
}
