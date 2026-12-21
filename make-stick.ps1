# make-stick.ps1 - builds xie-stick.img, the disk image for a USB stick (your profile, settings and files go with it).
# Needs Python. Run from C:\XIE:   .\make-stick.ps1        (optional:  .\make-stick.ps1 -SizeMB 2048)
param([int]$SizeMB = 1024)
Set-Location $PSScriptRoot
$py = if (Get-Command python -ErrorAction SilentlyContinue) { "python" } elseif (Get-Command py -ErrorAction SilentlyContinue) { "py" } else { $null }
if (-not $py) { Write-Host "Python was not found. Install it from python.org (tick 'Add to PATH') and run this again."; exit 1 }
& $py tools\mkstick.py --size $SizeMB
