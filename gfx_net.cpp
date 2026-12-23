// XIE network stack (see gfx_net.h for the list of functions and docs/network.md for the explanation).
// Sections: 1 helpers, 2 PCI bus, 3 e1000 card, 4 Ethernet+ARP+IPv4, 5 ICMP (ping), 6 UDP+DHCP+DNS, 7 TCP, 8 HTTP, 9 terminal commands.
// Rules we follow everywhere: every length and offset that comes from a packet is checked before it is used (no over-reads),
// there are no listening sockets (unwanted packets are silently dropped), and random numbers come from the CPU time-stamp counter.
#include "gfx_net.h"
#include "gfx_crypto.h"
#include "gfx_usb.h"                                  // usb_net_*: a USB Ethernet adapter (CDC-ECM) can be the network card

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

extern volatile unsigned int ticks;                 // kernel.cpp: 100 ticks per second
void wait_ticks(unsigned int hundredths);           // kernel.cpp: sleeps (lets the desktop run while a text window waits)
void* kmalloc(unsigned int size);                   // kernel.cpp heap
void kfree(void* p);
extern "C" void* memcpy(void* d, const void* s, unsigned int n);
extern "C" void* memset(void* d, int v, unsigned int n);
extern "C" void* memmove(void* d, const void* s, unsigned int n);

// =====================================================================================================================
// 1. helpers
// =====================================================================================================================

// Network numbers are "big endian" (most significant byte first). These four read/write them one byte at a time,
// which also means they work at any address (no alignment rules to worry about).
static inline u16 rd16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }
static inline u32 rd32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static inline void wr16(u8* p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static inline void wr32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

// True when the time (in ticks) has been reached. Works even when the tick counter wraps around.
static inline bool after(u32 t) { return (int)(ticks - t) >= 0; }

static bool same_bytes(const u8* a, const u8* b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return false; return true; }
static int  slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

// Adds text to the end of a buffer without ever writing past its size (cap includes the final 0).
static void lcat(char* dst, int cap, const char* src) {
    int n = slen(dst);
    while (*src && n < cap - 1) dst[n++] = *src++;
    dst[n] = 0;
}
static void lcat_num(char* dst, int cap, unsigned int v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    char r[12]; int k = 0;
    while (n) r[k++] = t[--n];
    r[k] = 0;
    lcat(dst, cap, r);
}

// Random numbers for TCP start sequence numbers, DNS ids, DHCP ids and port numbers. These MUST be unguessable: an outsider who can guess them
// can inject data into our connections or forge DNS answers. (They used to come from a small xorshift generator, which can be worked out
// from a few observed values.) Now they come from the kernel's ChaCha20 generator (crypto_random).
static u32 rng_state = 0;
static u32 net_rand() {
    u32 lo, hi;
    asm volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    u32 stir[3] = { lo, hi, ticks };
    crypto_random_add(stir, sizeof(stir));
    u32 v = 0;
    crypto_random(&v, sizeof(v));
    rng_state = v;
    return v;
}

// The "internet checksum": add up all 16-bit words, fold the carries back in, flip all bits.
// `sum` lets us continue from an earlier partial sum (used for the TCP/UDP pseudo header).
static u32 csum_add(u32 sum, const u8* p, int len) {
    while (len > 1) { sum += (u32)((p[0] << 8) | p[1]); p += 2; len -= 2; }
    if (len == 1) sum += (u32)(p[0] << 8);
    return sum;
}
static u16 csum_done(u32 sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)(~sum);
}
// Checksum of a TCP or UDP segment: covers a "pseudo header" (src ip, dst ip, protocol, length) and the segment itself.
static u16 l4_checksum(u32 src, u32 dst, u8 proto, const u8* seg, int len) {
    u32 s = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + proto + (u32)len;
    return csum_done(csum_add(s, seg, len));
}

// Waits one tick (10 ms) while still handling network packets. Inside a text window this lets the desktop run.
static void net_nap() {
    net_poll();
    wait_ticks(1);
}

// =====================================================================================================================
// 2. PCI bus: every device on the machine can be found by asking ports 0xCF8 (which one?) and 0xCFC (give me data)
// =====================================================================================================================
static inline void outl(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  inl(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }

// Reads 32 bits of a device's "configuration space" (bus 0..255, device 0..31, function 0..7, offset 0..252).
static u32 pci_read(u32 bus, u32 dev, u32 fn, u32 off) {
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}
static void pci_write(u32 bus, u32 dev, u32 fn, u32 off, u32 v) {
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xFC));
    outl(0xCFC, v);
}

struct PciDev { u8 bus, dev, fn, cls; u16 vendor, device; };
#define PCI_MAX 32
static PciDev pci_list[PCI_MAX];
static int pci_n = 0;

// Walks all buses and remembers up to 32 devices (vendor id 0xFFFF means "nobody home").
static void pci_scan() {
    pci_n = 0;
    for (u32 bus = 0; bus < 256; bus++) {
        for (u32 dev = 0; dev < 32; dev++) {
            u32 id0 = pci_read(bus, dev, 0, 0);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;
            u32 hdr = (pci_read(bus, dev, 0, 0x0C) >> 16) & 0xFF;
            u32 nfn = (hdr & 0x80) ? 8 : 1;                    // bit 7 = the device has several functions
            for (u32 fn = 0; fn < nfn; fn++) {
                u32 id = pci_read(bus, dev, fn, 0);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                if (pci_n < PCI_MAX) {
                    PciDev& d = pci_list[pci_n++];
                    d.bus = (u8)bus; d.dev = (u8)dev; d.fn = (u8)fn;
                    d.vendor = (u16)(id & 0xFFFF); d.device = (u16)(id >> 16);
                    d.cls = (u8)(pci_read(bus, dev, fn, 8) >> 24);
                }
            }
        }
    }
}

// =====================================================================================================================
// 3. Intel e1000 card (82540EM). We talk to it through memory-mapped registers (BAR0) and two rings of descriptors.
// =====================================================================================================================
#define E_CTRL   0x0000
#define E_STATUS 0x0008
#define E_EERD   0x0014
#define E_ICR    0x00C0
#define E_IMC    0x00D8
#define E_RCTL   0x0100
#define E_TCTL   0x0400
#define E_TIPG   0x0410
#define E_RDBAL  0x2800
#define E_RDBAH  0x2804
#define E_RDLEN  0x2808
#define E_RDH    0x2810
#define E_RDT    0x2818
#define E_TDBAL  0x3800
#define E_TDBAH  0x3804
#define E_TDLEN  0x3808
#define E_TDH    0x3810
#define E_TDT    0x3818
#define E_MTA    0x5200
#define E_RAL    0x5400
#define E_RAH    0x5404

#define RXN 32            // receive descriptors (each has its own 2048-byte buffer)
#define TXN 16            // transmit descriptors
#define BUFSZ 2048

struct RxDesc { u32 addr_lo, addr_hi; u16 length, csum; u8 status, errors; u16 special; };
struct TxDesc { u32 addr_lo, addr_hi; u16 length; u8 cso, cmd, status, css; u16 special; };

static bool usb_nic = false;
static bool e1000_ok = false;             // the e1000 card was found and started (it stays usable when a USB adapter is unplugged)
static u32 usb_gen_seen = 0;              // last value of usb_net_generation() we reacted to              // true: the network card is a USB Ethernet adapter (gfx_usb.cpp), not the e1000
static volatile u8* nic_regs = 0;         // BAR0 (identity mapped: the address in the register IS the address we use)
static bool nic_ok = false;
static volatile RxDesc* rxd; static volatile TxDesc* txd;
static u8* rx_buf[RXN]; static u8* tx_buf[TXN];
static u32 rx_cur = 0, tx_cur = 0;
static u8 my_mac[6];
static u32 st_rx = 0, st_tx = 0, st_rx_drop = 0, st_tx_drop = 0;   // counters shown by the `net` command
static u32 dbg_drop_every = 0, dbg_drop_count = 0;                  // test aid: `net drop N` throws away every Nth received frame

static inline u32  reg_r(u32 off) { return *(volatile u32*)(nic_regs + off); }
static inline void reg_w(u32 off, u32 v) { *(volatile u32*)(nic_regs + off) = v; }

// kmalloc gives 8-byte aligned memory; the card wants 16, so we ask for 16 extra bytes and round the address up.
static void* alloc16(u32 size) {
    u8* p = (u8*)kmalloc(size + 16);
    if (!p) return 0;
    return (void*)(((__UINTPTR_TYPE__)p + 15) & ~15u);
}

// Which cards we accept (Intel vendor 0x8086): the 82540EM that QEMU/VirtualBox emulate and its close relatives.
static bool is_e1000_id(u16 dev) {
    return dev == 0x100E || dev == 0x100F || dev == 0x1004 || dev == 0x100C || dev == 0x1001 || dev == 0x1019;
}

// Reads one 16-bit word of the card's EEPROM (it stores the MAC address); returns 0xFFFF on timeout.
static u16 eeprom_word(u32 addr) {
    reg_w(E_EERD, 1 | (addr << 8));
    for (int i = 0; i < 100000; i++) {
        u32 v = reg_r(E_EERD);
        if (v & 0x10) return (u16)(v >> 16);
    }
    return 0xFFFF;
}

