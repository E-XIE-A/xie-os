# Runs XIE from the single USB-style image (xie-usb.img): the OS and its data drive on ONE disk, like a real USB stick.
# First build it:  python tools\mkimage.py   (needs os.img and xie-drive.vhd)
$disp = "gtk"; if ((& qemu-system-x86_64 -display help 2>&1 | Out-String) -match "(?m)^\s*sdl") { $disp = "sdl" }
qemu-system-x86_64 -m 64 -drive format=raw,file=xie-usb.img,if=ide,index=0 -audiodev dsound,id=snd0 -display $disp -machine pcspk-audiodev=snd0 -device sb16,audiodev=snd0
