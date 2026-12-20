// Fuzzer for XIE's TLS client (host side, ASan + UBSan). Two targets:
//   x509  : mutated certificates fed to tls_verify_chain
//   hs    : a fake server that does the REAL key exchange and sends mutated handshake messages (encrypted correctly), so the
//           parsers behind the encryption (EncryptedExtensions, Certificate, CertificateVerify, Finished, post-handshake) get hostile input
// usage: tls_fuzz x509|hs <corpus dir with *.der> <iterations> <seed>
#include "gfx_tls_x509.h"
#include "gfx_tls_aes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <string>
#include <vector>
extern "C" {
int crypto_equal(const void* a, const void* b, size_t n) { uint8_t d = 0; for (size_t i = 0; i < n; i++) d |= ((const uint8_t*)a)[i] ^ ((const uint8_t*)b)[i]; return d == 0; }
void crypto_secure_wipe(void* p, size_t n) { volatile uint8_t* v = (volatile uint8_t*)p; while (n--) *v++ = 0; }
void crypto_random(void* buf, size_t n) { uint8_t* b = (uint8_t*)buf; for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand(); }
void crypto_dh_keypair(uint8_t secret[32], uint8_t pub[32]) { crypto_random(secret, 32); crypto_x25519_public_key(pub, secret); }
int crypto_dh_shared(uint8_t shared[32], const uint8_t s[32], const uint8_t pub[32]) { crypto_x25519(shared, s, pub); uint8_t z = 0; for (int i = 0; i < 32; i++) z |= shared[i]; return z ? 0 : -1; }
void tls_set_roots(const TlsRoot* r, int n);
}
void* kmalloc(unsigned n) { return calloc(1, n); }
void kfree(void* p) { free(p); }
const TlsRoot tls_roots[1] = {{0, 0, 0, 0}}; const int tls_nroots = 0;
typedef std::vector<uint8_t> Bytes;
static std::vector<Bytes> corpus;
static uint32_t rs = 1; static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void mutate(Bytes& b) {
    int n = 1 + rnd() % 4;
    while (n--) {
        if (b.empty()) { b.push_back(rnd()); continue; }
        size_t i = rnd() % b.size();
        switch (rnd() % 8) {
        case 0: b[i] ^= 1 << (rnd() % 8); break;
        case 1: b[i] = rnd(); break;
        case 2: b[i] = 0xff; break;
        case 3: b[i] = 0; break;
        case 4: b.resize(i); break;                                       // truncate
        case 5: b.insert(b.begin() + i, rnd() % 8, (uint8_t)rnd()); break;
        case 6: if (b.size() > 4) b.erase(b.begin() + i, b.begin() + i + 1 + rnd() % 3 > b.end() ? b.end() : b.begin() + i + 1 + rnd() % 3); break;
        case 7: { size_t j = rnd() % b.size(); b[i] = b[j]; break; }     // copy a byte (breaks lengths in structured ways)
        }
    }
}
static Bytes load(const std::string& p) { Bytes v; FILE* f = fopen(p.c_str(), "rb"); if (!f) return v; uint8_t buf[4096]; size_t n; while ((n = fread(buf, 1, sizeof(buf), f)) > 0) v.insert(v.end(), buf, buf + n); fclose(f); return v; }

// ---------------- target 1: certificates ----------------
static void fuzz_x509(long iters) {
    for (long it = 0; it < iters; it++) {
        int nc = 1 + rnd() % 3; std::vector<Bytes> cs;
        for (int i = 0; i < nc; i++) { Bytes c = corpus[rnd() % corpus.size()]; if (rnd() % 4) mutate(c); cs.push_back(c); }
        std::vector<const unsigned char*> cp; std::vector<int> cl;
        for (auto& c : cs) { cp.push_back(c.data()); cl.push_back((int)c.size()); }
        TlsLeafKey k; int vr = tls_verify_chain(cp.data(), cl.data(), nc, "site.test", 20261219120000ull, &k);
        if (vr == 0 || (k.type && !(rnd() % 8))) { unsigned char sig[200]; for (auto& x : sig) x = rnd(); tls_verify_with_leaf(&k, 0x0403 + (rnd() % 2) * 0x100, sig, 100, sig, rnd() % 200); tls_verify_with_leaf(&k, 0x0804 + rnd() % 2, sig, 100, sig, rnd() % 200); }
    }
}