// Finds the card, resets it, builds the rings and switches receiving + sending on. Returns false if there is no card.
static bool nic_init() {
    for (int i = 0; i < pci_n; i++) {
        PciDev& d = pci_list[i];
        if (d.vendor != 0x8086 || !is_e1000_id(d.device)) continue;
        u32 bar0 = pci_read(d.bus, d.dev, d.fn, 0x10);
        if (bar0 & 1) continue;                                  // bit 0 = I/O port BAR, we need a memory BAR
        if (((bar0 >> 1) & 3) == 2 && pci_read(d.bus, d.dev, d.fn, 0x14) != 0) continue;   // 64-bit BAR above 4 GB: unreachable
        u32 base = bar0 & ~0xFu;
        if (base == 0) continue;
        // enable memory access (bit 1) and bus mastering (bit 2: the card may read/write our RAM by itself)
        u32 cmd = pci_read(d.bus, d.dev, d.fn, 4);
        pci_write(d.bus, d.dev, d.fn, 4, (cmd & 0xFFFF) | 0x6);
        nic_regs = (volatile u8*)base;

        reg_w(E_IMC, 0xFFFFFFFF);                                // no interrupts, we poll
        reg_w(E_CTRL, reg_r(E_CTRL) | (1u << 26));               // software reset
        wait_ticks(2);
        reg_w(E_IMC, 0xFFFFFFFF);
        reg_r(E_ICR);                                            // reading clears pending causes
        reg_w(E_CTRL, (reg_r(E_CTRL) | (1u << 6) | (1u << 5)) & ~((1u << 3) | (1u << 7) | (1u << 31)));   // link up, auto speed

        // our MAC address: first try the receive-address registers (already loaded from the EEPROM), then the EEPROM itself
        u32 ral = reg_r(E_RAL), rah = reg_r(E_RAH);
        if (ral == 0 && (rah & 0xFFFF) == 0) {
            u16 w0 = eeprom_word(0), w1 = eeprom_word(1), w2 = eeprom_word(2);
            ral = (u32)w0 | ((u32)w1 << 16); rah = w2;
        }
        my_mac[0] = (u8)ral; my_mac[1] = (u8)(ral >> 8); my_mac[2] = (u8)(ral >> 16); my_mac[3] = (u8)(ral >> 24);
        my_mac[4] = (u8)rah; my_mac[5] = (u8)(rah >> 8);
        reg_w(E_RAL, ral); reg_w(E_RAH, (rah & 0xFFFF) | 0x80000000u);   // bit 31 = this address is valid
        for (int k = 0; k < 128; k++) reg_w(E_MTA + k * 4, 0);           // no multicast groups

        // receive ring: RXN descriptors, each pointing at a 2048-byte buffer
        rxd = (volatile RxDesc*)alloc16(RXN * sizeof(RxDesc));
        txd = (volatile TxDesc*)alloc16(TXN * sizeof(TxDesc));
        if (!rxd || !txd) return false;
        for (int k = 0; k < RXN; k++) {
            rx_buf[k] = (u8*)alloc16(BUFSZ);
            if (!rx_buf[k]) return false;
            rxd[k].addr_lo = (__UINTPTR_TYPE__)rx_buf[k]; rxd[k].addr_hi = 0;
            rxd[k].length = 0; rxd[k].csum = 0; rxd[k].status = 0; rxd[k].errors = 0; rxd[k].special = 0;
        }
        for (int k = 0; k < TXN; k++) {
            tx_buf[k] = (u8*)alloc16(BUFSZ);
            if (!tx_buf[k]) return false;
            txd[k].addr_lo = (__UINTPTR_TYPE__)tx_buf[k]; txd[k].addr_hi = 0; txd[k].length = 0;
            txd[k].cso = 0; txd[k].cmd = 0; txd[k].status = 1; txd[k].css = 0; txd[k].special = 0;   // status 1 = "done" = free
        }
        reg_w(E_RDBAL, (__UINTPTR_TYPE__)rxd); reg_w(E_RDBAH, 0); reg_w(E_RDLEN, RXN * sizeof(RxDesc));
        reg_w(E_RDH, 0); reg_w(E_RDT, RXN - 1); rx_cur = 0;
        reg_w(E_TDBAL, (__UINTPTR_TYPE__)txd); reg_w(E_TDBAH, 0); reg_w(E_TDLEN, TXN * sizeof(TxDesc));
        reg_w(E_TDH, 0); reg_w(E_TDT, 0); tx_cur = 0;
        reg_w(E_TIPG, 0x0060200A);
        reg_w(E_TCTL, (1u << 1) | (1u << 3) | (0x10u << 4) | (0x40u << 12));    // enable, pad short packets, collision settings
        reg_w(E_RCTL, (1u << 1) | (1u << 15) | (1u << 26));                      // enable, accept broadcast, strip CRC, 2048 buffers
        return true;
    }
    return false;
}

// Sends one finished Ethernet frame (without CRC). Returns false when the transmit ring is stuck.
static bool nic_send(const u8* f, int len) {
    if (!nic_ok || len < 14 || len > 1514) return false;
    if (usb_nic) { if (!usb_net_send(f, len)) { st_tx_drop++; return false; } st_tx++; return true; }
    volatile TxDesc* d = &txd[tx_cur];
    int spin = 0;
    while (!(d->status & 1) && spin < 200000) spin++;            // wait until the card finished with this slot
    if (!(d->status & 1)) { st_tx_drop++; return false; }
    memcpy(tx_buf[tx_cur], f, len);
    int plen = len < 60 ? 60 : len;                              // Ethernet needs at least 60 bytes before the CRC
    if (plen > len) memset(tx_buf[tx_cur] + len, 0, plen - len);
    d->length = (u16)plen; d->cmd = 0x0B; d->status = 0;         // cmd: end of packet + insert CRC + report status
    asm volatile ("" ::: "memory");
    tx_cur = (tx_cur + 1) % TXN;
    reg_w(E_TDT, tx_cur);                                        // moving the tail tells the card "there is work"
    st_tx++;
    return true;
}

// =====================================================================================================================
// 4. Ethernet, ARP and IPv4
// =====================================================================================================================
static u32 my_ip = 0, my_mask = 0, my_gw = 0, my_dns = 0, dns_port = 53;
static u8  g_frame[1536];          // the frame we are building to send
static u8  g_l4[1520];             // a TCP/UDP/ICMP packet being built before it gets its IP header
static const u8 BCAST[6] = {255, 255, 255, 255, 255, 255};

// ---- ARP cache: "which MAC address belongs to this IP?" ----
struct ArpEntry { u32 ip; u8 mac[6]; u32 time; };
static ArpEntry arp_cache[8];
static u32 arp_asked[4], arp_asked_at[4]; static int arp_asked_n = 0;   // IPs we sent a request for recently

static bool arp_lookup(u32 ip, u8* mac_out) {
    for (int i = 0; i < 8; i++)
        if (arp_cache[i].ip == ip && ip != 0 && (ticks - arp_cache[i].time) < 6000) {   // entries live 60 s
            memcpy(mac_out, arp_cache[i].mac, 6); return true;
        }
    return false;
}
static void arp_store(u32 ip, const u8* mac) {
    int slot = -1, oldest = 0;
    for (int i = 0; i < 8; i++) {
        if (arp_cache[i].ip == ip) { slot = i; break; }
        if ((int)(arp_cache[i].time - arp_cache[oldest].time) < 0) oldest = i;
    }
    if (slot < 0) slot = oldest;
    arp_cache[slot].ip = ip; memcpy(arp_cache[slot].mac, mac, 6); arp_cache[slot].time = ticks;
}
static bool arp_was_asked(u32 ip) {
    for (int i = 0; i < 4; i++) if (arp_asked[i] == ip && (ticks - arp_asked_at[i]) < 500) return true;
    return false;
}

// Builds and sends an ARP packet. op 1 = request ("who has target_ip?"), op 2 = reply ("target_ip is at this MAC").
static void arp_send(u16 op, const u8* dst_mac, u32 target_ip, const u8* target_mac) {
    u8* f = g_frame;
    memcpy(f, dst_mac, 6); memcpy(f + 6, my_mac, 6); wr16(f + 12, 0x0806);
    u8* a = f + 14;
    wr16(a, 1); wr16(a + 2, 0x0800); a[4] = 6; a[5] = 4; wr16(a + 6, op);
    memcpy(a + 8, my_mac, 6); wr32(a + 14, my_ip);
    memcpy(a + 18, target_mac, 6); wr32(a + 24, target_ip);
    nic_send(f, 42);
}
static void arp_request(u32 ip) {
    static const u8 zero[6] = {0, 0, 0, 0, 0, 0};
    arp_asked[arp_asked_n & 3] = ip; arp_asked_at[arp_asked_n & 3] = ticks; arp_asked_n++;
    arp_send(1, BCAST, ip, zero);
}

// An ARP packet arrived (p points just after the Ethernet header).
static void arp_rx(const u8* p, int len) {
    if (len < 28) return;
    if (rd16(p) != 1 || rd16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4) return;
    u16 op = rd16(p + 6);
    u32 spa = rd32(p + 14), tpa = rd32(p + 24);
    if (spa == 0) return;
    if (op == 1 && my_ip != 0 && tpa == my_ip) {                 // somebody asks for us: answer (and remember them)
        if (spa != my_gw && spa != my_dns) arp_store(spa, p + 8);     // a mere REQUEST may never change what we know about the router or DNS server
        arp_send(2, p + 8, spa, p + 8);
    } else if (op == 2 && arp_was_asked(spa)) {                  // an answer to something WE asked (unsolicited replies are ignored)
        arp_store(spa, p + 8);
    }
}

// Picks who gets the frame: the destination itself when it is on our network, otherwise the gateway (router).
static u32 next_hop(u32 dst) {
    if (my_mask != 0 && ((dst & my_mask) == (my_ip & my_mask))) return dst;
    return my_gw;
}

// Waits (polling) until the MAC address of the next hop for dst is known. Sends the ARP request itself.
static bool arp_wait(u32 dst, u32 hundredths) {
    u32 nh = next_hop(dst);
    if (nh == 0) return false;
    u8 m[6];
    u32 end = ticks + hundredths, next_req = 0;
    while (true) {
        if (arp_lookup(nh, m)) return true;
        if (after(end)) return false;
        if (after(next_req)) { arp_request(nh); next_req = ticks + 50; }
        net_nap();
    }
}

static u16 ip_id = 1;

// Wraps a payload into an IPv4 packet and an Ethernet frame and sends it. src 0 = use our own IP.
static bool ip_output(u32 src, u32 dst, u8 proto, const u8* data, int len, const u8* dmac) {
    if (len < 0 || len > 1480) return false;
    u8* f = g_frame;
    memcpy(f, dmac, 6); memcpy(f + 6, my_mac, 6); wr16(f + 12, 0x0800);
    u8* h = f + 14;
    h[0] = 0x45; h[1] = 0;                       // version 4, header = 5 words of 4 bytes; type of service 0
    wr16(h + 2, (u16)(20 + len));                // total length
    wr16(h + 4, ip_id++);                        // identification
    wr16(h + 6, 0x4000);                         // "don't fragment"
    h[8] = 64; h[9] = proto;                     // time to live, protocol
    wr16(h + 10, 0);
    wr32(h + 12, src); wr32(h + 16, dst);
    wr16(h + 10, csum_done(csum_add(0, h, 20)));
    memcpy(h + 20, data, len);
    return nic_send(f, 14 + 20 + len);
}

// Normal sending: finds the MAC through the ARP cache. If it is not known yet it asks and returns false (callers retry).
static bool ip_send(u32 dst, u8 proto, const u8* data, int len) {
    if (my_ip == 0) return false;
    u8 mac[6];
    if (dst == 0xFFFFFFFFu || (my_mask && dst == (my_ip | ~my_mask))) return ip_output(my_ip, dst, proto, data, len, BCAST);
    u32 nh = next_hop(dst);
    if (nh == 0) return false;
    if (!arp_lookup(nh, mac)) { arp_request(nh); return false; }
    return ip_output(my_ip, dst, proto, data, len, mac);
}

// forward declarations of the protocol handlers
static void icmp_rx(u32 src, const u8* p, int len, bool unicast);
static void udp_rx(u32 src, u32 dst, const u8* p, int len);
static void tcp_rx(u32 src, u32 dst, const u8* p, int len);

