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

## Fuzzing and attack tests (uapp49)
`bash tools/net_fuzz.sh` builds XIE's real network code (`gfx_net.cpp`) into a PC program with a fake network card and checks it two ways:

1. **Behaviour tests** (25): a forged reset that is only roughly right must not close a connection (only the exact expected number does, RFC 5961); data with gaps or old data is not accepted; an ACK for bytes never sent is ignored; packets for connections that do not exist get no answer (no listening, no RST); a ping gets no answer; a DNS answer with the wrong id, wrong port, wrong server or **for a different name than we asked** is ignored; an unasked DHCP offer/ACK, or one for another machine, changes nothing; a packet that claims to come from our own address is dropped.
2. **Fuzzing**: millions of random and mutated ARP, ICMP, DHCP, DNS, UDP and TCP packets (broken lengths, options, checksums, odd states) under AddressSanitizer and UndefinedBehaviorSanitizer. Last run: 10+ million packets, no crash.

Two weak spots were found and fixed by the behaviour tests: (a) a reset was believed anywhere inside the receive window; now it must be exact, otherwise XIE answers with a plain ACK; (b) a DNS answer was accepted without checking that it repeated our question; now the name, type and class must match (upper/lower case is ignored).
ICMP error messages (the "forged ICMP" attack on TCP) cannot hurt: XIE does not act on them at all.

## USB Ethernet adapter (uapp50)
XIE can use a standard USB Ethernet adapter (CDC-ECM class) as its network card, cable only. You can plug it in before or after XIE has started (XIE looks at the USB ports about once a second; plugging in takes about a second and the screen may pause for that moment). Pulling it out is also noticed: the connection is dropped, open connections fail, and the log shows "USB Ethernet adapter plugged in / unplugged". Plug it in again and DHCP runs again. Without an adapter XIE still uses the Intel e1000 card (QEMU). Hot-plug works for devices plugged straight into the PC's own USB ports; a device behind a hub is still only found at start-up.
- `hwinfo` shows `ethernet adapter: yes (USB, CDC-ECM), frames in/out/errors`; `net` shows the card name, MAC address and DHCP result.
- Many adapters have several modes ("configurations"). XIE looks at all of them and picks the one that is standard Ethernet (ECM). Adapters that only offer vendor-specific modes (many cheap ASIX/Realtek models) or RNDIS do not work yet. A model with an ECM mode (some Realtek RTL8153 dongles do) will.
- How it works (gfx_usb.cpp): finds the control interface (class 2/6) and the data interface (class 10, alternative setting 1 with two bulk endpoints), reads the MAC address from its string descriptor, selects "own address + broadcast only" (no multicast, not promiscuous), keeps 8 receive buffers queued so frames are not lost, and sends one frame per transfer. The network code (gfx_net.cpp) treats it like the e1000: same firewall, same log, same fuzzed parsers.
- Checks on a malicious adapter: descriptors are bounds-checked, a received frame is only taken when its length is 14..2048, the MAC address text must be 12 hex digits.
- Tested in QEMU with a virtual USB adapter: found, DHCP, web fetch, and a 400 KB download that matched byte for byte (same as over the e1000). Hot-plug tested in QEMU (plug, fetch, unplug, replug, fetch; the log shows each step). NOT tested: a real adapter, unplugging in the middle of a download, the iPhone. The iPhone is NOT planned: it only turns tethering on after the computer is "paired" with it (Apple's lockdown protocol: certificates, keys, encrypted plist messages), which is a large project of its own and cannot be tested without the phone.
