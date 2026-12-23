// PC fuzz harness for XIE's network stack (gfx_net.cpp included directly so the static functions can be reached).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define main xie_unused_main
volatile unsigned int ticks = 1000;
void wait_ticks(unsigned int h) { ticks += h ? h : 1; }
void* kmalloc(unsigned int n) { return malloc(n); }
void kfree(void* p) { free(p); }
extern "C" void crypto_random(void* b, size_t n) { for (size_t i = 0; i < n; i++) ((unsigned char*)b)[i] = (unsigned char)rand(); }
bool usb_net_present() { return false; }
const unsigned char* usb_net_mac() { return 0; }
bool usb_net_send(const unsigned char*, int) { return false; }
int usb_net_recv(unsigned char*, int) { return 0; }
unsigned int usb_net_generation() { return 0; }
void usb_hotplug_poll() {}
extern "C" void crypto_random_add(const void*, size_t) {}
int uapp_tls_fetch(int, const char*, const char*, unsigned int, unsigned int, char*, int, int*, int*, bool*, char*) { return -1; }
void shell_datetime_utc(int* y, int* mo, int* d, int* h, int* mi, int* s) { *y = 2026; *mo = 12; *d = 23; *h = 12; *mi = 0; *s = 0; }
#include "gfx_net.cpp"
#undef main

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 11); }

static volatile uint8_t fake_regs[0x10000];
static u8 txmem[TXN][BUFSZ];
static volatile RxDesc rxdm[RXN]; static volatile TxDesc txdm[TXN];

static void fake_nic() {
    nic_regs = fake_regs; nic_ok = true;
    txd = txdm; rxd = rxdm;
    for (int k = 0; k < TXN; k++) { tx_buf[k] = txmem[k]; txdm[k].status = 1; }
    const u8 mac[6] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56 }; memcpy(my_mac, mac, 6);
    my_ip = 0x0A00020F; my_mask = 0xFFFFFF00; my_gw = 0x0A000202; my_dns = 0x0A000203;
}
static void free_tx() { for (int k = 0; k < TXN; k++) txdm[k].status = 1; }

// ---- builders for plausible frames; the mutators then break them ----
static int build_ip(u8* f, u8 proto, const u8* l4, int l4len, u32 src, u32 dst) {
    memcpy(f, my_mac, 6); const u8 gwm[6] = { 0x52, 0x55, 0x0A, 0, 2, 2 }; memcpy(f + 6, gwm, 6); f[12] = 8; f[13] = 0;
    u8* ip = f + 14; ip[0] = 0x45; ip[1] = 0; wr16(ip + 2, (u16)(20 + l4len)); wr16(ip + 4, (u16)rnd()); wr16(ip + 6, 0); ip[8] = 64; ip[9] = proto;
    wr16(ip + 10, 0); wr32(ip + 12, src); wr32(ip + 16, dst);
    u32 sum = 0; for (int i = 0; i < 20; i += 2) sum += rd16(ip + i); while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16); wr16(ip + 10, (u16)~sum);
    memcpy(ip + 20, l4, l4len); return 14 + 20 + l4len;
}
static u16 csum_l4(u32 src, u32 dst, u8 proto, const u8* p, int len) {
    u32 sum = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + proto + len;
    for (int i = 0; i + 1 < len; i += 2) sum += rd16(p + i); if (len & 1) sum += p[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16); return (u16)~sum;
}
static void fix_l4(u8* f, int flen, u8 proto, int csoff) {   // re-sign the L4 checksum so the packet gets past the first check
    u8* ip = f + 14; int hl = (ip[0] & 15) * 4; if (flen < 14 + hl) return; u8* l4 = ip + hl; int l4len = flen - 14 - hl; if (l4len < csoff + 2) return;
    wr16(l4 + csoff, 0); wr16(l4 + csoff, csum_l4(rd32(ip + 12), rd32(ip + 16), proto, l4, l4len));
}
static void mutate(u8* f, int* n, int maxn) {
    int k = 1 + rnd() % 4;
    while (k--) switch (rnd() % 6) {
        case 0: if (*n) f[rnd() % *n] = (u8)rnd(); break;
        case 1: if (*n) f[rnd() % *n] ^= (u8)(1u << (rnd() % 8)); break;
        case 2: if (*n > 1) *n = 1 + rnd() % *n; break;
        case 3: if (*n < maxn - 8) { int a = rnd() % 8; for (int i = 0; i < a; i++) f[(*n)++] = (u8)rnd(); } break;
        case 4: if (*n > 20) { int p = rnd() % *n; f[p] = (rnd() & 1) ? 0xFF : 0x00; } break;
        case 5: if (*n > 14 + 20) { int p = 14 + (rnd() % 20); f[p] = (u8)rnd(); } break;
    }
}
static void setup_conn(Tcp* c, u32 rip, u16 rport, u16 lport) {
    memset(c, 0, sizeof *c); c->used = 1; c->state = S_EST; c->rip = rip; c->rport = rport; c->lport = lport; c->mss = 1460; c->gen = 1;
    c->iss = rnd(); c->snd_una = c->snd_nxt = c->iss + 1; c->rcv_nxt = rnd(); c->snd_wnd = 65535;
    c->tx = (u8*)calloc(TXB, 1); c->rx = (u8*)calloc(RXB, 1); c->opened_at = ticks; c->logseq = 0;
}
static void reset_conns() { for (int i = 0; i < TCP_MAX; i++) { free(conns[i].tx); free(conns[i].rx); memset(&conns[i], 0, sizeof conns[i]); } }