// ---------------- target 2: a fake server ----------------
struct Fake {
    Bytes out; size_t outpos = 0;
    Bytes clienthello; bool sent_flight = false; uint32_t ticks = 0;
    int mode;                                  // what to mutate
    Bytes recbuf;
    uint8_t s_key[32], s_iv[12]; uint64_t s_seq = 0;
    bool aes = false;                          // the fake server picks TLS_AES_128_GCM_SHA256 instead of ChaCha20
};
static void seal_record(Fake* f, int type, const Bytes& plain) {
    Bytes inner = plain; inner.push_back((uint8_t)type); int clen = (int)inner.size() + 16;
    uint8_t hdr[5] = {23, 3, 3, (uint8_t)(clen >> 8), (uint8_t)clen};
    uint8_t nonce[12]; memcpy(nonce, f->s_iv, 12); for (int i = 0; i < 8; i++) nonce[11 - i] ^= (uint8_t)(f->s_seq >> (8 * i));
    Bytes ct(clen);
    if (f->aes) {
        AesGcm g; aesgcm_init(&g, f->s_key);
        aesgcm_seal(&g, nonce, hdr, 5, inner.data(), (int)inner.size(), ct.data(), ct.data() + inner.size());
        f->s_seq++;
        f->out.insert(f->out.end(), hdr, hdr + 5); f->out.insert(f->out.end(), ct.begin(), ct.end());
        return;
    }
    uint8_t otk[32], zero[32] = {0};
    crypto_chacha20_ietf(otk, zero, 32, f->s_key, nonce, 0);
    crypto_chacha20_ietf(ct.data(), inner.data(), inner.size(), f->s_key, nonce, 1);
    crypto_poly1305_ctx pc; crypto_poly1305_init(&pc, otk);
    uint8_t pad[16] = {0}, lens[16];
    crypto_poly1305_update(&pc, hdr, 5); crypto_poly1305_update(&pc, pad, 11);
    crypto_poly1305_update(&pc, ct.data(), inner.size()); if (inner.size() % 16) crypto_poly1305_update(&pc, pad, 16 - inner.size() % 16);
    for (int i = 0; i < 8; i++) { lens[i] = i == 0 ? 5 : 0; lens[8 + i] = (uint8_t)((uint64_t)inner.size() >> (8 * i)); }
    crypto_poly1305_update(&pc, lens, 16); crypto_poly1305_final(&pc, ct.data() + inner.size());
    f->s_seq++;
    f->out.insert(f->out.end(), hdr, hdr + 5); f->out.insert(f->out.end(), ct.begin(), ct.end());
}
static Bytes hsmsg(int type, const Bytes& body) { Bytes m = { (uint8_t)type, (uint8_t)(body.size() >> 16), (uint8_t)(body.size() >> 8), (uint8_t)body.size() }; m.insert(m.end(), body.begin(), body.end()); return m; }
static void put16(Bytes& b, int v) { b.push_back(v >> 8); b.push_back(v); }
static void flight(Fake* f) {
    const Bytes& ch = f->clienthello;                                    // handshake message incl. 4 byte header
    uint8_t cpub[32]; memcpy(cpub, ch.data() + ch.size() - 32, 32);
    uint8_t sid[32]; memcpy(sid, ch.data() + 4 + 2 + 32 + 1, 32);
    uint8_t ssec[32], spub[32], shared[32]; crypto_dh_keypair(ssec, spub); crypto_dh_shared(shared, ssec, cpub);
    Bytes sh; put16(sh, 0x0303); for (int i = 0; i < 32; i++) sh.push_back(rnd()); sh.push_back(32); sh.insert(sh.end(), sid, sid + 32);
    f->aes = rnd() % 2; put16(sh, f->aes ? 0x1301 : 0x1303); sh.push_back(0);
    Bytes ext; put16(ext, 43); put16(ext, 2); put16(ext, 0x0304); put16(ext, 51); put16(ext, 36); put16(ext, 0x001d); put16(ext, 32); ext.insert(ext.end(), spub, spub + 32);
    put16(sh, (int)ext.size()); sh.insert(sh.end(), ext.begin(), ext.end());
    Bytes shm = hsmsg(2, sh);
    if (f->mode == 0 && rnd() % 2) mutate(shm);                          // sometimes a mutated ServerHello (plaintext)
    TlsHash th; tls_hash_init(&th, TLS_SHA256); tls_hash_update(&th, ch.data(), ch.size()); tls_hash_update(&th, shm.data(), shm.size());
    uint8_t thh[32], zero[32] = {0}, early[32], derived[32], hs[32], s_hs[32], eh[32];
    tls_hash_copy_final(&th, thh); tls_hash_once(TLS_SHA256, eh, "", 0);
    tls_hkdf_extract(TLS_SHA256, early, 0, 0, zero, 32); tls_expand_label(TLS_SHA256, derived, 32, early, "derived", eh, 32);
    tls_hkdf_extract(TLS_SHA256, hs, derived, 32, shared, 32); tls_expand_label(TLS_SHA256, s_hs, 32, hs, "s hs traffic", thh, 32);
    tls_expand_label(TLS_SHA256, f->s_key, f->aes ? 16 : 32, s_hs, "key", "", 0); tls_expand_label(TLS_SHA256, f->s_iv, 12, s_hs, "iv", "", 0);
    uint8_t hdr[5] = {22, 3, 3, (uint8_t)(shm.size() >> 8), (uint8_t)shm.size()};
    f->out.insert(f->out.end(), hdr, hdr + 5); f->out.insert(f->out.end(), shm.begin(), shm.end());
    // encrypted messages
    Bytes ee; put16(ee, 0); Bytes eem = hsmsg(8, ee);
    Bytes certlist;
    int nc = 1 + rnd() % 3;
    for (int i = 0; i < nc; i++) { Bytes c = corpus[rnd() % corpus.size()]; certlist.push_back(c.size() >> 16); put16(certlist, (int)c.size()); certlist.insert(certlist.end(), c.begin(), c.end()); put16(certlist, 0); }
    Bytes cb; cb.push_back(0); cb.push_back(certlist.size() >> 16); put16(cb, (int)certlist.size()); cb.insert(cb.end(), certlist.begin(), certlist.end());
    Bytes certm = hsmsg(11, cb);
    Bytes cv; put16(cv, 0x0403); put16(cv, 70); for (int i = 0; i < 70; i++) cv.push_back(rnd()); Bytes cvm = hsmsg(15, cv);
    Bytes fin; for (int i = 0; i < 32; i++) fin.push_back(rnd()); Bytes finm = hsmsg(20, fin);
    Bytes msgs[4] = { eem, certm, cvm, finm };
    if (f->mode >= 1) { int which = rnd() % 4; mutate(msgs[which]); if (rnd() % 3 == 0) mutate(msgs[rnd() % 4]); }
    if (f->mode == 3) { Bytes all; for (auto& m : msgs) all.insert(all.end(), m.begin(), m.end()); seal_record(f, 22, all); }      // everything coalesced into one record
    else for (auto& m : msgs) { if (f->mode == 2 && rnd() % 2 && m.size() > 8) { size_t cut = 1 + rnd() % (m.size() - 1); seal_record(f, 22, Bytes(m.begin(), m.begin() + cut)); seal_record(f, 22, Bytes(m.begin() + cut, m.end())); } else seal_record(f, 22, m); }
    if (rnd() % 4 == 0) { Bytes junk(rnd() % 60); for (auto& x : junk) x = rnd(); seal_record(f, rnd() % 2 ? 22 : 23, junk); }
}
static int f_send(void* c, const uint8_t* d, int n) {
    Fake* f = (Fake*)c; f->recbuf.insert(f->recbuf.end(), d, d + n);
    if (f->clienthello.empty() && f->recbuf.size() >= 5) { size_t len = (f->recbuf[3] << 8) | f->recbuf[4]; if (f->recbuf.size() >= 5 + len) { f->clienthello.assign(f->recbuf.begin() + 5, f->recbuf.begin() + 5 + len); } }
    return n;
}
static int f_recv(void* c, uint8_t* b, int n) {
    Fake* f = (Fake*)c;
    if (!f->sent_flight && !f->clienthello.empty()) { f->sent_flight = true; flight(f); }
    size_t avail = f->out.size() - f->outpos; if (avail == 0) return rnd() % 8 == 0 ? -1 : 0;
    int k = (int)(avail < (size_t)n ? avail : n); if (rnd() % 3 == 0 && k > 1) k = 1 + rnd() % k;      // dribble the bytes in odd sizes
    memcpy(b, f->out.data() + f->outpos, k); f->outpos += k; return k;
}
static unsigned f_ticks(void* c) { return ((Fake*)c)->ticks += 1; }
static void fuzz_hs(long iters) {
    for (long it = 0; it < iters; it++) {
        Fake f; f.mode = rnd() % 4;
        TlsIO io = { f_send, f_recv, f_ticks, &f };
        TlsConn* c = tls_new(&io);
        int rc = tls_connect(c, "site.test", 20261219120000ull, 3000);
        (void)rc;
        if (rc == 0) { uint8_t buf[100]; for (int i = 0; i < 5; i++) tls_read(c, buf, sizeof(buf)); }
        tls_free(c);
    }
}
int main(int argc, char** argv) {
    if (argc < 5) { fprintf(stderr, "usage: tls_fuzz x509|hs corpusdir iterations seed\n"); return 2; }
    DIR* d = opendir(argv[2]); struct dirent* e;
    while (d && (e = readdir(d))) { std::string n = e->d_name; if (n.size() > 4 && n.substr(n.size() - 4) == ".der") corpus.push_back(load(std::string(argv[2]) + "/" + n)); }
    if (d) closedir(d);
    if (corpus.empty()) { fprintf(stderr, "empty corpus\n"); return 2; }
    rs = (uint32_t)atol(argv[4]) * 2654435761u + 1; srand((unsigned)atol(argv[4]));
    std::vector<Bytes> keepsubj;
    if (std::string(argv[1]) == "x509") fuzz_x509(atol(argv[3])); else fuzz_hs(atol(argv[3]));
    printf("done %s %s iterations without a crash\n", argv[1], argv[3]);
    return 0;
}
