// XIE network stack: PCI scan + Intel e1000 driver + Ethernet/ARP/IPv4/ICMP/UDP/DHCP/DNS/TCP.
// Everything is "polled": nothing happens by itself, so net_poll() must be called often (the desktop loop does it,
// and every blocking helper below calls it while it waits). There are NO listening sockets: nobody can connect to XIE.
// Addresses are plain 32-bit numbers in "reading order": 10.0.2.15 = (10<<24)|(0<<16)|(2<<8)|15.
// Details for beginners: docs/network.md
#ifndef GFX_NET_H
#define GFX_NET_H

// ---- life cycle ----
void net_init();                       // finds the card on the PCI bus, starts it and starts DHCP (does not wait)
void net_poll();                       // handles received packets and timers; cheap, call it as often as you like
bool net_present();                    // true when an e1000 card was found and started
bool net_link();                       // true when the (virtual) cable is plugged in
bool net_up();                         // true when DHCP gave us an IP address
bool net_wait_up(unsigned int hundredths);   // waits (polling) until net_up() or the time (1/100 s) runs out
unsigned int net_ip();                 // our IP, 0 = none yet
unsigned int net_mask();
unsigned int net_gateway();
unsigned int net_dns_server();
void net_dns_set(unsigned int ip, unsigned int port);   // debug: use another DNS server/port (default: the one DHCP gave, port 53)
const unsigned char* net_mac();        // 6 bytes

// ---- ping ----
int  net_ping(unsigned int ip, unsigned int timeout_hundredths);   // round trip in milliseconds (10 ms steps), -1 = no answer

// ---- DNS ----
bool dns_resolve(const char* name, unsigned int* ip_out);   // blocks up to ~6 s (retries 3x). Also accepts "1.2.3.4". Small cache.
bool net_parse_ip(const char* text, unsigned int* ip_out);  // "10.0.2.2" -> number
void net_ip_text(unsigned int ip, char* out16);             // number -> "10.0.2.2" (out16 needs 16 bytes)

// ---- TCP (client only). All calls return at once; poll with tcp_state / tcp_read ----
enum { TCP_CONNECTING = 0, TCP_OPEN = 1, TCP_CLOSED = 2 };
int  tcp_open(unsigned int ip, unsigned int port);          // starts the handshake; returns a handle (>= 0) or -1
int  tcp_state(int handle);                                 // TCP_CONNECTING / TCP_OPEN / TCP_CLOSED (bad handle = TCP_CLOSED)
bool tcp_wait_open(int handle, unsigned int timeout_hundredths);   // helper: waits until TCP_OPEN
int  tcp_write(int handle, const void* data, int len);      // bytes accepted (0 = buffer full / still connecting), -1 closed
int  tcp_read(int handle, void* buf, int max);              // bytes read, 0 = nothing yet, -1 = closed and everything was read
void tcp_close(int handle);                                 // sends FIN; the handle is invalid afterwards

// ---- plain HTTP/1.0 GET (for testing). Whole answer incl. headers goes to buf (always NUL terminated). ----
// returns the number of bytes stored, or a negative error: -1 no network, -2 DNS, -3 connect, -4 bad arguments
int  net_fetch_http(const char* host, const char* path, char* buf, int max);
int  net_fetch_http_port(const char* host, const char* path, unsigned int port, char* buf, int max);
int  net_fetch_https_port(const char* host, const char* path, unsigned int port, char* buf, int max);   // TLS 1.3. -5 = TLS failed (see net_tls_error_text)
const char* net_tls_error_text();
extern bool net_https_clean;                              // after a successful https fetch: did the server end it with close_notify?

// ---- who is talking, kill switch, rules (see section 6b in gfx_net.cpp) ----
void net_set_caller(const char* who);       // the Browser/Terminal/... says who is asking, so the log can show it (0 = "system")
void net_kill(bool on);                     // kill switch: on = no lookup, ping or connection goes out, open ones are cut
bool net_killed();
const char* net_block_reason();
struct NetLogView { char who[10]; char dest[44]; unsigned int ago, in_b, out_b; unsigned short port; unsigned char what, state; };   // what: 1 DNS 2 TCP 3 PING 4 NOTE; state: 0 open 1 done 2 REFUSED 3 failed
bool net_log_get(int i, NetLogView* v);     // entry i counted from the newest (0 = newest); false = no such entry             // why the last request was refused

// ---- terminal commands (net, ping, nslookup, httpget). out() prints text. Returns false if cmd is not one of ours ----
bool net_command(const char* cmd, void (*out)(const char*));

#endif
