param([switch]$Full)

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

$qemuArgs = @(
    "-m", "64",
    "-drive", "format=raw,file=os.img,if=ide,index=0",
    "-drive", "format=raw,file=disk.img,if=ide,index=1",
    "-audiodev", "dsound,id=snd0",
    "-machine", "pcspk-audiodev=snd0",
    "-display", "gtk,zoom-to-fit=on"
)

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
