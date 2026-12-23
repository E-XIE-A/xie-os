# XIE network (what exists, what is checked, what is planned)

## What exists now
* A network card driver (Intel e1000, works in QEMU), Ethernet, ARP, IPv4, ICMP (we can ping, we never answer), UDP, DHCP, DNS and a TCP client. HTTPS runs in its own sandbox box (TLS 1.3).
* **There are no listening sockets.** Nobody can connect to XIE. Unwanted packets are dropped without an answer.
* Real laptops: there is no driver for a real network adapter yet. The plan is **cable only**: your iPhone's USB tethering and a USB Ethernet adapter. XIE will never have WiFi or Bluetooth (no radio, nothing nearby can connect).

## See what XIE talks to: `netlog`
Every name lookup, ping and TCP connection is written down: how long ago, who asked (Browser, Terminal, system), what it was, where it went, how many bytes came in and went out, and how it ended (done, failed, REFUSED, open). The newest 48 entries are kept. Type `netlog` in the Terminal.

## The Network window
Open it from Tools > Network, or click the network address in the top bar. It shows the same log as a live table (refused rows in red) and a big switch: "Network ON - cut it" / "Network OFF - turn on" (the same kill switch as `netblock`). While the network is off the top bar says "network OFF" in red.

## Cut it all: `netblock on` / `netblock off`
The kill switch. While it is on, no lookup, ping or connection goes out and the open connections are cut. Refused attempts show up in `netlog` as REFUSED.

## Rules that are always on
* **Web pages can not reach your own network.** When the Browser asks for a private, local or reserved address (10.x, 172.16-31.x, 192.168.x, 127.x, 169.254.x, 100.64-127.x, 0.x, 224 and up), it is refused. A web site whose name points to such an address is refused as well (this stops "DNS rebinding", where a site tricks a browser into talking to your router).
* The Terminal may still use those addresses on purpose (you typed the command yourself).

## Tested (QEMU)
Normal connection logged with byte counts; kill switch refuses connection, ping and lookup and cuts open ones; the Browser is refused for 192.168.x, 10.x, 127.x and 100.64.x and for a name that resolves into your network (fake DNS server), but may reach a public address. Network window: opened from the top bar, live table, switch cuts and restores, refused rows in red. Not tested: on a real network.

## Planned (in this order)
1. Move the ARP/IP/DHCP/DNS/TCP code out of the kernel into a sandbox box (the kernel only passes raw frames).
2. USB Ethernet adapters and iPhone USB tethering drivers (both own code, cable only).
3. Long fuzzing and attack tests of everything above, then a VPN client.
