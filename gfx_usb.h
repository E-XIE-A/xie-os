#pragma once
// USB for XIE: an xHCI (USB 3 / USB 2 root hub) driver with three kinds of device behind it:
//   keyboard (HID boot protocol), mouse (HID boot protocol) and flash drives (mass storage, bulk-only).
// No hubs yet: plug devices straight into the PC.
bool usb_init();                              // finds the controller, resets it, enumerates the ports (a few hundred ms)
void usb_tick();                              // called 100 times a second from the timer: reads keyboard and mouse reports
bool usb_present();                           // an xHCI controller was found and started
bool usb_kbd_present();
bool usb_mouse_present();
bool usb_msc_present();                       // a USB flash drive answered
unsigned int usb_msc_sectors();               // its size in 512-byte sectors
bool usb_msc_read(unsigned int lba, void* buf);          // one sector (a read-ahead cache makes this fast)
bool usb_msc_write(unsigned int lba, const void* buf);   // one sector (write-through)
// The two XIE partitions on the stick (found in its MBR): the system area (type 0xDA) and the FAT32 data partition.
bool usb_sys_read(unsigned int lba, void* buf);          // sector lba of the XIE system partition
bool usb_sys_write(unsigned int lba, const void* buf);
bool usb_sys_present();
unsigned int usb_data_start();                           // first sector of the FAT32 data partition on the stick (0 = none)
int  usb_report(char* out, int max);                     // text for the `hwinfo` command: controller, ports, devices
// USB Ethernet adapter (standard CDC-ECM): the network code uses these instead of the e1000 card when an adapter is plugged in at start-up.
bool usb_net_present();
const unsigned char* usb_net_mac();                      // 6 bytes
bool usb_net_send(const unsigned char* frame, int len);  // one Ethernet frame (14..1514 bytes, no CRC)
int  usb_net_recv(unsigned char* out, int max);          // oldest received frame, 0 = none waiting
unsigned int usb_net_generation();                      // changes every time the adapter appears or disappears
void usb_hotplug_poll();                                 // sets up newly plugged devices and forgets unplugged ones (PC ports); call about once a second from the main loop
