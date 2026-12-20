// Host-side TLS client for testing gfx_tls.cpp against OpenSSL servers (run by tools/tls_client_test.py).
// usage: tls_client_driver <host> <port> <sni-name> <now YYYYMMDDhhmmss> <rootfile> [mode]
//   rootfile: lines "subjectHex spkiHex" (the trusted roots).  mode: get (default) = send a GET and print the body, echo = send 100000 bytes and read them back
#include "gfx_tls_x509.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <string>
#include <vector>
#include <arpa/inet.h>
#include <sys/socket.h>
extern "C" {
int crypto_equal(const void* a, const void* b, size_t n) { uint8_t d = 0; for (size_t i = 0; i < n; i++) d |= ((const uint8_t*)a)[i] ^ ((const uint8_t*)b)[i]; return d == 0; }
void crypto_secure_wipe(void* p, size_t n) { volatile uint8_t* v = (volatile uint8_t*)p; while (n--) *v++ = 0; }
void crypto_random(void* buf, size_t n) { FILE* f = fopen("/dev/urandom", "rb"); if (fread(buf, 1, n, f) != n) abort(); fclose(f); }
void crypto_dh_keypair(uint8_t secret[32], uint8_t pub[32]) { crypto_random(secret, 32); crypto_x25519_public_key(pub, secret); }
int crypto_dh_shared(uint8_t shared[32], const uint8_t s[32], const uint8_t pub[32]) { crypto_x25519(shared, s, pub); uint8_t z = 0; for (int i = 0; i < 32; i++) z |= shared[i]; return z ? 0 : -1; }
void tls_set_roots(const TlsRoot* r, int n);
}
void* kmalloc(unsigned n) { return calloc(1, n); }
void kfree(void* p) { free(p); }
const TlsRoot tls_roots[1] = {{0, 0, 0, 0}}; const int tls_nroots = 0;
static std::vector<uint8_t> unhex(const std::string& h) { std::vector<uint8_t> v; for (size_t i = 0; i + 1 < h.size(); i += 2) v.push_back((uint8_t)strtol(h.substr(i, 2).c_str(), 0, 16)); return v; }
struct Sock { int fd; };
static int s_send(void* c, const uint8_t* d, int n) { int r = send(((Sock*)c)->fd, d, n, MSG_NOSIGNAL); if (r < 0) return -1; return r; }
static int s_recv(void* c, uint8_t* b, int n) {
    struct pollfd p = { ((Sock*)c)->fd, POLLIN, 0 };
    if (poll(&p, 1, 20) <= 0) return 0;
    int r = recv(((Sock*)c)->fd, b, n, 0); if (r == 0) return -1; if (r < 0) return -1; return r;
}
static unsigned s_ticks(void*) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)(t.tv_sec * 100 + t.tv_nsec / 10000000); }
int main(int argc, char** argv) {
    if (argc < 6) return 2;
    std::vector<TlsRoot> roots; static std::vector<std::vector<uint8_t>> keep;
    FILE* rf = fopen(argv[5], "r"); char l1[1 << 16], l2[1 << 16];
    while (rf && fscanf(rf, "%65535s %65535s", l1, l2) == 2) { keep.push_back(unhex(l1)); keep.push_back(unhex(l2)); roots.push_back({ keep[keep.size()-2].data(), (int)keep[keep.size()-2].size(), keep.back().data(), (int)keep.back().size() }); }
    tls_set_roots(roots.data(), (int)roots.size());
    std::string mode = argc > 6 ? argv[6] : "get";
    Sock s; s.fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a; memset(&a, 0, sizeof(a)); a.sin_family = AF_INET; a.sin_port = htons(atoi(argv[2])); inet_pton(AF_INET, argv[1], &a.sin_addr);
    if (connect(s.fd, (sockaddr*)&a, sizeof(a))) { printf("TCPFAIL\n"); return 3; }
    TlsIO io = { s_send, s_recv, s_ticks, &s };
    TlsConn* c = tls_new(&io);
    int rc = tls_connect(c, argv[3], strtoull(argv[4], 0, 10), 800);
    if (rc) { int cc = tls_cert_code(c), al = tls_alert_code(c); tls_free(c); printf("HANDSHAKE_FAIL %d cert=%d alert=%d: %s\n", rc, cc, al, tls_error_text(rc, cc)); return 1; }
    printf("HANDSHAKE_OK\n");
    if (mode == "get" || mode == "slowget") {
        if (mode == "slowget") sleep(3);                                                   // (the test sends a KeyUpdate to the server meanwhile)
        const char* req = "GET / HTTP/1.0\r\nHost: test\r\n\r\n";
        if (tls_write(c, req, strlen(req), 500)) { printf("WRITE_FAIL\n"); return 1; }
        std::string got; char buf[5000]; unsigned t0 = s_ticks(0);
        for (;;) { int n = tls_read(c, buf, sizeof(buf)); if (n > 0) got.append(buf, n); else if (n < 0) { printf("END %d\n", n); break; } else if (s_ticks(0) - t0 > 600) { printf("READ_TIMEOUT\n"); break; } }
        printf("BODY_BYTES %zu\n", got.size()); size_t p = got.find("\r\n\r\n"); if (p != std::string::npos) printf("BODY:%s\n", got.c_str() + p + 4);
    } else if (mode == "echo") {
        std::string out(100000, 0); for (size_t i = 0; i < out.size(); i++) out[i] = (char)(i * 7 + 3);
        if (tls_write(c, out.data(), (int)out.size(), 1000)) { printf("WRITE_FAIL\n"); return 1; }
        std::string got; char buf[7000]; unsigned t0 = s_ticks(0);
        while (got.size() < out.size()) { int n = tls_read(c, buf, sizeof(buf)); if (n > 0) got.append(buf, n); else if (n < 0) break; else if (s_ticks(0) - t0 > 1500) break; }
        printf("ECHO %s %zu\n", got == out ? "MATCH" : "MISMATCH", got.size());
    }
    tls_close_notify(c); tls_free(c); close(s.fd);
    return 0;
}