// An IPv4 packet arrived (p = just after Ethernet header, len = bytes available). Checks everything, then hands it on.
static void ip_rx(const u8* p, int len) {
    if (len < 20 || (p[0] >> 4) != 4) return;
    int ihl = (p[0] & 15) * 4;
    if (ihl < 20 || ihl > len) return;
    int total = rd16(p + 2);
    if (total < ihl || total > len) return;                      // claims more bytes than really arrived
    if (csum_done(csum_add(0, p, ihl)) != 0) return;             // header damaged
    if (rd16(p + 6) & 0x3FFF) return;                            // fragment (more-fragments flag or offset): not supported, drop
    u32 src = rd32(p + 12), dst = rd32(p + 16);
    u8 proto = p[9];
    const u8* body = p + ihl; int blen = total - ihl;
    bool unicast;
    if (my_ip == 0) {                                            // still waiting for DHCP: only UDP (the DHCP answer) is welcome
        if (proto != 17) return;
        unicast = false;
    } else {
        unicast = (dst == my_ip);
        if (!unicast && dst != 0xFFFFFFFFu && !(my_mask && dst == (my_ip | ~my_mask))) return;
    }
    if (src == 0xFFFFFFFFu || (src >> 28) == 0xE) return;        // never from broadcast / multicast
    // impossible ("martian") source addresses: this machine itself (a "land" attack), the loopback range, 0.x.x.x and the reserved 240+ range
    if ((my_ip != 0 && src == my_ip) || (src >> 24) == 127 || (src >> 24) == 0 || (src >> 28) == 0xF) return;
    if (proto == 1) icmp_rx(src, body, blen, unicast);
    else if (proto == 17) udp_rx(src, dst, body, blen);
    else if (proto == 6 && unicast) tcp_rx(src, dst, body, blen);
}

// One Ethernet frame arrived.
static void eth_rx(const u8* f, int len) {
    if (len < 14) return;
    if (!same_bytes(f, my_mac, 6) && !same_bytes(f, BCAST, 6)) return;    // not for us
    u16 type = rd16(f + 12);
    if (type == 0x0806) arp_rx(f + 14, len - 14);
    else if (type == 0x0800) ip_rx(f + 14, len - 14);
}

// =====================================================================================================================
// 5. ICMP: ping (we answer echo requests, rate limited, and we send our own)
// =====================================================================================================================
static u32 icmp_win_start = 0; static int icmp_count = 0;      // rate limit: at most 5 replies per second
static u16 ping_id = 0x1E1E, ping_seq = 0;
static u32 ping_target = 0; static volatile bool ping_got = false;

static void icmp_rx(u32 src, const u8* p, int len, bool unicast) {
    if (len < 8) return;
    if (csum_done(csum_add(0, p, len)) != 0) return;
    // Firewall: we do NOT answer pings. An answer tells a scanner that a machine is here. (We can still ping others: see net_ping.)
    if (p[0] == 8 && p[1] == 0 && unicast) {
        (void)icmp_win_start; (void)icmp_count;
        return;
    } else if (false) {                                          // the old echo-reply code is kept below for reference but never runs
        if (len > 1400) return;
        if ((ticks - icmp_win_start) >= 100) { icmp_win_start = ticks; icmp_count = 0; }
        if (icmp_count >= 5) return;                             // too many: stay quiet
        icmp_count++;
        memcpy(g_l4, p, len);
        g_l4[0] = 0;                                             // type 0 = echo reply
        wr16(g_l4 + 2, 0);
        wr16(g_l4 + 2, csum_done(csum_add(0, g_l4, len)));
        ip_send(src, 1, g_l4, len);
    } else if (p[0] == 0 && p[1] == 0 && unicast) {              // echo reply: is it the one we wait for?
        if (src == ping_target && rd16(p + 4) == ping_id && rd16(p + 6) == ping_seq) ping_got = true;
    }
}

static int net_ping_raw(u32 ip, u32 timeout) {
    if (!net_up()) return -1;
    u32 end = ticks + timeout;
    if (!arp_wait(ip, timeout)) return -1;
    u8* m = g_l4;
    m[0] = 8; m[1] = 0; wr16(m + 2, 0); wr16(m + 4, ping_id); wr16(m + 6, ++ping_seq);
    for (int i = 0; i < 32; i++) m[8 + i] = (u8)('a' + (i % 23));
    wr16(m + 2, csum_done(csum_add(0, m, 40)));
    ping_target = ip; ping_got = false;
    u32 t0 = ticks;
    if (!ip_send(ip, 1, m, 40)) return -1;
    while (!ping_got) {
        if (after(end)) return -1;
        net_nap();
    }
    return (int)((ticks - t0) * 10);
}

// =====================================================================================================================
// 6. UDP, DHCP and DNS
// =====================================================================================================================
// Sends a UDP datagram. src_ip/dmac are only given for DHCP (we have no address yet and must broadcast).
static bool udp_send_raw(u32 src, u32 dst, u16 sport, u16 dport, const u8* data, int len, const u8* dmac) {
    if (len < 0 || len > 1400) return false;
    u8* u = g_l4;
    wr16(u, sport); wr16(u + 2, dport); wr16(u + 4, (u16)(8 + len)); wr16(u + 6, 0);
    memcpy(u + 8, data, len);
    u16 c = l4_checksum(src, dst, 17, u, 8 + len);
    wr16(u + 6, c == 0 ? 0xFFFF : c);
    return ip_output(src, dst, 17, u, 8 + len, dmac);
}
static bool udp_send(u32 dst, u16 sport, u16 dport, const u8* data, int len) {
    if (my_ip == 0) return false;
    u8 mac[6];
    u32 nh = next_hop(dst);
    if (nh == 0) return false;
    if (!arp_lookup(nh, mac)) { arp_request(nh); return false; }
    return udp_send_raw(my_ip, dst, sport, dport, data, len, mac);
}

// ---- DHCP client: a small state machine driven by net_poll ----
// 0 = send DISCOVER, 1 = waiting for OFFER, 2 = sent REQUEST (waiting for ACK), 3 = bound (we have an address)
static int dhcp_state = 0; static u32 dhcp_xid = 0, dhcp_t = 0, dhcp_offer = 0, dhcp_server = 0, dhcp_lease = 0, dhcp_got_at = 0;

// Builds a DHCP message: type 1 = DISCOVER ("anybody there?"), 3 = REQUEST ("I would like that address").
static void dhcp_send(u8 type) {
    u8 p[300];
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = 1; p[2] = 6;                // BOOTREQUEST, Ethernet, 6-byte hardware address
    wr32(p + 4, dhcp_xid);                       // transaction id: lets us recognise the answer
    wr16(p + 10, 0x8000);                        // flags: "please answer by broadcast" (we have no IP yet)
    memcpy(p + 28, my_mac, 6);
    p[236] = 99; p[237] = 130; p[238] = 83; p[239] = 99;     // magic cookie that starts the options
    int o = 240;
    p[o++] = 53; p[o++] = 1; p[o++] = type;
    if (type == 3) {
        p[o++] = 50; p[o++] = 4; wr32(p + o, dhcp_offer); o += 4;       // requested IP
        p[o++] = 54; p[o++] = 4; wr32(p + o, dhcp_server); o += 4;      // which server's offer we take
    }
    p[o++] = 55; p[o++] = 4; p[o++] = 1; p[o++] = 3; p[o++] = 6; p[o++] = 51;   // please tell me: mask, router, DNS, lease time
    p[o++] = 255;
    udp_send_raw(0, 0xFFFFFFFFu, 68, 67, p, 300, BCAST);
}

// An answer from the DHCP server arrived.
static void dhcp_rx(u32 src, const u8* p, int len) {
    if (len < 241 || p[0] != 2 || p[1] != 1 || p[2] != 6) return;
    if (rd32(p + 4) != dhcp_xid || !same_bytes(p + 28, my_mac, 6)) return;
    if (p[236] != 99 || p[237] != 130 || p[238] != 83 || p[239] != 99) return;
    u8 mtype = 0; u32 mask = 0, gw = 0, dns = 0, sid = 0, lease = 0;
    int i = 240;
    while (i < len) {                            // options: code, length, data...   (0 = padding, 255 = end)
        u8 code = p[i];
        if (code == 255) break;
        if (code == 0) { i++; continue; }
        if (i + 1 >= len) break;
        int l = p[i + 1];
        if (i + 2 + l > len) break;              // option runs past the packet: stop
        const u8* d = p + i + 2;
        if (code == 53 && l >= 1) mtype = d[0];
        else if (code == 1 && l >= 4) mask = rd32(d);
        else if (code == 3 && l >= 4) gw = rd32(d);
        else if (code == 6 && l >= 4) dns = rd32(d);
        else if (code == 54 && l >= 4) sid = rd32(d);
        else if (code == 51 && l >= 4) lease = rd32(d);
        i += 2 + l;
    }
    u32 yi = rd32(p + 16);
    if (dhcp_state == 1 && mtype == 2 && yi != 0) {              // OFFER -> ask for it
        dhcp_offer = yi; dhcp_server = sid ? sid : src;
        dhcp_state = 2; dhcp_t = ticks;
        dhcp_send(3);
    } else if (dhcp_state == 2 && mtype == 5 && yi != 0) {       // ACK -> we are configured
        my_ip = yi; my_mask = mask ? mask : 0xFFFFFF00u; my_gw = gw; my_dns = dns;
        dhcp_lease = lease; dhcp_got_at = ticks; dhcp_state = 3;
    } else if (dhcp_state == 2 && mtype == 6) {                  // NAK -> start over
        dhcp_state = 0;
    }
}

// Called by net_poll: starts DHCP when the link is up and re-sends after 3 seconds of silence.
static void dhcp_step() {
    if (dhcp_state == 3) return;
    if (dhcp_state == 0 && net_link()) {
        dhcp_xid = net_rand(); dhcp_state = 1; dhcp_t = ticks; dhcp_send(1);
    } else if ((dhcp_state == 1 || dhcp_state == 2) && (ticks - dhcp_t) > 300) {
        dhcp_state = 0;
    }
}

// ---- DNS: a question in a UDP packet to port 53; the answer carries the IP address (record type A) ----
struct DnsCache { char name[48]; u32 ip; u32 expire; };
static DnsCache dns_cache[8]; static int dns_cache_n = 0;
static u8 dns_q[270]; static int dns_qlen = 0;                    // the question we sent (name + type + class, as it goes on the wire): an answer must repeat exactly this
static u16 dns_id = 0, dns_lport = 0; static int dns_got = 0;   // dns_got: 0 waiting, 1 answer, 2 name does not exist, 3 server error (retry)
static u32 dns_ip_result = 0, dns_ttl_result = 0;

// Moves over a (possibly compressed) name inside a DNS message. Returns the position after it or -1 if it is broken.
static int dns_skip_name(const u8* p, int len, int pos) {
    while (true) {
        if (pos >= len) return -1;
        int l = p[pos];
        if (l == 0) return pos + 1;
        if ((l & 0xC0) == 0xC0) return (pos + 2 <= len) ? pos + 2 : -1;   // pointer to an earlier name: 2 bytes, we do not follow it
        if (l & 0xC0) return -1;
        pos += 1 + l;
        if (pos > len) return -1;
    }
}