static int fails = 0, passes = 0;
#define CHECK(c, msg) do { if (c) { passes++; printf("  PASS  %s\n", msg); } else { fails++; printf("  FAIL  %s\n", msg); } } while (0)
static void send_tcp(Tcp* c, u8 flags, u32 seq, u32 ack, int dlen) {
    u8 l4[1500]; int l = 20 + dlen; memset(l4, 0x41, sizeof l4); wr16(l4, c->rport); wr16(l4 + 2, c->lport); wr32(l4 + 4, seq); wr32(l4 + 8, ack); l4[12] = 0x50; l4[13] = flags; wr16(l4 + 14, 4000); wr16(l4 + 16, 0); wr16(l4 + 18, 0);
    static u8 f[2000]; int n = build_ip(f, 6, l4, l, c->rip, my_ip); fix_l4(f, n, 6, 16); free_tx(); eth_rx(f, n);
}
static void send_dns(u16 id, u32 src, u16 sport, u16 dport, const char* wirename, int namelen, u32 ip) {
    u8 l4[300]; memset(l4, 0, sizeof l4); wr16(l4, sport); wr16(l4 + 2, dport); u8* d = l4 + 8; wr16(d, id); d[2] = 0x81; d[3] = 0x80; wr16(d + 4, 1); wr16(d + 6, 1);
    int o = 12; memcpy(d + o, wirename, namelen); o += namelen; wr16(d + o, 1); wr16(d + o + 2, 1); o += 4;
    d[o] = 0xC0; d[o + 1] = 12; wr16(d + o + 2, 1); wr16(d + o + 4, 1); wr32(d + o + 6, 60); wr16(d + o + 10, 4); wr32(d + o + 12, ip); o += 16;
    wr16(l4 + 4, (u16)(8 + o)); static u8 f[400]; int n = build_ip(f, 17, l4, 8 + o, src, my_ip); free_tx(); eth_rx(f, n);
}
static int props() {
    fake_nic(); dns_lport = 5353; dns_id = 0x1234;
    const u8 gwm[6] = { 0x52, 0x55, 0x0A, 0, 2, 2 }; arp_store(my_gw, gwm); arp_store(0x5DB8D822, gwm);
    printf("TCP\n");
    Tcp* c;
    reset_conns(); c = &conns[0]; setup_conn(c, 0x5DB8D822, 80, 40000);
    send_tcp(c, F_RST | F_ACK, c->rcv_nxt + 1000, c->snd_nxt, 0); CHECK(c->state == S_EST, "forged RST with a sequence number inside the window (not exact) does NOT close the connection");
    send_tcp(c, F_RST, c->rcv_nxt - 5, 0, 0);                    CHECK(c->state == S_EST, "RST with an old sequence number is ignored");
    send_tcp(c, F_RST, c->rcv_nxt + 5000, 0, 0);                 CHECK(c->state == S_EST, "RST far outside the window is ignored");
    send_tcp(c, F_SYN, c->rcv_nxt, 0, 0);                        CHECK(c->state == S_EST, "a SYN on an open connection does not reset it");
    u32 r0 = c->rx_len; send_tcp(c, F_ACK, c->rcv_nxt + 10, c->snd_nxt, 20); CHECK(c->rx_len == r0, "data that skips ahead (a gap) is not accepted");
    r0 = c->rx_len; send_tcp(c, F_ACK, c->rcv_nxt - 100, c->snd_nxt, 20);    CHECK(c->rx_len == r0, "old duplicate data is not accepted again");
    r0 = c->rx_len; u32 ex = c->rcv_nxt; send_tcp(c, F_ACK, c->rcv_nxt, c->snd_nxt, 30); CHECK(c->rx_len == r0 + 30 && c->rcv_nxt == ex + 30, "correct in-order data IS accepted");
    c->tx_len = 100; c->sent_off = 100; c->snd_nxt = c->snd_una + 100; u32 una = c->snd_una;
    send_tcp(c, F_ACK, c->rcv_nxt, c->snd_nxt + 500, 0);         CHECK(c->snd_una == una, "an ACK for bytes we never sent is ignored");
    send_tcp(c, F_ACK, c->rcv_nxt, c->snd_una - 50, 0);          CHECK(c->snd_una == una, "an old ACK does not move the window back");
    send_tcp(c, F_ACK, c->rcv_nxt, c->snd_una + 60, 0);          CHECK(c->snd_una == una + 60, "a good ACK moves the window");
    send_tcp(c, F_RST, c->rcv_nxt, 0, 0);                        CHECK(c->state == S_CLOSED, "a RST with exactly the expected number DOES close it (real servers still work)");
    reset_conns(); c = &conns[0]; setup_conn(c, 0x5DB8D822, 80, 40000);
    u32 st = st_tx; send_tcp(c, F_ACK, c->rcv_nxt, c->snd_nxt, 0); CHECK(c->state == S_EST, "plain ACK keeps it open");
    { Tcp t = *c; c->rport = 81; send_tcp(&t, F_ACK, 1, 1, 0); c->rport = 80; (void)st; }
    printf("Unsolicited traffic\n");
    reset_conns(); st = st_tx; u32 sent_before = st_tx;
    { Tcp ghost; setup_conn(&ghost, 0x5DB8D822, 80, 40001); for (int i = 0; i < 200; i++) send_tcp(&ghost, (u8)(rnd() & 0x3F), rnd(), rnd(), rnd() % 100); free(ghost.tx); free(ghost.rx); }
    CHECK(st_tx == sent_before, "200 TCP packets for connections that do not exist produce NO reply (no listening, no RST)");
    printf("DNS\n");
    static const char wire[] = "\3www\7example\3com"; int wl = 17 + 1; char good[32]; memcpy(good, wire, 16); good[16] = 0;
    dns_qlen = 0; memcpy(dns_q, good, 17); wr16(dns_q + 17, 1); wr16(dns_q + 19, 1); dns_qlen = 21;
    const char evil[] = "\4evil\7example\3com"; char ev[32]; memcpy(ev, evil, 17); ev[17] = 0; (void)wl;
    dns_got = 0; send_dns(0x1235, my_dns, 53, 5353, good, 17, 0x01020304); CHECK(dns_got == 0, "answer with the wrong transaction id is ignored");
    dns_got = 0; send_dns(0x1234, my_dns, 53, 5354, good, 17, 0x01020304); CHECK(dns_got == 0, "answer to the wrong port is ignored");
    dns_got = 0; send_dns(0x1234, 0x08080808, 53, 5353, good, 17, 0x01020304); CHECK(dns_got == 0, "answer from a machine that is not our DNS server is ignored");
    dns_got = 0; send_dns(0x1234, my_dns, 5353, 5353, good, 17, 0x01020304); CHECK(dns_got == 0, "answer from the wrong source port is ignored");
    dns_got = 0; send_dns(0x1234, my_dns, 53, 5353, ev, 18, 0x01020304); CHECK(dns_got == 0, "answer for a DIFFERENT name than we asked is ignored");
    dns_got = 0; send_dns(0x1234, my_dns, 53, 5353, good, 17, 0x01020304); CHECK(dns_got == 1 && dns_ip_result == 0x01020304, "the correct answer IS accepted");
    dns_got = 0; { char up[32]; memcpy(up, good, 17); up[1] = 'W'; up[5] = 'E'; send_dns(0x1234, my_dns, 53, 5353, up, 17, 0x05060708); } CHECK(dns_got == 1, "answer with different upper/lower case of the same name IS accepted");
    printf("DHCP / ARP / ICMP\n");
    my_ip = 0; dhcp_state = 1; dhcp_xid = 0xABCDEF01; u32 before = my_ip;
    { u8 l4[400]; memset(l4, 0, sizeof l4); wr16(l4, 67); wr16(l4 + 2, 68); wr16(l4 + 4, 8 + 250); u8* p = l4 + 8; p[0] = 2; p[1] = 1; p[2] = 6; wr32(p + 4, 0x11111111); memcpy(p + 28, my_mac, 6); wr32(p + 16, 0x0A000999); wr32(p + 236, 0x63825363); p[240] = 53; p[241] = 1; p[242] = 2; p[243] = 255;
      static u8 f[500]; int n = build_ip(f, 17, l4, 258, 0x0A000202, 0xFFFFFFFFu); free_tx(); eth_rx(f, n); }
    CHECK(dhcp_state == 1, "DHCP offer with the wrong transaction id is ignored");
    { u8 l4[400]; memset(l4, 0, sizeof l4); wr16(l4, 67); wr16(l4 + 2, 68); wr16(l4 + 4, 8 + 250); u8* p = l4 + 8; p[0] = 2; p[1] = 1; p[2] = 6; wr32(p + 4, dhcp_xid); u8 other[6] = { 1, 2, 3, 4, 5, 6 }; memcpy(p + 28, other, 6); wr32(p + 16, 0x0A000999); wr32(p + 236, 0x63825363); p[240] = 53; p[241] = 1; p[242] = 2; p[243] = 255;
      static u8 f[500]; int n = build_ip(f, 17, l4, 258, 0x0A000202, 0xFFFFFFFFu); free_tx(); eth_rx(f, n); }
    CHECK(dhcp_state == 1, "DHCP offer addressed to a different MAC is ignored");
    dhcp_state = 3; my_ip = 0x0A00020F; (void)before;
    { u8 l4[400]; memset(l4, 0, sizeof l4); wr16(l4, 67); wr16(l4 + 2, 68); wr16(l4 + 4, 8 + 250); u8* p = l4 + 8; p[0] = 2; p[1] = 1; p[2] = 6; wr32(p + 4, dhcp_xid); memcpy(p + 28, my_mac, 6); wr32(p + 16, 0x0A000777); wr32(p + 236, 0x63825363); p[240] = 53; p[241] = 1; p[242] = 5; p[243] = 255;
      static u8 f[500]; int n = build_ip(f, 17, l4, 258, 0x0A000999, 0xFFFFFFFFu); free_tx(); eth_rx(f, n); }
    CHECK(my_ip == 0x0A00020F, "a DHCP ACK that nobody asked for cannot change our address");
    { u32 sb = st_tx; u8 l4[20]; memset(l4, 0, 20); l4[0] = 8; { u32 sm = 0; for (int i = 0; i < 20; i += 2) sm += rd16(l4 + i); wr16(l4 + 2, (u16)~sm); } static u8 f[100]; int n = build_ip(f, 1, l4, 20, 0x5DB8D822, my_ip); free_tx(); eth_rx(f, n);
      CHECK(st_tx == sb, "a ping to us gets NO answer (stealth)"); }
    { u32 sb = st_tx; static u8 f[100]; memset(f, 0, sizeof f); memcpy(f, my_mac, 6); memcpy(f + 6, gwm, 6); f[12] = 8; f[13] = 0; u8* ip = f + 14; ip[0] = 0x45; wr16(ip + 2, 28); ip[8] = 64; ip[9] = 17; wr32(ip + 12, my_ip); wr32(ip + 16, my_ip);
      { u32 sm = 0; for (int i = 0; i < 20; i += 2) sm += rd16(ip + i); while (sm >> 16) sm = (sm & 0xFFFF) + (sm >> 16); wr16(ip + 10, (u16)~sm); } free_tx(); eth_rx(f, 42); CHECK(st_tx == sb, "a packet whose source is our own address (land attack) is dropped silently"); }
    printf("\n%d passed, %d FAILED\n", passes, fails); return fails ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "props")) return props();
    long iters = argc > 1 ? atol(argv[1]) : 200000; if (argc > 2) rs ^= (uint64_t)atol(argv[2]) * 0x9E3779B97F4A7C15ull;
    fake_nic(); dns_lport = 5353; dns_id = 0x1234;
    // let ARP know the gateway/server so replies can be generated
    const u8 gwm[6] = { 0x52, 0x55, 0x0A, 0, 2, 2 }; arp_store(my_gw, gwm); arp_store(0x0A000203, gwm); arp_store(0x5DB8D822, gwm);
    static u8 f[4096];
    for (long it = 0; it < iters; it++) {
        free_tx(); ticks += 1 + rnd() % 3;
        int kind = rnd() % 9, n = 0; u32 srv = (rnd() & 1) ? 0x5DB8D822 : (rnd() & 1 ? my_dns : my_gw);
        if (kind == 0) { n = rnd() % 200; for (int i = 0; i < n; i++) f[i] = (u8)rnd(); }                         // pure noise
        else if (kind == 1) {                                                                                      // ARP
            memset(f, 0xFF, 6); memcpy(f + 6, gwm, 6); f[12] = 8; f[13] = 6; u8* a = f + 14; wr16(a, 1); wr16(a + 2, 0x0800); a[4] = 6; a[5] = 4; wr16(a + 6, 1 + rnd() % 2);
            memcpy(a + 8, gwm, 6); wr32(a + 14, rnd() & 1 ? my_gw : rnd()); memset(a + 18, 0, 6); wr32(a + 24, my_ip); n = 42; }
        else if (kind == 2) { u8 l4[96]; int l = 8 + rnd() % 80; for (int i = 0; i < l; i++) l4[i] = (u8)rnd(); l4[0] = (rnd() % 3) ? 8 : (rnd() % 2 ? 3 : (u8)rnd()); l4[1] = (u8)(rnd() % 4);
            if (l4[0] == 3 && l >= 36) { l4[8] = 0x45; l4[17] = 6; wr32(l4 + 8 + 12, my_ip); wr32(l4 + 8 + 16, srv); wr16(l4 + 8 + 20, 40000); wr16(l4 + 8 + 22, 80); wr32(l4 + 8 + 24, conns[0].snd_una + rnd() % 4); }
            { u32 sm = 0; wr16(l4 + 2, 0); for (int i = 0; i + 1 < l; i += 2) sm += rd16(l4 + i); if (l & 1) sm += l4[l - 1] << 8; while (sm >> 16) sm = (sm & 0xFFFF) + (sm >> 16); wr16(l4 + 2, (u16)~sm); }
            if (rnd() % 3 == 0) { reset_conns(); setup_conn(&conns[0], srv, 80, 40000); } n = build_ip(f, 1, l4, l, srv, my_ip); }   // ICMP
        else if (kind == 3 || kind == 4) {                                                                         // DHCP / DNS answers over UDP
            u8 l4[700]; bool dhcp = kind == 3; int l = dhcp ? 8 + 240 + rnd() % 60 : 8 + 12 + rnd() % 200; for (int i = 0; i < l; i++) l4[i] = (u8)rnd();
            wr16(l4, dhcp ? 67 : 53); wr16(l4 + 2, dhcp ? 68 : dns_lport); wr16(l4 + 4, (u16)l); wr16(l4 + 6, 0);
            if (dhcp) { u8* p = l4 + 8; p[0] = 2; p[1] = 1; p[2] = 6; wr32(p + 4, dhcp_xid); memcpy(p + 28, my_mac, 6); wr32(p + 16, 0x0A000250); wr32(p + 236, 0x63825363);
                int i = 240; while (i + 8 < l - 4) { u8 code = (u8)(rnd() % 4 == 0 ? rnd() : (u8[]){53, 1, 3, 6, 51, 54, 0, 255}[rnd() % 8]); p[i++] = code; if (code == 0 || code == 255) { if (code == 255) break; continue; } int ol = (rnd() % 5 == 0) ? (int)(rnd() % 40) : 4; p[i++] = (u8)ol; for (int k = 0; k < ol && i < l - 8 - 1; k++) p[i++] = (code == 53 && k == 0) ? (u8)(1 + rnd() % 8) : (u8)rnd(); } }
            else { wr16(l4 + 8, dns_id); l4[10] = 0x81; l4[11] = (rnd() % 5 == 0) ? (u8)(rnd() % 16) : 0x80; wr16(l4 + 12, 1); wr16(l4 + 14, rnd() % 5);
                   int q = 20; const char* nm = "\3www\7example\3com"; memcpy(l4 + 20, nm, 17); q = 37; l4[q++] = 0; wr16(l4 + q, 1); wr16(l4 + q + 2, 1); q += 4;
                   if (rnd() % 2 && q + 16 < l) { l4[q] = 0xC0; l4[q + 1] = 12; wr16(l4 + q + 2, rnd() % 3 ? 1 : (u16)rnd()); wr16(l4 + q + 4, 1); wr32(l4 + q + 6, rnd()); wr16(l4 + q + 10, rnd() % 6 == 0 ? (u16)rnd() : 4); } }
            n = build_ip(f, 17, l4, l, dhcp ? srv : my_dns, dhcp ? (rnd() % 2 ? my_ip : 0xFFFFFFFFu) : my_ip);
            if (dhcp) { dhcp_state = 1 + rnd() % 2; } else { dns_got = 0; dns_id = dns_id; }
        } else if (kind == 5 || kind == 6 || kind == 7) {                                                          // TCP into an open connection
            reset_conns(); Tcp* c = &conns[0]; setup_conn(c, srv, 80, 40000); if (rnd() & 1) c->state = (u8)(rnd() % 9);
            if (rnd() % 2) { c->tx_len = 1 + rnd() % 3000; c->sent_off = rnd() % (c->tx_len + 1); c->snd_nxt = c->snd_una + c->sent_off; if (rnd() % 8 == 0) { c->fin_sent = 1; c->snd_nxt++; } }
            if (rnd() % 3 == 0) { c->rx_len = rnd() % 3000; c->rx_start = rnd() % RXB; }
            u8 l4[1500]; int dl = rnd() % 1200; int hl = 20 + 4 * (rnd() % 4); int l = hl + dl;
            for (int i = 0; i < l; i++) l4[i] = (u8)rnd();
            wr16(l4, 80); wr16(l4 + 2, 40000);
            wr32(l4 + 4, rnd() & 1 ? c->rcv_nxt : (rnd() & 1 ? c->rcv_nxt + rnd() % 3000 : rnd()));
            wr32(l4 + 8, rnd() % 3 == 0 ? rnd() : (rnd() % 2 ? c->snd_nxt : c->snd_una + rnd() % (c->snd_nxt - c->snd_una + 2)));
            l4[12] = (u8)((hl / 4) << 4); l4[13] = (rnd() % 4) ? (u8)(F_ACK | (rnd() & 0x2F)) : (u8)(rnd() & 0x3F);
            if (hl > 20) { for (int i = 20; i < hl; ) { u8 o = (u8)(rnd() % 12); l4[i++] = o; if (o > 1 && i < hl) l4[i++] = (u8)(rnd() % 12); } }
            if (rnd() % 4 == 0) l4[12] = (u8)(rnd());
            n = build_ip(f, 6, l4, l, srv, my_ip);
            if (kind == 7) { if (rnd() % 4 == 0) f[14 + 6] = 0x20; if (rnd() % 4 == 0) f[14 + 7] = (u8)rnd(); if (rnd() % 6 == 0) f[14] = (u8)(0x40 | (rnd() & 15)); }   // fragments, odd IP headers
        } else { u8 l4[64]; int l = 8 + rnd() % 56; for (int i = 0; i < l; i++) l4[i] = (u8)rnd(); wr16(l4 + 4, (u16)l); n = build_ip(f, (u8)rnd(), l4, l, srv, my_ip); }   // any protocol
        if (rnd() % 2) mutate(f, &n, (int)sizeof f - 16);
        if (n > 20 && (kind == 2 || kind == 5 || kind == 6 || kind == 7) && rnd() % 4) { u8 pr = f[14 + 9]; fix_l4(f, n, pr, pr == 6 ? 16 : pr == 1 ? 2 : 6); }
        if (n < 1) n = 1; if (n > 1514) n = 1514;
        eth_rx(f, n);
        if (it % 50000 == 0) { fprintf(stderr, "iter %ld ok (rx_ip=%u)\n", it, my_ip); }
    }
    fprintf(stderr, "done %ld iterations\n", iters);
    return 0;
}
