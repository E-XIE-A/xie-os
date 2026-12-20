// uapp_tls.cpp - the SECURE-CONNECTION box (ring 3). It fetches one https page: TLS 1.3 handshake, certificate chain check against the built-in
// root list, encryption and decryption, then it hands the plain page back. See ua.h (UaFetch, UAS_NET_*).
//
// Why a box: this is the code that reads the most hostile bytes of the whole system (whatever a server, or somebody on the wire, sends). If a bug in it
// is ever found, the attacker gets only this box: no kernel, no disk, no other app, no other connection - just the one TCP connection the kernel
// opened for this one page. The kernel treats the returned page as untrusted data (it goes to the page-reader box anyway).
//
// The box has no clock, no random numbers and no network of its own: it asks the kernel (UAS_RANDOM, UAS_NET_SEND, UAS_NET_RECV).
#include "uapp_rt.h"
#include "gfx_tls.h"

static inline int sys(int num) { int r; asm volatile ("int $0x80" : "=a"(r) : "a"(num), "b"(0) : "memory"); return r; }

static int io_send(void*, const uint8_t* d, int n) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)d; UA_MAILBOX->a1 = n; return sys(UAS_NET_SEND); }
static int io_recv(void*, uint8_t* b, int n) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)b; UA_MAILBOX->a1 = n; return sys(UAS_NET_RECV); }
static unsigned int io_ticks(void*) { return *(volatile unsigned int*)&UA_MAILBOX->ticks; }      // the kernel refreshes it with every network call

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void lcat(char* d, int cap, const char* s) { int n = slen(d); for (int i = 0; s[i] && n < cap - 1; i++) d[n++] = s[i]; d[n] = 0; }
static void scpy(char* d, const char* s, int cap) { int i = 0; for (; i < cap - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }

static void fetch() {
    UaFetch* q = (UaFetch*)UA_REQ;
    q->rc = -5; q->len = 0; q->data = 0; q->clean = 0; q->tls_err = 0; q->tls_cert = 0; q->errtext[0] = 0;
    char* out = (char*)kmalloc(q->max + 1);
    if (!out) { q->rc = -5; scpy(q->errtext, "Out of memory in the secure-connection box.", sizeof(q->errtext)); return; }
    TlsIO io; io.send = io_send; io.recv = io_recv; io.ticks = io_ticks; io.ctx = 0;
    TlsConn* tc = tls_new(&io);
    if (!tc) { scpy(q->errtext, "Out of memory in the secure-connection box.", sizeof(q->errtext)); return; }
    unsigned long long now = (unsigned long long)q->date * 1000000ull + (unsigned long long)q->time;
    const unsigned int started = io_ticks(0);
    int rc = tls_connect(tc, q->host, now, 1200);
    if (rc) { q->tls_err = rc; q->tls_cert = tls_cert_code(tc); scpy(q->errtext, tls_error_text(rc, q->tls_cert), sizeof(q->errtext)); tls_free(tc); q->rc = -5; return; }
    char req[560]; req[0] = 0;
    lcat(req, sizeof(req), "GET "); lcat(req, sizeof(req), q->path); lcat(req, sizeof(req), " HTTP/1.0\r\nHost: "); lcat(req, sizeof(req), q->host);
    lcat(req, sizeof(req), "\r\nUser-Agent: XIE\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
    rc = tls_write(tc, req, slen(req), 500);
    if (rc) { q->tls_err = rc; scpy(q->errtext, tls_error_text(rc, 0), sizeof(q->errtext)); tls_free(tc); q->rc = -3; return; }
    int total = 0, end = 0; unsigned int last = io_ticks(0);
    while ((unsigned)total < q->max) {
        if ((io_ticks(0) - started) > 2500) { tls_free(tc); q->rc = -3; return; }          // 25 seconds for everything, handshake included
        int n = tls_read(tc, out + total, (int)q->max - total);
        if (n > 0) { total += n; last = io_ticks(0); }
        else if (n < 0) { end = n; break; }
        else if ((io_ticks(0) - last) > 800) break;
    }
    q->clean = (end == -1);
    if (end < -2) { q->tls_err = end; scpy(q->errtext, tls_error_text(end, 0), sizeof(q->errtext)); tls_free(tc); q->clean = 0; q->rc = -5; return; }
    if (end == -1) tls_close_notify(tc);
    tls_free(tc);
    q->len = (__UINTPTR_TYPE__)total; q->data = (__UINTPTR_TYPE__)out; q->rc = total;
}

int ua_event(unsigned int cmd) {
    if (cmd == UA_FETCH) { fetch(); return 1; }
    return cmd == UA_INIT ? 1 : 0;
}