// A UDP answer from the DNS server arrived.
static char lower(char c);
static void dns_rx(const u8* p, int len) {
    if (dns_got != 0 || len < 12 || rd16(p) != dns_id) return;
    u16 flags = rd16(p + 2);
    if (!(flags & 0x8000)) return;                               // must be a response
    if ((flags & 15) != 0) { dns_got = ((flags & 15) == 3) ? 2 : 3; return; }   // error code: 3 = name does not exist (final), others (e.g. 2 = server failure) -> try again
    if (rd16(p + 4) != 1) return;
    int an = rd16(p + 6);
    int pos = dns_skip_name(p, len, 12);
    if (pos < 0 || pos + 4 > len) return;
    // the answer must repeat OUR question (same name, same type and class): an answer for some other name is never accepted
    if (dns_qlen <= 0 || pos - 12 + 4 != dns_qlen) return;
    for (int i = 0; i < dns_qlen; i++) if (lower((char)p[12 + i]) != lower((char)dns_q[i])) return;
    if (rd16(p + pos) != 1 || rd16(p + pos + 2) != 1) return;    // we asked type A, class IN
    pos += 4;
    for (int i = 0; i < an && i < 32; i++) {
        pos = dns_skip_name(p, len, pos);
        if (pos < 0 || pos + 10 > len) break;
        u16 type = rd16(p + pos), cls = rd16(p + pos + 2); u32 ttl = rd32(p + pos + 4); int rl = rd16(p + pos + 8);
        pos += 10;
        if (pos + rl > len) break;
        if (type == 1 && cls == 1 && rl == 4) { dns_ip_result = rd32(p + pos); dns_ttl_result = ttl; dns_got = 1; return; }
        pos += rl;                                               // skip CNAME and other records
    }
    dns_got = 2;
}

static void udp_rx(u32 src, u32 dst, const u8* p, int len) {
    (void)dst;
    if (len < 8) return;
    int ul = rd16(p + 4);
    if (ul < 8 || ul > len) return;
    if (rd16(p + 6) != 0 && l4_checksum(src, dst, 17, p, ul) != 0) return;   // checksum 0 = sender did not compute one
    u16 sport = rd16(p), dport = rd16(p + 2);
    if (dport == 68 && sport == 67) dhcp_rx(src, p + 8, ul - 8);
    else if (dns_lport != 0 && dport == dns_lport && src == my_dns && sport == dns_port) dns_rx(p + 8, ul - 8);
    // any other UDP port: nobody listens, drop silently
}

void net_dns_set(u32 ip, u32 port) { my_dns = ip; dns_port = port ? port : 53; }

bool net_parse_ip(const char* t, u32* out) {
    u32 v = 0; int parts = 0;
    while (true) {
        if (*t < '0' || *t > '9') return false;
        u32 n = 0; int digits = 0;
        while (*t >= '0' && *t <= '9') { n = n * 10 + (u32)(*t - '0'); t++; if (++digits > 3) return false; }
        if (n > 255) return false;
        v = (v << 8) | n; parts++;
        if (*t == '.') { t++; if (parts == 4) return false; continue; }
        break;
    }
    if (*t != 0 || parts != 4) return false;
    *out = v; return true;
}
void net_ip_text(u32 ip, char* out) {
    out[0] = 0;
    for (int i = 3; i >= 0; i--) { lcat_num(out, 16, (ip >> (i * 8)) & 255); if (i) lcat(out, 16, "."); }
}

static bool name_ok(const char* n, int* len_out) {              // letters, digits, - _ . only; labels 1..63 chars; total <= 253
    int len = slen(n);
    if (len > 0 && n[len - 1] == '.') len--;
    if (len < 1 || len > 253) return false;
    int label = 0;
    for (int i = 0; i < len; i++) {
        char c = n[i];
        if (c == '.') { if (label == 0) return false; label = 0; continue; }
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok || ++label > 63) return false;
    }
    if (label == 0) return false;
    *len_out = len; return true;
}
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool dns_resolve_raw(const char* name, u32* out) {
#ifdef XIE_TEST_DNS
    // TEST BUILDS ONLY (build.sh with KERNEL_EXTRA=-DXIE_TEST_DNS): names ending in ".test" go to the test machine 10.0.2.2
    { int l = 0; while (name[l]) l++; if (l > 5 && name[l-5]=='.' && name[l-4]=='t' && name[l-3]=='e' && name[l-2]=='s' && name[l-1]=='t') { *out = 0x0A000202u; return true; } }
#endif
    if (net_parse_ip(name, out)) return true;
    int nl;
    if (!name || !name_ok(name, &nl)) return false;
    char key[48]; bool cacheable = nl < 48;
    if (cacheable) {
        for (int i = 0; i < nl; i++) key[i] = lower(name[i]);
        key[nl] = 0;
        for (int i = 0; i < 8; i++)
            if (dns_cache[i].ip && !after(dns_cache[i].expire)) {
                int k = 0; while (key[k] && key[k] == dns_cache[i].name[k]) k++;
                if (key[k] == 0 && dns_cache[i].name[k] == 0) { *out = dns_cache[i].ip; return true; }
            }
    }
    if (!net_wait_up(500) || my_dns == 0) return false;
    u8 q[300];
    for (int attempt = 0; attempt < 3; attempt++) {
        if (!arp_wait(my_dns, 150)) continue;
        dns_id = (u16)net_rand(); dns_lport = (u16)(49152 + net_rand() % 16000); dns_got = 0;
        memset(q, 0, 12);
        wr16(q, dns_id); wr16(q + 2, 0x0100); wr16(q + 4, 1);   // id, flags: recursion desired, 1 question
        int o = 12, i = 0;
        while (i < nl) {                                         // name as length-prefixed labels: 3www6google3com0
            int j = i; while (j < nl && name[j] != '.') j++;
            q[o++] = (u8)(j - i);
            for (int k = i; k < j; k++) q[o++] = (u8)name[k];
            i = j + 1;
        }
        q[o++] = 0; wr16(q + o, 1); wr16(q + o + 2, 1); o += 4;  // type A, class IN
        memcpy(dns_q, q + 12, o - 12); dns_qlen = o - 12;
        udp_send(my_dns, dns_lport, (u16)dns_port, q, o);
        u32 end = ticks + 200;
        while (dns_got == 0 && !after(end)) net_nap();
        if (dns_got == 1) {
            *out = dns_ip_result;
            if (cacheable) {
                DnsCache& c = dns_cache[dns_cache_n++ & 7];
                memcpy(c.name, key, nl + 1); c.ip = dns_ip_result;
                u32 ttl = dns_ttl_result < 10 ? 10 : (dns_ttl_result > 300 ? 300 : dns_ttl_result);
                c.expire = ticks + ttl * 100;
            }
            dns_lport = 0; return true;
        }
        if (dns_got == 2) break;                                 // the server said "no such name": retrying will not help
    }
    dns_lport = 0;
    return false;
}


// =====================================================================================================================
// 6b. Connection log + outbound rules ("what is XIE talking to?")
// Every name lookup, ping and TCP connection is written down (who asked, where to, how many bytes, how it ended).
// The newest NLOG_N entries are kept; the Terminal commands "netlog" and "netblock" show and control them.
// Rules (always on):
//   * The kill switch ("netblock on") refuses every new lookup, ping and connection and cuts the open ones.
//   * Web pages can never reach your own network: when the Browser asks for a private, local or reserved address
//     (10.x, 172.16-31.x, 192.168.x, 127.x, 169.254.x, 0.x, 224 and up), the connection is refused. A web site whose name
//     resolves to such an address is refused too (this stops "DNS rebinding" attacks on your router).
//   * There are still no listening sockets: nobody can connect to XIE.
// =====================================================================================================================
#define NLOG_N 48
enum { NK_DNS = 1, NK_TCP = 2, NK_PING = 3, NK_NOTE = 4 };
enum { NS_OPEN = 0, NS_DONE = 1, NS_REFUSED = 2, NS_FAILED = 3 };
struct NetLogE { u32 seq, t, ip, in_b, out_b, dur; u16 port; u8 kind, state; char who[10]; char host[44]; };
static NetLogE nlog[NLOG_N];
static u32 nlog_seq = 0;
static const char* cur_who = "system";
static char cur_host[44];
static u32 cur_host_ip = 0;
static bool kill_on = false;
static const char* block_why = "";

static void scpy(char* d, const char* s, int cap) { int i = 0; while (s && s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
void net_set_caller(const char* who) { cur_who = (who && who[0]) ? who : "system"; }
static bool who_is(const char* w) { int i = 0; while (cur_who[i] && cur_who[i] == w[i]) i++; return cur_who[i] == 0 && w[i] == 0; }
static NetLogE* nlog_new(u8 kind, u32 ip, u32 port, u8 state, const char* host) {
    NetLogE* e = &nlog[++nlog_seq % NLOG_N];
    memset(e, 0, sizeof(*e));
    e->seq = nlog_seq; e->t = ticks; e->ip = ip; e->port = (u16)port; e->kind = kind; e->state = state;
    scpy(e->who, cur_who, sizeof(e->who));
    if (host && host[0]) scpy(e->host, host, sizeof(e->host));
    return e;
}
static NetLogE* nlog_find(u32 seq) { if (seq == 0) return 0; NetLogE* e = &nlog[seq % NLOG_N]; return e->seq == seq ? e : 0; }
static void nlog_end(u32 seq, u8 state) { NetLogE* e = nlog_find(seq); if (e && e->state == NS_OPEN) { e->state = state; e->dur = ticks - e->t; } }
static void host_note(const char* host, u32 ip) { scpy(cur_host, host, sizeof(cur_host)); cur_host_ip = ip; }
const char* net_block_reason() { return block_why; }
bool net_killed() { return kill_on; }

// addresses a web page must never reach: your own network, this machine, multicast and reserved ranges
static bool addr_special(u32 ip) {
    u32 a = ip >> 24, b = (ip >> 16) & 255;
    if (a == 0 || a == 10 || a == 127 || a >= 224) return true;
    if (a == 172 && b >= 16 && b <= 31) return true;
    if (a == 192 && b == 168) return true;
    if (a == 169 && b == 254) return true;
    if (a == 100 && b >= 64 && b <= 127) return true;         // carrier-grade NAT range (shared ISP addresses)
    return false;
}
static bool rule_refuses(u32 ip) {                            // true = refuse, and block_why says why
#ifndef XIE_TEST_DNS                                          // test builds talk to the test machine 10.0.2.2 from the Browser
    if (who_is("Browser") && addr_special(ip)) { block_why = "web pages may not reach private, local or reserved addresses"; return true; }
#endif
    return false;
}


// the public versions: kill switch, rules and the log around the real lookups
bool dns_resolve(const char* name, u32* out) {
    u32 lit;
    if (name && net_parse_ip(name, &lit)) { *out = lit; return true; }          // an address, not a name: nothing to look up
    if (kill_on) { block_why = "the network is switched off (netblock off turns it on)"; nlog_new(NK_DNS, 0, 53, NS_REFUSED, name); return false; }
    u32 t0 = ticks;
    bool ok = dns_resolve_raw(name, out);
    NetLogE* e = nlog_new(NK_DNS, ok ? *out : 0, 53, ok ? NS_DONE : NS_FAILED, name);
    e->dur = ticks - t0;
    if (ok && rule_refuses(*out)) { e->state = NS_REFUSED; *out = 0; return false; }      // DNS rebinding: a public name that points into your network
    if (ok) host_note(name, *out);
    return ok;
}
int net_ping(u32 ip, u32 timeout) {
    if (kill_on) { block_why = "the network is switched off (netblock off turns it on)"; nlog_new(NK_PING, ip, 0, NS_REFUSED, 0); return -1; }
    u32 t0 = ticks;
    int r = net_ping_raw(ip, timeout);
    NetLogE* e = nlog_new(NK_PING, ip, 0, r >= 0 ? NS_DONE : NS_FAILED, 0);
    e->dur = ticks - t0;
    return r;
}


// for the Network window: entry number i counted from the newest (0 = newest). Returns false when there is no such entry.
bool net_log_get(int i, NetLogView* v) {
    if (i < 0 || (u32)i >= nlog_seq || i >= NLOG_N) return false;
    NetLogE* e = nlog_find(nlog_seq - (u32)i);
    if (!e) return false;
    scpy(v->who, e->who, sizeof(v->who));
    v->what = e->kind; v->state = e->state; v->ago = (ticks - e->t) / 100; v->in_b = e->in_b; v->out_b = e->out_b; v->port = e->port;
    char* d = v->dest; d[0] = 0;
    if (e->host[0]) lcat(d, 44, e->host);
    if (e->ip) {
        char ip[16]; net_ip_text(e->ip, ip);
        bool same = true; for (int k = 0; same && (ip[k] || e->host[k]); k++) if (ip[k] != e->host[k]) same = false;
        if (!same) { if (e->host[0]) lcat(d, 44, " ("); lcat(d, 44, ip); if (e->host[0]) lcat(d, 44, ")"); }
        else if (!e->host[0]) lcat(d, 44, ip);
    }
    if (e->kind == NK_TCP && e->port) { lcat(d, 44, ":"); lcat_num(d, 44, e->port); }
    return true;
}

// "netlog": the newest entries, newest last
static void netlog_print(void (*out)(const char*)) {
    out("Time     Who      What  Destination                   In/Out       Result\n");
    u32 first = nlog_seq > NLOG_N ? nlog_seq - NLOG_N + 1 : 1;
    int shown = 0;
    for (u32 q = first; q <= nlog_seq; q++) {
        NetLogE* e = nlog_find(q); if (!e) continue;
        char l[128]; l[0] = 0;
        u32 ago = (ticks - e->t) / 100;
        char tb[12]; tb[0] = 0; lcat_num(tb, 12, ago); lcat(tb, 12, "s ago");
        lcat(l, 128, tb); while (slen(l) < 9) lcat(l, 128, " ");
        lcat(l, 128, e->who); while (slen(l) < 18) lcat(l, 128, " ");
        lcat(l, 128, e->kind == NK_DNS ? "DNS   " : e->kind == NK_PING ? "PING  " : e->kind == NK_NOTE ? "NOTE  " : "TCP   ");
        char dst[60]; dst[0] = 0;
        if (e->host[0]) lcat(dst, 60, e->host);
        if (e->ip) {
            char ip[16]; net_ip_text(e->ip, ip);
            bool same = true; for (int k = 0; same && (ip[k] || e->host[k]); k++) if (ip[k] != e->host[k]) same = false;
            if (!same) { if (e->host[0]) lcat(dst, 60, " ("); lcat(dst, 60, ip); if (e->host[0]) lcat(dst, 60, ")"); }
            else if (!e->host[0]) lcat(dst, 60, ip);
        }
        if (e->kind == NK_TCP && e->port) { lcat(dst, 60, ":"); lcat_num(dst, 60, e->port); }
        if (slen(dst) > 29) { dst[28] = '~'; dst[29] = 0; }
        while (slen(dst) < 30) lcat(dst, 60, " ");
        lcat(l, 128, dst);
        char by[24]; by[0] = 0;
        if (e->kind == NK_TCP && e->port) { lcat_num(by, 24, e->in_b); lcat(by, 24, "/"); lcat_num(by, 24, e->out_b); }
        while (slen(by) < 13) lcat(by, 24, " ");
        lcat(l, 128, by);
        lcat(l, 128, e->state == NS_OPEN ? "open" : e->state == NS_DONE ? "done" : e->state == NS_REFUSED ? "REFUSED" : "failed");
        lcat(l, 128, "\n");
        out(l); shown++;
    }
    if (!shown) out("(nothing yet: XIE has not talked to anyone since it started)\n");
    out(kill_on ? "The network is switched OFF (netblock off turns it on).\n" : "The network is on. \"netblock on\" cuts it at once.\n");
}

// =====================================================================================================================
// 7. TCP client
// =====================================================================================================================
#define TCP_MAX 4
#define TXB 4096           // bytes we keep until the other side confirms them
#define RXB 4096           // receive buffer (also what we advertise as our window)
#define MSS 1460
enum { S_CLOSED, S_SYN_SENT, S_EST, S_FIN1, S_FIN2, S_CLOSE_WAIT, S_CLOSING, S_LAST_ACK, S_TIME_WAIT };
#define F_FIN 1
#define F_SYN 2
#define F_RST 4
#define F_PSH 8
#define F_ACK 16

struct Tcp {
    u8 used, state, user_closed, fin_queued, fin_sent, fin_acked, rtx_armed, err, dup_acks;
    u16 gen, lport, rport, mss, retries;
    u32 rip, iss, snd_una, snd_nxt, rcv_nxt, snd_wnd;     // snd_una = oldest unconfirmed byte, snd_nxt = next byte to send, rcv_nxt = next byte we expect
    u32 sent_off, tx_len, rx_start, rx_len;               // tx buffer: tx_len bytes, the first sent_off of them already sent
    u32 rtx_at, dead_at, opened_at;
    u8 *tx, *rx;
    u32 logseq;                                           // this connection's entry in the connection log (0 = none)
};
static Tcp conns[TCP_MAX];
static u16 tcp_gen = 0;

void net_kill(bool on) {
    if (on == kill_on) return;
    kill_on = on;
    if (on) { for (int i = 0; i < TCP_MAX; i++) if (conns[i].used && conns[i].state != S_CLOSED) { nlog_end(conns[i].logseq, NS_FAILED); conns[i].state = S_CLOSED; conns[i].err = 1; conns[i].rtx_armed = false; } }
    NetLogE* e = nlog_new(NK_NOTE, 0, 0, NS_DONE, on ? "network switched OFF" : "network switched ON");
    (void)e;
}

static bool seq_le(u32 a, u32 b) { return (int)(b - a) >= 0; }   // sequence numbers wrap around, so compare via subtraction

// Builds one TCP segment and sends it. Returns false if it could not go out (e.g. ARP answer still missing).
static bool tcp_seg(Tcp* c, u8 flags, u32 seq, const u8* data, int len) {
    u8* s = g_l4;
    int hl = (flags & F_SYN) ? 24 : 20;
    if (len < 0 || hl + len > 1480) return false;
    wr16(s, c->lport); wr16(s + 2, c->rport); wr32(s + 4, seq);
    wr32(s + 8, (flags & F_ACK) ? c->rcv_nxt : 0);
    s[12] = (u8)((hl / 4) << 4); s[13] = flags;
    wr16(s + 14, (u16)(RXB - c->rx_len));                        // window: how much room we have left
    wr16(s + 16, 0); wr16(s + 18, 0);
    if (flags & F_SYN) { s[20] = 2; s[21] = 4; wr16(s + 22, MSS); }   // option: our maximum segment size
    if (len) memcpy(s + hl, data, len);
    wr16(s + 16, l4_checksum(my_ip, c->rip, 6, s, hl + len));
    return ip_send(c->rip, 6, s, hl + len);
}
static void tcp_ack_now(Tcp* c) { tcp_seg(c, F_ACK, c->snd_nxt, 0, 0); }

static u32 rto_for(int retries) { return 100u << (retries < 4 ? retries : 3); }   // 1 s, 2 s, 4 s, 8 s, 8 s...
static void tcp_arm(Tcp* c) { c->rtx_armed = true; c->rtx_at = ticks + rto_for(c->retries); }

// Sends as much new data (and finally the FIN) as the peer's window allows.
static void tcp_output(Tcp* c) {
    if (c->state == S_CLOSED || c->state == S_SYN_SENT || c->state == S_TIME_WAIT) return;
    while (true) {
        u32 avail = c->tx_len - c->sent_off;
        u32 limit = c->snd_wnd < 2u * MSS ? c->snd_wnd : 2u * MSS;        // never more than 2 segments in flight (no congestion control)
        if (avail == 0 || c->sent_off >= limit) break;
        u32 n = avail; if (n > c->mss) n = c->mss; if (n > limit - c->sent_off) n = limit - c->sent_off;
        if (!tcp_seg(c, F_ACK | F_PSH, c->snd_nxt, c->tx + c->sent_off, (int)n)) { if (!c->rtx_armed) { c->rtx_armed = true; c->rtx_at = ticks + 10; } return; }
        c->sent_off += n; c->snd_nxt += n;
        if (!c->rtx_armed) tcp_arm(c);
    }
    if (c->fin_queued && !c->fin_sent && c->sent_off == c->tx_len) {
        if (!tcp_seg(c, F_ACK | F_FIN, c->snd_nxt, 0, 0)) { if (!c->rtx_armed) { c->rtx_armed = true; c->rtx_at = ticks + 10; } return; }
        c->fin_sent = 1; c->snd_nxt++;
        if (!c->rtx_armed) tcp_arm(c);
    }
}

static void tcp_free_if_done(Tcp* c) {
    if (c->used && c->state == S_CLOSED && c->user_closed) {
        kfree(c->tx); kfree(c->rx);
        c->tx = 0; c->rx = 0; c->used = 0;
    }
}
static void tcp_abort(Tcp* c, bool send_rst) {
    if (send_rst && c->state != S_CLOSED && c->state != S_SYN_SENT) tcp_seg(c, F_RST | F_ACK, c->snd_nxt, 0, 0);
    nlog_end(c->logseq, NS_FAILED);
    c->state = S_CLOSED; c->err = 1; c->rtx_armed = false;
}

// The retransmit timer fired: resend the oldest unconfirmed thing (SYN, first data segment, or FIN).
static void tcp_timeout(Tcp* c) {
    if (c->retries >= 6 || (c->state == S_SYN_SENT && (ticks - c->opened_at) > 1500)) { tcp_abort(c, true); return; }
    bool ok;
    if (c->state == S_SYN_SENT) ok = tcp_seg(c, F_SYN, c->iss, 0, 0);
    else if (c->sent_off > 0) ok = tcp_seg(c, F_ACK | F_PSH, c->snd_una, c->tx, (int)(c->sent_off < c->mss ? c->sent_off : c->mss));
    else if (c->fin_sent && !c->fin_acked) ok = tcp_seg(c, F_ACK | F_FIN, c->snd_nxt - 1, 0, 0);
    else { c->rtx_armed = false; return; }
    if (!ok) { c->rtx_at = ticks + 10; return; }                  // could not send yet (ARP): try again very soon, not a real retry
    c->retries++;
    tcp_arm(c);
}

static void tcp_timers() {
    for (int i = 0; i < TCP_MAX; i++) {
        Tcp* c = &conns[i];
        if (!c->used) continue;
        if (c->state >= S_FIN1 && c->state != S_CLOSE_WAIT && after(c->dead_at)) c->state = S_CLOSED;   // closing took too long / TIME_WAIT over
        if (c->rtx_armed && after(c->rtx_at)) tcp_timeout(c);
        tcp_free_if_done(c);
    }
}

// Reads the MSS option out of a SYN-ACK (bounds checked); returns 536 (the default) if there is none.
static u16 tcp_parse_mss(const u8* opt, int len) {
    int i = 0;
    while (i < len) {
        u8 k = opt[i];
        if (k == 0) break;
        if (k == 1) { i++; continue; }
        if (i + 1 >= len) break;
        int l = opt[i + 1];
        if (l < 2 || i + l > len) break;
        if (k == 2 && l == 4) { u16 m = rd16(opt + i + 2); if (m >= 64) return m > MSS ? MSS : m; }
        i += l;
    }
    return 536;
}

// A TCP segment arrived for us.
static void tcp_rx(u32 src, u32 dst, const u8* p, int len) {
    if (len < 20) return;
    int off = (p[12] >> 4) * 4;
    if (off < 20 || off > len) return;
    if (l4_checksum(src, dst, 6, p, len) != 0) return;
    u16 sport = rd16(p), dport = rd16(p + 2);
    Tcp* c = 0;
    for (int i = 0; i < TCP_MAX; i++)
        if (conns[i].used && conns[i].state != S_CLOSED && conns[i].rip == src && conns[i].rport == sport && conns[i].lport == dport) { c = &conns[i]; break; }
    if (!c) return;                                              // no such connection: we never listen, so ignore it completely
    u8 flags = p[13]; u32 seq = rd32(p + 4), ack = rd32(p + 8), wnd = rd16(p + 14);
    const u8* data = p + off; int dlen = len - off;

    if (c->state == S_SYN_SENT) {
        if ((flags & F_ACK) && ack != c->iss + 1) return;       // not an answer to our SYN
        if (flags & F_RST) { if (flags & F_ACK) { c->state = S_CLOSED; c->err = 1; c->rtx_armed = false; } return; }
        if ((flags & (F_SYN | F_ACK)) != (F_SYN | F_ACK)) return;
        c->mss = tcp_parse_mss(p + 20, off - 20);
        c->rcv_nxt = seq + 1; c->snd_una = ack; c->snd_wnd = wnd;
        c->state = S_EST; c->retries = 0; c->rtx_armed = false;
        tcp_ack_now(c);
        return;
    }

    if (flags & F_RST) {                                         // a reset is only believed when its sequence number is EXACTLY the one we expect (RFC 5961)
        if (seq == c->rcv_nxt) { c->state = S_CLOSED; c->err = 1; c->rtx_armed = false; }          // exactly the number we expect: believed
        else if ((u32)(seq - c->rcv_nxt) < RXB) tcp_ack_now(c);                                  // inside the window but not exact: could be forged. Answer with a plain ACK; a real peer then resends the reset with the right number
        return;
    }
    if (flags & F_SYN) { tcp_ack_now(c); return; }               // duplicate SYN-ACK: just ack again
    if (!(flags & F_ACK)) return;

    // ---- the acknowledgement: how much of our data did the other side confirm? ----
    if (seq_le(c->snd_una, ack) && seq_le(ack, c->snd_nxt)) {
        u32 n = ack - c->snd_una;
        if (n > 0) {
            u32 dacked = n; bool finacked = false;
            if (c->fin_sent && ack == c->snd_nxt) { finacked = true; dacked = n - 1; }
            if (dacked > c->sent_off) dacked = c->sent_off;
            memmove(c->tx, c->tx + dacked, c->tx_len - dacked);
            c->tx_len -= dacked; c->sent_off -= dacked;
            c->snd_una = ack; c->retries = 0; c->dup_acks = 0;
            if (c->snd_una == c->snd_nxt) c->rtx_armed = false; else tcp_arm(c);
            if (finacked) {
                c->fin_acked = 1;
                if (c->state == S_FIN1) { c->state = S_FIN2; }
                else if (c->state == S_CLOSING) { c->state = S_TIME_WAIT; c->dead_at = ticks + 200; }
                else if (c->state == S_LAST_ACK) { c->state = S_CLOSED; }
            }
        }
        else if (dlen == 0 && !(flags & F_FIN) && c->sent_off > 0 && ack == c->snd_una && wnd == c->snd_wnd) {
            // the same ACK again and again = a segment got lost but later ones arrive: after 3 repeats resend it at once ("fast retransmit")
            if (++c->dup_acks == 3) tcp_seg(c, F_ACK | F_PSH, c->snd_una, c->tx, (int)(c->sent_off < c->mss ? c->sent_off : c->mss));
        }
        c->snd_wnd = wnd;
    }

    // ---- incoming data (only in-order bytes are kept; anything else is dropped and re-requested by a duplicate ACK) ----
    bool need_ack = false;
    bool can_recv = (c->state == S_EST || c->state == S_FIN1 || c->state == S_FIN2);
    bool fin_ok = (flags & F_FIN) != 0;
    if (dlen > 0 || fin_ok) need_ack = true;
    if (dlen > 0 && can_recv) {
        int d = (int)(c->rcv_nxt - seq);                         // > 0: the start of this segment is old data we already have
        if (d < 0) { fin_ok = false; }                           // a gap: wait for the missing part
        else if (d < dlen) {
            u32 take = (u32)(dlen - d);
            if (c->user_closed) { c->rcv_nxt += take; }          // nobody will read it any more: just confirm it
            else {
                u32 space = RXB - c->rx_len;
                if (take > space) { take = space; fin_ok = false; }
                for (u32 i = 0; i < take; i++) c->rx[(c->rx_start + c->rx_len + i) % RXB] = data[d + i];
                c->rx_len += take; c->rcv_nxt += take;
                { NetLogE* le = nlog_find(c->logseq); if (le) le->in_b += take; }
            }
            if ((u32)d + take < (u32)dlen) fin_ok = false;
        }
    }
    if (fin_ok && (seq + (u32)dlen) == c->rcv_nxt && (can_recv || c->state == S_CLOSING || c->state == S_TIME_WAIT)) {
        if (can_recv) {
            c->rcv_nxt++;                                        // the FIN uses one sequence number
            if (c->state == S_EST) c->state = S_CLOSE_WAIT;
            else if (c->state == S_FIN1) { if (c->fin_acked) { c->state = S_TIME_WAIT; c->dead_at = ticks + 200; } else c->state = S_CLOSING; }
            else if (c->state == S_FIN2) { c->state = S_TIME_WAIT; c->dead_at = ticks + 200; }
        }
    }
    if (need_ack) tcp_ack_now(c);
    tcp_output(c);
    tcp_free_if_done(c);
}

static Tcp* tcp_get(int h) {
    if (h < 0) return 0;
    Tcp* c = &conns[h & 3];
    if (!c->used || c->user_closed || c->gen != (u16)(h >> 2)) return 0;
    return c;
}

int tcp_open(u32 ip, u32 port) {
    if (!net_up() || port == 0 || port > 65535) return -1;
    const char* hn = (ip == cur_host_ip) ? cur_host : 0;
    if (kill_on) { block_why = "the network is switched off (netblock off turns it on)"; nlog_new(NK_TCP, ip, port, NS_REFUSED, hn); return -1; }
    if (ip == 0 || ip == 0xFFFFFFFFu || rule_refuses(ip)) { if (ip == 0 || ip == 0xFFFFFFFFu) block_why = "bad address"; nlog_new(NK_TCP, ip, port, NS_REFUSED, hn); return -1; }
    Tcp* c = 0; int idx = -1;
    for (int i = 0; i < TCP_MAX; i++) if (!conns[i].used) { c = &conns[i]; idx = i; break; }
    if (!c) return -1;
    u8* tx = (u8*)kmalloc(TXB); u8* rx = (u8*)kmalloc(RXB);
    if (!tx || !rx) { kfree(tx); kfree(rx); return -1; }
    memset(c, 0, sizeof(Tcp));
    c->tx = tx; c->rx = rx; c->used = 1; c->state = S_SYN_SENT;
    c->gen = (u16)(++tcp_gen & 0x1FFF); if (c->gen == 0) c->gen = ++tcp_gen;
    while (true) {                                               // random source port that no other connection uses
        c->lport = (u16)(49152 + net_rand() % 16000);
        bool clash = false;
        for (int i = 0; i < TCP_MAX; i++) if (&conns[i] != c && conns[i].used && conns[i].lport == c->lport) clash = true;
        if (!clash) break;
    }
    c->rport = (u16)port; c->rip = ip; c->mss = 536;
    c->iss = net_rand();                                         // random start sequence number (hard to guess for attackers)
    c->snd_una = c->iss; c->snd_nxt = c->iss + 1;
    c->opened_at = ticks; c->retries = 0;
    c->logseq = nlog_new(NK_TCP, ip, port, NS_OPEN, hn)->seq;
    if (tcp_seg(c, F_SYN, c->iss, 0, 0)) tcp_arm(c);
    else { c->rtx_armed = true; c->rtx_at = ticks + 10; }       // ARP answer missing: the timer retries very soon
    return (int)(((u32)c->gen << 2) | (u32)idx);
}

int tcp_state(int h) {
    Tcp* c = tcp_get(h);
    if (!c) return TCP_CLOSED;
    if (c->state == S_SYN_SENT) return TCP_CONNECTING;
    if (c->state == S_EST || c->state == S_CLOSE_WAIT) return TCP_OPEN;
    return TCP_CLOSED;
}

bool tcp_wait_open(int h, u32 hundredths) {
    u32 end = ticks + hundredths;
    while (true) {
        int s = tcp_state(h);
        if (s == TCP_OPEN) return true;
        if (s == TCP_CLOSED || after(end)) return false;
        net_nap();
    }
}

int tcp_write(int h, const void* data, int len) {
    Tcp* c = tcp_get(h);
    if (!c || len < 0) return -1;
    if (c->state == S_SYN_SENT) return 0;
    if (c->state != S_EST && c->state != S_CLOSE_WAIT) return -1;
    if (c->fin_queued) return -1;
    u32 room = TXB - c->tx_len;
    u32 n = (u32)len < room ? (u32)len : room;
    if (n) { memcpy(c->tx + c->tx_len, data, n); c->tx_len += n; tcp_output(c); NetLogE* le = nlog_find(c->logseq); if (le) le->out_b += n; }
    return (int)n;
}

int tcp_read(int h, void* buf, int max) {
    Tcp* c = tcp_get(h);
    if (!c || max < 0) return -1;
    net_poll();
    if (c->rx_len == 0) {
        if (c->state == S_SYN_SENT || c->state == S_EST) return 0;
        return -1;
    }
    u32 n = c->rx_len < (u32)max ? c->rx_len : (u32)max;
    bool was_tight = (RXB - c->rx_len) < MSS;
    for (u32 i = 0; i < n; i++) ((u8*)buf)[i] = c->rx[(c->rx_start + i) % RXB];
    c->rx_start = (c->rx_start + n) % RXB; c->rx_len -= n;
    if (was_tight && (RXB - c->rx_len) >= MSS) tcp_ack_now(c);    // tell the sender there is room again (window update)
    return (int)n;
}

void tcp_close(int h) {
    Tcp* c = tcp_get(h);
    if (!c) return;
    c->user_closed = 1; c->rx_len = 0;
    nlog_end(c->logseq, c->state == S_SYN_SENT ? NS_FAILED : NS_DONE);
    if (c->state == S_SYN_SENT) { c->state = S_CLOSED; c->rtx_armed = false; }
    else if (c->state == S_EST) { c->state = S_FIN1; c->fin_queued = 1; c->dead_at = ticks + 2000; }
    else if (c->state == S_CLOSE_WAIT) { c->state = S_LAST_ACK; c->fin_queued = 1; c->dead_at = ticks + 2000; }
    tcp_output(c);
    tcp_free_if_done(c);
}

// =====================================================================================================================
// 8. HTTP/1.0 GET (a test helper, not a browser)
// =====================================================================================================================
static bool http_text_ok(const char* s, int max, bool path) {  // no spaces/control characters: stops header injection
    int n = slen(s);
    if (n < 1 || n > max) return false;
    if (path && s[0] != '/') return false;
    for (int i = 0; i < n; i++) if ((unsigned char)s[i] <= 32 || (unsigned char)s[i] == 127) return false;
    return true;
}

int net_fetch_http_port(const char* host, const char* path, u32 port, char* buf, int max) {
    if (!buf || max < 2) return -4;
    buf[0] = 0;
    if (!host || !path || !http_text_ok(host, 100, false) || !http_text_ok(path, 300, true) || port == 0 || port > 65535) return -4;
    if (!net_wait_up(500)) return -1;
    u32 ip;
    if (!dns_resolve(host, &ip)) return -2;
    host_note(host, ip);
    int h = tcp_open(ip, port);
    if (h < 0) return -3;
    if (!tcp_wait_open(h, 800)) { tcp_close(h); return -3; }
    char req[560]; req[0] = 0;
    lcat(req, sizeof(req), "GET "); lcat(req, sizeof(req), path); lcat(req, sizeof(req), " HTTP/1.0\r\nHost: "); lcat(req, sizeof(req), host);
    lcat(req, sizeof(req), "\r\nUser-Agent: XIE\r\nConnection: close\r\n\r\n");
    int rl = slen(req), sent = 0;
    u32 t = ticks; const u32 t0w = ticks;
    while (sent < rl) {
        int n = tcp_write(h, req + sent, rl - sent);
        if (n < 0) { tcp_close(h); return -3; }
        if ((ticks - t0w) > 1500) { tcp_close(h); return -3; }
        if (n > 0) { sent += n; t = ticks; }
        else if ((ticks - t) > 500) { tcp_close(h); return -3; }
        else net_nap();
    }
    // Overall time limit: the idle timer below is reset by every byte, so a hostile site that drips one byte every few seconds could keep us
    // here (and the whole screen frozen) for days. Whatever happens, give up after 15 seconds.
    int total = 0; u32 last = ticks; const u32 started = ticks;
    while (total < max - 1) {
        if ((ticks - started) > 1500) { tcp_close(h); buf[0] = 0; return -3; }
        int n = tcp_read(h, buf + total, max - 1 - total);
        if (n > 0) { total += n; last = ticks; }
        else if (n < 0) break;
        else if ((ticks - last) > 800) break;
        else net_nap();
    }
    tcp_close(h);
    buf[total] = 0;
    return total;
}
int net_fetch_http(const char* host, const char* path, char* buf, int max) { return net_fetch_http_port(host, path, 80, buf, max); }

// =====================================================================================================================
// HTTPS: the same request as above, inside a TLS 1.3 connection (gfx_tls.cpp). The certificate is checked against the site name and
// the built-in list of authorities. There is NO click-through for a bad certificate: the page simply does not load.
// =====================================================================================================================
extern void shell_datetime_utc(int* y, int* mo, int* d, int* h24, int* mi, int* s);   // gfx_shell.cpp: the CMOS clock = UTC (certificates are checked against UTC, never local time)
// The TLS 1.3 handshake, the certificate checks and the record encryption run in their OWN sandbox box (uapp_tls.cpp, ring 3), not in the kernel:
// that is the code that reads the most hostile data on the whole machine (whatever a web server, or someone on the wire, sends back).
// The kernel only opens the TCP connection and passes the bytes through (net_io_send / net_io_recv, see gfx_uapp.cpp UAS_NET_*).
int net_io_send(int h, const void* d, int n) { int r = tcp_write(h, d, n); if (r == 0) net_nap(); return r; }
int net_io_recv(int h, void* b, int n) { int r = tcp_read(h, b, n); if (r == 0) net_nap(); return r; }
int net_tls_err = 0, net_tls_cert = 0;                         // details of the last https failure (for the error page)
bool net_https_clean = false;                                  // the server ended the page with a proper close_notify
static char net_tls_text[420];
const char* net_tls_error_text() { return net_tls_text[0] ? net_tls_text : "The secure connection failed."; }
int uapp_tls_fetch(int h, const char* host, const char* path, unsigned int date, unsigned int time, char* out, int max, int* err, int* cert, bool* clean, char* text);   // gfx_uapp.cpp

int net_fetch_https_port(const char* host, const char* path, u32 port, char* buf, int max) {
    net_tls_err = 0; net_tls_cert = 0; net_https_clean = false; net_tls_text[0] = 0;
    if (!buf || max < 2) return -4;
    buf[0] = 0;
    if (!host || !path || !http_text_ok(host, 100, false) || !http_text_ok(path, 300, true) || port == 0 || port > 65535) return -4;
    if (!net_wait_up(500)) return -1;
    u32 ip;
    if (!dns_resolve(host, &ip)) return -2;
    host_note(host, ip);
    int h = tcp_open(ip, port);
    if (h < 0) return -3;
    if (!tcp_wait_open(h, 800)) { tcp_close(h); return -3; }
    int y, mo, d, hh, mi, s; shell_datetime_utc(&y, &mo, &d, &hh, &mi, &s);
    unsigned int date = (unsigned)y * 10000u + (unsigned)mo * 100u + (unsigned)d, time = (unsigned)hh * 10000u + (unsigned)mi * 100u + (unsigned)s;
    int rc = uapp_tls_fetch(h, host, path, date, time, buf, max, &net_tls_err, &net_tls_cert, &net_https_clean, net_tls_text);
    tcp_close(h);
    if (rc >= 0) buf[rc] = 0; else buf[0] = 0;
    return rc;
}


// =====================================================================================================================
// public: start-up, polling and status
// =====================================================================================================================
static bool in_poll = false;

void net_init() {
    if (nic_ok) return;
    rng_state ^= ticks;
    usb_gen_seen = usb_net_generation();
    if (usb_net_present()) {                                     // a USB Ethernet adapter was plugged in at start-up: use it (cable only)
        usb_nic = true; nic_ok = true; memcpy(my_mac, usb_net_mac(), 6);
    } else {
        pci_scan();
        nic_ok = e1000_ok = nic_init();
    }
    net_rand();
    dhcp_state = 0;
}

// The network cable side changed (USB adapter plugged in or pulled out): forget the old link completely and ask DHCP again.
static void net_link_reset() {
    my_ip = my_mask = my_gw = my_dns = 0; dhcp_state = 0; dhcp_offer = 0; dns_got = 0; dns_lport = 0; ping_got = false;
    memset(arp_cache, 0, sizeof arp_cache);
    for (int i = 0; i < TCP_MAX; i++) if (conns[i].used && conns[i].state != S_CLOSED) { nlog_end(conns[i].logseq, NS_FAILED); conns[i].state = S_CLOSED; conns[i].err = 1; conns[i].rtx_armed = false; }
}
static u32 hp_next = 0;
static void net_hotplug() {
    if (!after(hp_next)) return;
    hp_next = ticks + 100;                                       // once a second
    usb_hotplug_poll();
    u32 g = usb_net_generation();
    if (g == usb_gen_seen) return;
    usb_gen_seen = g;
    if (usb_net_present()) {                                     // an adapter appeared: use it from now on
        usb_nic = true; nic_ok = true; memcpy(my_mac, usb_net_mac(), 6);
        net_link_reset();
        nlog_new(NK_NOTE, 0, 0, NS_DONE, "USB Ethernet adapter plugged in");
    } else if (usb_nic) {                                        // it was pulled out
        usb_nic = false; nic_ok = e1000_ok;
        net_link_reset();
        nlog_new(NK_NOTE, 0, 0, NS_DONE, "USB Ethernet adapter unplugged");
    }
}

void net_poll() {
    if (!in_poll) net_hotplug();
    if (!nic_ok || in_poll) return;
    in_poll = true;
    if (usb_nic) {
        static u8 ubuf[2048];
        for (int n = 0; n < 32; n++) {                           // same rule: at most 32 frames per call
            int len = usb_net_recv(ubuf, (int)sizeof ubuf);
            if (len <= 0) break;
            st_rx++; eth_rx(ubuf, len);
        }
    } else for (int n = 0; n < 32; n++) {                        // handle at most 32 frames per call so we never hog the CPU
        volatile RxDesc* d = &rxd[rx_cur];
        if (!(d->status & 1)) break;
        u32 len = d->length; u8 st = d->status, er = d->errors;
        if (dbg_drop_every && ++dbg_drop_count % dbg_drop_every == 0) st_rx_drop++;    // (test aid, off by default)
        else if ((st & 2) && er == 0 && len >= 14 && len <= BUFSZ) { st_rx++; eth_rx(rx_buf[rx_cur], (int)len); }
        else st_rx_drop++;
        d->status = 0;
        reg_w(E_RDT, rx_cur);                                    // give the buffer back to the card
        rx_cur = (rx_cur + 1) % RXN;
    }
    dhcp_step();
    tcp_timers();
    in_poll = false;
}

bool net_present() { return nic_ok; }
bool net_link() { return nic_ok && (usb_nic || (reg_r(E_STATUS) & 2)); }   // (a USB adapter reports no link state here: it is treated as always linked)
bool net_up() { return nic_ok && my_ip != 0; }
u32 net_ip() { return my_ip; }
u32 net_mask() { return my_mask; }
u32 net_gateway() { return my_gw; }
u32 net_dns_server() { return my_dns; }
const u8* net_mac() { return my_mac; }

bool net_wait_up(u32 hundredths) {
    u32 end = ticks + hundredths;
    while (!net_up()) {
        if (!nic_ok || after(end)) return false;
        net_nap();
    }
    return true;
}

// =====================================================================================================================
// 9. terminal commands: net, ping, nslookup, httpget (kernel.cpp calls net_command; `out` prints text)
// =====================================================================================================================
#define HTTPGET_BUF 262144       // httpget can download up to 256 KB (it only prints the first lines)
static const char* hexd = "0123456789abcdef";
static void lcat_hex(char* d, int cap, u32 v, int digits) {
    char t[9]; int n = 0;
    for (int i = digits - 1; i >= 0; i--) t[n++] = hexd[(v >> (i * 4)) & 15];
    t[n] = 0; lcat(d, cap, t);
}

// Splits "a b c" into up to 4 words (each at most 63 chars). Returns the number of words.
static int split_words(const char* s, char w[4][64]) {
    int n = 0;
    while (*s && n < 4) {
        while (*s == ' ') s++;
        if (!*s) break;
        int k = 0;
        while (*s && *s != ' ') { if (k < 63) w[n][k++] = *s; s++; }
        w[n][k] = 0; n++;
    }
    return n;
}
static bool word_is(const char* a, const char* b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static bool parse_num(const char* s, u32* v) {
    if (!*s) return false;
    u32 n = 0;
    for (; *s; s++) { if (*s < '0' || *s > '9' || n > 100000) return false; n = n * 10 + (u32)(*s - '0'); }
    *v = n; return true;
}

static void cmd_status(void (*out)(const char*), const char* arg) {
    char l[96];
    if (arg && word_is(arg, "pci")) {
        for (int i = 0; i < pci_n; i++) {
            l[0] = 0;
            lcat_hex(l, 96, pci_list[i].bus, 2); lcat(l, 96, ":"); lcat_hex(l, 96, pci_list[i].dev, 2); lcat(l, 96, "."); lcat_num(l, 96, pci_list[i].fn);
            lcat(l, 96, "  "); lcat_hex(l, 96, pci_list[i].vendor, 4); lcat(l, 96, ":"); lcat_hex(l, 96, pci_list[i].device, 4);
            lcat(l, 96, "  class "); lcat_hex(l, 96, pci_list[i].cls, 2); lcat(l, 96, "\n");
            out(l);
        }
        return;
    }
    l[0] = 0; lcat_num(l, 96, pci_n); lcat(l, 96, " PCI devices found (net pci lists them). Network card: ");
    lcat(l, 96, nic_ok ? (usb_nic ? "USB Ethernet adapter (CDC-ECM)\n" : "Intel e1000\n") : "none\n"); out(l);
    if (!nic_ok) { out("No network card. Plug in a USB Ethernet adapter (XIE notices it within a second or two), or in QEMU: -nic user,model=e1000.\n"); return; }
    l[0] = 0; lcat(l, 96, "MAC "); for (int i = 0; i < 6; i++) { lcat_hex(l, 96, my_mac[i], 2); if (i < 5) lcat(l, 96, ":"); }
    lcat(l, 96, net_link() ? "  link: up\n" : "  link: DOWN\n"); out(l);
    char t[16];
    l[0] = 0; lcat(l, 96, "IP "); net_ip_text(my_ip, t); lcat(l, 96, t);
    lcat(l, 96, "  mask "); net_ip_text(my_mask, t); lcat(l, 96, t);
    lcat(l, 96, "  gw "); net_ip_text(my_gw, t); lcat(l, 96, t); lcat(l, 96, "\n"); out(l);
    l[0] = 0; lcat(l, 96, "DNS "); net_ip_text(my_dns, t); lcat(l, 96, t); lcat(l, 96, " port "); lcat_num(l, 96, dns_port);
    lcat(l, 96, my_ip ? "  (DHCP done)\n" : "  (waiting for DHCP...)\n"); out(l);
    l[0] = 0; lcat(l, 96, "frames: rx "); lcat_num(l, 96, st_rx); lcat(l, 96, " tx "); lcat_num(l, 96, st_tx);
    lcat(l, 96, "  dropped: rx "); lcat_num(l, 96, st_rx_drop); lcat(l, 96, " tx "); lcat_num(l, 96, st_tx_drop); lcat(l, 96, "\n"); out(l);
}

// Prints the first lines of an HTTP answer (unprintable bytes become '.', long lines are cut).
static void print_head(const char* s, int total, void (*out)(const char*)) {
    char l[80]; int shown = 0, i = 0;
    while (i < total && shown < 12) {
        int k = 0;
        while (i < total && s[i] != '\n') { unsigned char ch = (unsigned char)s[i++]; if (ch == '\r') continue; if (k < 76) l[k++] = (ch >= 32 && ch < 127) ? (char)ch : '.'; }
        i++;
        l[k++] = '\n'; l[k] = 0;
        out(l); shown++;
    }
}

static bool net_command_inner(const char* cmd, void (*out)(const char*));
bool net_command(const char* cmd, void (*out)(const char*)) {
    const char* old = cur_who; cur_who = "Terminal";
    bool r = net_command_inner(cmd, out);
    cur_who = old;
    return r;
}
static bool net_command_inner(const char* cmd, void (*out)(const char*)) {
    char w[4][64];
    int n = split_words(cmd, w);
    if (n == 0) return false;
    char l[96];
    if (word_is(w[0], "net")) {
        if (n >= 4 && word_is(w[1], "dns")) {                       // net dns <ip> [port]: point the resolver somewhere else (testing)
            u32 ip, port = 53;
            if (!net_parse_ip(w[2], &ip) || (n == 4 && (!parse_num(w[3], &port) || port == 0 || port > 65535))) { out("usage: net dns <ip> [port]\n"); return true; }
            net_dns_set(ip, port); out("DNS server changed.\n"); return true;
        }
        if (n == 3 && word_is(w[1], "drop")) {                      // net drop <N>: test aid, drop every Nth incoming frame (0 = off)
            u32 v; if (!parse_num(w[2], &v)) { out("usage: net drop <N>\n"); return true; }
            dbg_drop_every = v; out("ok\n"); return true;
        }
        cmd_status(out, n >= 2 ? w[1] : 0);
        return true;
    }
#ifdef XIE_TEST_NETRULES
    if (word_is(w[0], "asbrowser") && n >= 3) {                  // TEST BUILD ONLY: asbrowser tcp <ip> | asbrowser dns <name>  (acts as the Browser)
        const char* old = cur_who; cur_who = "Browser"; u32 ip = 0;
        if (word_is(w[1], "tcp")) { if (net_parse_ip(w[2], &ip)) { int h = tcp_open(ip, 80); out(h < 0 ? "tcp_open refused\n" : "tcp_open allowed\n"); if (h >= 0) tcp_close(h); } }
        else if (word_is(w[1], "dns")) { out(dns_resolve(w[2], &ip) ? "dns allowed\n" : "dns refused\n"); }
        cur_who = old; return true;
    }
#endif
    if (word_is(w[0], "netlog")) { netlog_print(out); return true; }
    if (word_is(w[0], "netblock")) {                                // netblock on | off: the kill switch
        if (n >= 2 && word_is(w[1], "on")) { net_kill(true); out("Network switched OFF. Nothing can connect out until you type: netblock off\n"); }
        else if (n >= 2 && word_is(w[1], "off")) { net_kill(false); out("Network switched ON.\n"); }
        else out(kill_on ? "The network is switched OFF. Type: netblock off\n" : "The network is on. Type: netblock on to cut it.\n");
        return true;
    }
    if (word_is(w[0], "ping")) {
        if (n < 2) { out("usage: ping <host or ip>\n"); return true; }
        if (!net_present()) { out("No network card.\n"); return true; }
        if (!net_wait_up(500)) { out("Network is not up (no DHCP answer yet).\n"); return true; }
        u32 ip;
        if (!dns_resolve(w[1], &ip)) { out("Cannot find that host.\n"); return true; }
        char t[16]; net_ip_text(ip, t);
        for (int i = 0; i < 4; i++) {
            int ms = net_ping(ip, 200);
            l[0] = 0;
            if (ms < 0) { lcat(l, 96, "Request to "); lcat(l, 96, t); lcat(l, 96, " timed out.\n"); }
            else {
                lcat(l, 96, "Reply from "); lcat(l, 96, t); lcat(l, 96, ": time");
                if (ms == 0) lcat(l, 96, "<10"); else { lcat(l, 96, "="); lcat_num(l, 96, (u32)ms); }
                lcat(l, 96, " ms\n");
            }
            out(l);
            if (i < 3) wait_ticks(50);
        }
        return true;
    }
    if (word_is(w[0], "nslookup")) {
        if (n < 2) { out("usage: nslookup <name>\n"); return true; }
        if (!net_present()) { out("No network card.\n"); return true; }
        u32 ip;
        if (dns_resolve(w[1], &ip)) { char t[16]; net_ip_text(ip, t); l[0] = 0; lcat(l, 96, w[1]); lcat(l, 96, " -> "); lcat(l, 96, t); lcat(l, 96, "\n"); out(l); }
        else out("Name not found (or no DNS answer).\n");
        return true;
    }
    if (word_is(w[0], "httpget")) {
        u32 port = 80;
        if (n < 3 || (n == 4 && (!parse_num(w[3], &port) || port == 0 || port > 65535))) { out("usage: httpget <host> <path> [port]\n"); return true; }
        if (!net_present()) { out("No network card.\n"); return true; }
        char* buf = (char*)kmalloc(HTTPGET_BUF);
        if (!buf) { out("Out of memory.\n"); return true; }
        u32 t0 = ticks;
        int r = net_fetch_http_port(w[1], w[2], port, buf, HTTPGET_BUF);
        if (r < 0) out(r == -1 ? "Network is not up.\n" : r == -2 ? "Cannot resolve that host.\n" : r == -3 ? "Cannot connect (or connection failed).\n" : "Bad host or path.\n");
        else {
            print_head(buf, r, out);
            // body checksum (sum of all body bytes) so a big download can be verified against the original
            int b = 0; while (b + 3 < r && !(buf[b] == '\r' && buf[b + 1] == '\n' && buf[b + 2] == '\r' && buf[b + 3] == '\n')) b++;
            u32 sum = 0; for (int i = b + 4; i < r; i++) sum += (u8)buf[i];
            l[0] = 0; lcat(l, 96, "[received "); lcat_num(l, 96, (u32)r); lcat(l, 96, " bytes, body sum "); lcat_num(l, 96, sum);
            lcat(l, 96, ", "); lcat_num(l, 96, (ticks - t0) * 10); lcat(l, 96, " ms]\n"); out(l);
        }
        kfree(buf);
        return true;
    }
    return false;
}
