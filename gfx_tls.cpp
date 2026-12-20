// gfx_tls.cpp - a TLS 1.3 CLIENT (RFC 8446). Read gfx_tls.h first.
//
// WHAT IT DOES: two cipher suites (TLS_CHACHA20_POLY1305_SHA256 and TLS_AES_128_GCM_SHA256), key exchange X25519, server certificates with RSA-PSS or ECDSA
// signatures, certificate chain and host name checking (gfx_tls_x509.cpp). Records are encrypted and authenticated, so anyone on the
// network can neither read nor change the page.
// WHAT IT REFUSES (and says so): TLS 1.2 and older, other cipher suites, HelloRetryRequest, session resumption, client certificates,
// 0-RTT. Servers that do not speak TLS 1.3 give the error "TLS 1.3 needed".
//
// The handshake in one picture (client = XIE):
//   ClientHello  (random, X25519 public key, the site name)         ->
//                                                  <- ServerHello   (its X25519 public key)       [from here on everything is encrypted]
//                                                  <- EncryptedExtensions, Certificate, CertificateVerify, Finished
//   Finished ->                                                      [application keys]
// Every message goes into a running hash (the "transcript"). The Finished messages prove both sides saw exactly the same messages,
// so nothing was changed on the way (a "downgrade" attack would show up here).
#include "gfx_tls_aes.h"
#include "gfx_tls_x509.h"

void* kmalloc(unsigned int size);
void kfree(void* p);

static void mcopy(void* d, const void* s, size_t n) { uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s; while (n--) *a++ = *b++; }
static void mzero(void* d, size_t n) { uint8_t* a = (uint8_t*)d; while (n--) *a++ = 0; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

#define REC_MAX      (16384 + 256)           // largest record body TLS 1.3 allows (ciphertext)
#define HS_CAP       (64 * 1024)             // largest handshake message we accept (certificate lists are the big ones)
#define TLS_SUITE_CHACHA 0x1303
#define TLS_SUITE_AES128 0x1301

struct Dir { uint8_t secret[32], key[32], iv[12]; uint64_t seq; bool on; int suite; AesGcm ag; };

struct TlsConn {
    TlsIO io;
    uint8_t* rx;                    // one incoming record (5 byte header + body)
    int rxlen;
    uint8_t* plain;                 // decrypted record body
    int plainlen, plainpos; int plaintype;
    uint8_t* hs;                    // handshake message reassembly
    int hslen, hspos;
    Dir rd, wr;
    int suite;                      // the cipher suite the server chose
    TlsHash th;                     // transcript
    uint8_t th_prev[32];            // transcript hash from just BEFORE the message hs_next handed out last
    uint8_t hs_secret[32], master_secret[32];
    int cert_rc, alert; bool closed, failed, eof_unclean;
    unsigned int deadline; bool use_deadline;
};

// ---- small writer for building messages ----
struct W { uint8_t* p; int n, cap; bool bad; };
static void w8(W* w, unsigned v) { if (w->n + 1 > w->cap) { w->bad = true; return; } w->p[w->n++] = (uint8_t)v; }
static void w16(W* w, unsigned v) { w8(w, v >> 8); w8(w, v); }
static void w24(W* w, unsigned v) { w8(w, v >> 16); w8(w, v >> 8); w8(w, v); }
static void wb(W* w, const void* d, int len) { if (w->n + len > w->cap) { w->bad = true; return; } mcopy(w->p + w->n, d, len); w->n += len; }

// ================================================================================================================
// ChaCha20-Poly1305 for records (RFC 8439)
// ================================================================================================================
static void le64(uint8_t* o, uint64_t v) { for (int i = 0; i < 8; i++) o[i] = (uint8_t)(v >> (8 * i)); }
static void aead_mac(uint8_t tag[16], const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* ct, int ctlen) {
    uint8_t otk[32], zero[32], pad[16], lens[16];
    mzero(zero, 32); mzero(pad, 16);
    crypto_chacha20_ietf(otk, zero, 32, key, nonce, 0);                                     // block 0 = the one-time Poly1305 key
    crypto_poly1305_ctx pc; crypto_poly1305_init(&pc, otk);
    crypto_poly1305_update(&pc, aad, aadlen); if (aadlen % 16) crypto_poly1305_update(&pc, pad, 16 - aadlen % 16);
    crypto_poly1305_update(&pc, ct, ctlen); if (ctlen % 16) crypto_poly1305_update(&pc, pad, 16 - ctlen % 16);
    le64(lens, aadlen); le64(lens + 8, ctlen); crypto_poly1305_update(&pc, lens, 16);
    crypto_poly1305_final(&pc, tag);
    crypto_secure_wipe(otk, 32);
}
static void make_nonce(uint8_t nonce[12], const uint8_t iv[12], uint64_t seq) {
    mcopy(nonce, iv, 12);
    for (int i = 0; i < 8; i++) nonce[11 - i] ^= (uint8_t)(seq >> (8 * i));
}
// encrypts plain[len] -> out[len + 16]
static void aead_seal(const Dir* d, const uint8_t* aad, int aadlen, const uint8_t* plain, int len, uint8_t* out) {
    uint8_t nonce[12]; make_nonce(nonce, d->iv, d->seq);
    if (d->suite == TLS_SUITE_AES128) { aesgcm_seal(&d->ag, nonce, aad, aadlen, plain, len, out, out + len); return; }
    crypto_chacha20_ietf(out, plain, len, d->key, nonce, 1);
    aead_mac(out + len, d->key, nonce, aad, aadlen, out, len);
}
// checks and decrypts ct[len] (len includes the 16 byte tag) -> out[len - 16]. 0 = ok
static int aead_open(const Dir* d, const uint8_t* aad, int aadlen, const uint8_t* ct, int len, uint8_t* out) {
    if (len < 16) return -1;
    uint8_t nonce[12], tag[16]; make_nonce(nonce, d->iv, d->seq);
    if (d->suite == TLS_SUITE_AES128) return aesgcm_open(&d->ag, nonce, aad, aadlen, ct, len - 16, ct + len - 16, out);
    aead_mac(tag, d->key, nonce, aad, aadlen, ct, len - 16);
    if (!crypto_equal(tag, ct + len - 16, 16)) return -1;                                   // check BEFORE decrypting
    crypto_chacha20_ietf(out, ct, len - 16, d->key, nonce, 1);
    return 0;
}

// ================================================================================================================
// keys
// ================================================================================================================
static void set_keys(Dir* d, const uint8_t secret[32]) {
    mcopy(d->secret, secret, 32);
    if (d->suite == TLS_SUITE_AES128) {
        tls_expand_label(TLS_SHA256, d->key, 16, secret, "key", "", 0);
        aesgcm_init(&d->ag, d->key);
    } else {
        tls_expand_label(TLS_SHA256, d->key, 32, secret, "key", "", 0);
    }
    tls_expand_label(TLS_SHA256, d->iv, 12, secret, "iv", "", 0);
    d->seq = 0; d->on = true;
}

// ================================================================================================================
// records
// ================================================================================================================
static int now_expired(TlsConn* c) { return c->use_deadline && (int)(c->io.ticks(c->io.ctx) - c->deadline) > 0; }

// Reads exactly one record into c->rx (header + body). Returns 1 = complete, 0 = not yet, <0 = error.
static int rec_poll(TlsConn* c) {
    for (;;) {
        int want = c->rxlen < 5 ? 5 - c->rxlen : 5 + ((c->rx[3] << 8) | c->rx[4]) - c->rxlen;
        if (c->rxlen >= 5) {
            int blen = (c->rx[3] << 8) | c->rx[4];
            if (blen > REC_MAX || blen == 0 || (c->rx[1] != 3)) return TLSE_PROTO;
            if (c->rxlen == 5 + blen) return 1;
        }
        int n = c->io.recv(c->io.ctx, c->rx + c->rxlen, want);
        if (n < 0) return c->rxlen == 0 ? -1 : TLSE_IO;                                      // -1 = clean end of stream between records
        if (n == 0) return 0;
        c->rxlen += n;
    }
}
// Waits for a record and decrypts it. Result: c->plain / plainlen / plaintype. Returns 0 = got one, 1 = nothing yet (only when !wait), <0 error.
static int rec_read(TlsConn* c, bool wait) {
    for (;;) {
        int r = rec_poll(c);
        if (r < 0) { return r == -1 ? -1 : r; }
        if (r == 0) {
            if (!wait) return 1;
            if (now_expired(c)) return TLSE_TIMEOUT;
            continue;
        }
        int type = c->rx[0], blen = (c->rx[3] << 8) | c->rx[4];
        c->rxlen = 0;                                                                       // (the data stays in c->rx until the next read)
        if (!c->rd.on) {
            if (type == 20) { if (blen == 1 && c->rx[5] == 1) continue; return TLSE_PROTO; }   // a "change cipher spec" sent for old middleboxes: ignore
            if (type != 22 && type != 21) return TLSE_PROTO;
            mcopy(c->plain, c->rx + 5, blen); c->plainlen = blen; c->plainpos = 0; c->plaintype = type; return 0;
        }
        if (type == 20) { if (blen == 1 && c->rx[5] == 1) continue; return TLSE_PROTO; }
        if (type != 23) return TLSE_PROTO;                                                  // after the ServerHello everything must be encrypted
        if (aead_open(&c->rd, c->rx, 5, c->rx + 5, blen, c->plain)) return TLSE_CRYPTO;
        c->rd.seq++;
        int n = blen - 16;
        while (n > 0 && c->plain[n - 1] == 0) n--;                                          // strip the zero padding
        if (n == 0) return TLSE_PROTO;
        c->plaintype = c->plain[n - 1]; c->plainlen = n - 1; c->plainpos = 0;
        if (c->plainlen > 16384) return TLSE_PROTO;
        return 0;
    }
}
static int send_all(TlsConn* c, const uint8_t* d, int len) {
    while (len > 0) {
        int n = c->io.send(c->io.ctx, d, len);
        if (n < 0) return TLSE_IO;
        if (n == 0 && now_expired(c)) return TLSE_TIMEOUT;
        d += n; len -= n;
    }
    return 0;
}
static int rec_write(TlsConn* c, int type, const uint8_t* data, int len) {                // len <= 16384
    uint8_t hdr[5]; uint8_t* out = (uint8_t*)kmalloc(len + 1 + 16 + 5);
    if (!out) return TLSE_MEM;
    int total;
    if (!c->wr.on) { out[0] = (uint8_t)type; out[1] = 3; out[2] = 3; out[3] = (uint8_t)(len >> 8); out[4] = (uint8_t)len; mcopy(out + 5, data, len); total = 5 + len; }
    else {
        int clen = len + 1 + 16;
        hdr[0] = 23; hdr[1] = 3; hdr[2] = 3; hdr[3] = (uint8_t)(clen >> 8); hdr[4] = (uint8_t)clen;
        uint8_t* inner = (uint8_t*)kmalloc(len + 1);
        if (!inner) { kfree(out); return TLSE_MEM; }
        mcopy(inner, data, len); inner[len] = (uint8_t)type;
        mcopy(out, hdr, 5); aead_seal(&c->wr, hdr, 5, inner, len + 1, out + 5); c->wr.seq++;
        crypto_secure_wipe(inner, len + 1); kfree(inner);
        total = 5 + clen;
    }
    int rc = send_all(c, out, total);
    kfree(out);
    return rc;
}

// ---- handshake messages: reassembled from records, hashed into the transcript when handed out ----
static int hs_next(TlsConn* c, int* type, const uint8_t** body, int* blen) {
    for (;;) {
        int avail = c->hslen - c->hspos;
        if (avail >= 4) {
            const uint8_t* m = c->hs + c->hspos;
            int l = (m[1] << 16) | (m[2] << 8) | m[3];
            if (l > HS_CAP - 4) return TLSE_PROTO;
            if (avail >= 4 + l) {
                *type = m[0]; *body = m + 4; *blen = l;
                c->hspos += 4 + l;
                tls_hash_copy_final(&c->th, c->th_prev);
                tls_hash_update(&c->th, m, 4 + l);
                return 0;
            }
            if (c->hspos > 0) { for (int i = 0; i < avail; i++) c->hs[i] = c->hs[c->hspos + i]; c->hslen = avail; c->hspos = 0; }
        } else if (c->hspos > 0) { for (int i = 0; i < avail; i++) c->hs[i] = c->hs[c->hspos + i]; c->hslen = avail; c->hspos = 0; }
        int r = rec_read(c, true);
        if (r < 0) return r == -1 ? TLSE_IO : r;
        if (c->plaintype == 21) { if (c->plainlen >= 2) { c->alert = c->plain[1]; } return TLSE_ALERT; }
        if (c->plaintype != 22) return TLSE_PROTO;
        if (c->hslen + c->plainlen > HS_CAP) return TLSE_PROTO;
        mcopy(c->hs + c->hslen, c->plain, c->plainlen); c->hslen += c->plainlen;
    }
}

// ================================================================================================================
// the connection
// ================================================================================================================
TlsConn* tls_new(const TlsIO* io) {
    TlsConn* c = (TlsConn*)kmalloc(sizeof(TlsConn));
    if (!c) return 0;
    mzero(c, sizeof(*c)); c->io = *io;
    c->rx = (uint8_t*)kmalloc(5 + REC_MAX); c->plain = (uint8_t*)kmalloc(REC_MAX); c->hs = (uint8_t*)kmalloc(HS_CAP);
    if (!c->rx || !c->plain || !c->hs) { if (c->rx) kfree(c->rx); if (c->plain) kfree(c->plain); if (c->hs) kfree(c->hs); kfree(c); return 0; }
    return c;
}
void tls_free(TlsConn* c) {
    if (!c) return;
    uint8_t *rx = c->rx, *pl = c->plain, *hs = c->hs;
    crypto_secure_wipe(pl, REC_MAX); crypto_secure_wipe(hs, HS_CAP);
    crypto_secure_wipe(c, sizeof(*c));                                                      // all keys and secrets
    kfree(rx); kfree(pl); kfree(hs); kfree(c);
}
int tls_cert_code(const TlsConn* c) { return c->cert_rc; }
int tls_alert_code(const TlsConn* c) { return c->alert; }

static const uint8_t HRR_RANDOM[32] = {0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11,0xBE,0x1D,0x8C,0x02,0x1E,0x65,0xB8,0x91,
                                       0xC2,0xA2,0x11,0x16,0x7A,0xBB,0x8C,0x5E,0x07,0x9E,0x09,0xE2,0xC8,0xA8,0x33,0x9C};

int tls_connect(TlsConn* c, const char* host, unsigned long long now, int timeout) {
    int hostlen = slen(host);
    if (hostlen < 1 || hostlen > 200) return TLSE_PROTO;
    c->use_deadline = true; c->deadline = c->io.ticks(c->io.ctx) + (unsigned)timeout;
    tls_hash_init(&c->th, TLS_SHA256);

    // ---------------- ClientHello ----------------
    uint8_t xsec[32], xpub[32], random[32], sid[32];
    crypto_dh_keypair(xsec, xpub); crypto_random(random, 32); crypto_random(sid, 32);
    uint8_t msg[512]; W w = { msg, 0, (int)sizeof(msg), false };
    w8(&w, 1); w24(&w, 0);                                                                  // handshake type 1 + length (filled in below)
    w16(&w, 0x0303); wb(&w, random, 32);
    w8(&w, 32); wb(&w, sid, 32);                                                            // session id: random, only for "middlebox compatibility"
    w16(&w, 4); w16(&w, TLS_SUITE_CHACHA); w16(&w, TLS_SUITE_AES128);                        // ChaCha20 first: it is the quicker one in software
    w8(&w, 1); w8(&w, 0);                                                                   // no compression
    int extlen_at = w.n; w16(&w, 0);
    w16(&w, 0); w16(&w, hostlen + 5); w16(&w, hostlen + 3); w8(&w, 0); w16(&w, hostlen); wb(&w, host, hostlen);   // server_name
    w16(&w, 10); w16(&w, 4); w16(&w, 2); w16(&w, 0x001d);                                   // supported_groups: x25519
    w16(&w, 13); w16(&w, 10); w16(&w, 8); w16(&w, 0x0804); w16(&w, 0x0805); w16(&w, 0x0403); w16(&w, 0x0503);   // signature_algorithms
    w16(&w, 43); w16(&w, 3); w8(&w, 2); w16(&w, 0x0304);                                    // supported_versions: TLS 1.3 only
    w16(&w, 51); w16(&w, 38); w16(&w, 36); w16(&w, 0x001d); w16(&w, 32); wb(&w, xpub, 32);  // key_share
    int el = w.n - extlen_at - 2; msg[extlen_at] = (uint8_t)(el >> 8); msg[extlen_at + 1] = (uint8_t)el;
    int bl = w.n - 4; msg[1] = (uint8_t)(bl >> 16); msg[2] = (uint8_t)(bl >> 8); msg[3] = (uint8_t)bl;
    if (w.bad) return TLSE_PROTO;
    tls_hash_update(&c->th, msg, w.n);
    int rc = rec_write(c, 22, msg, w.n);
    if (rc) return rc;
    { static const uint8_t ccs[1] = {1}; rc = rec_write(c, 20, ccs, 1); if (rc) return rc; }   // the compatibility "change cipher spec"

    // ---------------- ServerHello ----------------
    int type, blen; const uint8_t* b;
    rc = hs_next(c, &type, &b, &blen);
    if (rc) { if (rc == TLSE_ALERT && (c->alert == 70 || c->alert == 40 || c->alert == 47)) return TLSE_UNSUPPORTED; return rc; }
    if (type != 2 || blen < 38 + 2 + 2 + 1 + 2) return TLSE_PROTO;
    int p = 0;
    if (b[p] != 3 || b[p + 1] != 3) return TLSE_PROTO; p += 2;
    const uint8_t* srandom = b + p; p += 32;
    if (crypto_equal(srandom, HRR_RANDOM, 32)) return TLSE_UNSUPPORTED;                     // HelloRetryRequest
    if (b[p] != 32 || p + 1 + 32 > blen || !crypto_equal(b + p + 1, sid, 32)) return TLSE_PROTO; p += 33;
    if (p + 5 > blen) return TLSE_PROTO;
    int suite = (b[p] << 8) | b[p + 1]; p += 2;
    if ((suite != TLS_SUITE_CHACHA && suite != TLS_SUITE_AES128) || b[p] != 0) return TLSE_UNSUPPORTED; p += 1;
    c->suite = suite; c->rd.suite = suite; c->wr.suite = suite;
    int extl = (b[p] << 8) | b[p + 1]; p += 2;
    if (p + extl != blen) return TLSE_PROTO;
    bool got_ver = false; const uint8_t* server_pub = 0;
    while (p < blen) {
        if (p + 4 > blen) return TLSE_PROTO;
        int et = (b[p] << 8) | b[p + 1], el2 = (b[p + 2] << 8) | b[p + 3]; p += 4;
        if (p + el2 > blen) return TLSE_PROTO;
        if (et == 43) { if (el2 != 2 || b[p] != 3 || b[p + 1] != 4) return TLSE_UNSUPPORTED; got_ver = true; }
        else if (et == 51) { if (el2 != 36 || b[p] != 0x00 || b[p + 1] != 0x1d || b[p + 2] != 0 || b[p + 3] != 32) return TLSE_PROTO; server_pub = b + p + 4; }
        else return TLSE_PROTO;                                                             // the server may only send what we asked for
        p += el2;
    }
    if (!got_ver || !server_pub) return TLSE_UNSUPPORTED;                                   // no supported_versions: a TLS 1.2 server

    // ---------------- key schedule ----------------
    uint8_t shared[32], zero[32], early[32], derived[32], th[32], empty_hash[32], c_hs[32], s_hs[32];
    mzero(zero, 32);
    if (crypto_dh_shared(shared, xsec, server_pub)) return TLSE_PROTO;                      // refuses all-zero results (bad public keys)
    crypto_secure_wipe(xsec, 32);
    tls_hash_once(TLS_SHA256, empty_hash, "", 0);
    tls_hkdf_extract(TLS_SHA256, early, 0, 0, zero, 32);
    tls_expand_label(TLS_SHA256, derived, 32, early, "derived", empty_hash, 32);
    tls_hkdf_extract(TLS_SHA256, c->hs_secret, derived, 32, shared, 32);
    crypto_secure_wipe(shared, 32);
    tls_hash_copy_final(&c->th, th);                                                        // hash of ClientHello + ServerHello
    tls_expand_label(TLS_SHA256, c_hs, 32, c->hs_secret, "c hs traffic", th, 32);
    tls_expand_label(TLS_SHA256, s_hs, 32, c->hs_secret, "s hs traffic", th, 32);
    set_keys(&c->rd, s_hs);
    set_keys(&c->wr, c_hs);
    // the server's handshake messages are now encrypted: the read side needs its keys, the write side stays plain until Finished
    c->wr.on = false; Dir wr_hs = c->wr; wr_hs.on = true; c->wr.on = false;
    if (c->hspos != c->hslen) return TLSE_PROTO;                                            // the ServerHello record must hold nothing else
    c->hspos = c->hslen = 0;

    // ---------------- EncryptedExtensions .. Finished ----------------
    uint8_t* certmsg = 0; int certmsg_len = 0; TlsLeafKey leaf; mzero(&leaf, sizeof(leaf)); bool have_leaf = false;
    int state = 0; bool cert_request = false;                                               // 0 EE, 1 Cert, 2 CV, 3 Fin
    uint8_t th_cert[32];
    rc = 0;
    for (;;) {
        rc = hs_next(c, &type, &b, &blen);
        if (rc) break;
        if (state == 0) {
            if (type != 8) { rc = TLSE_PROTO; break; }
            int q = 0; if (blen < 2) { rc = TLSE_PROTO; break; }
            int l = (b[0] << 8) | b[1]; q = 2; if (q + l != blen) { rc = TLSE_PROTO; break; }
            while (q < blen) {                                                              // walk the extensions: nothing is needed from them
                if (q + 4 > blen) { rc = TLSE_PROTO; break; }
                int el3 = (b[q + 2] << 8) | b[q + 3]; q += 4 + el3;
                if (q > blen) { rc = TLSE_PROTO; break; }
            }
            if (rc) break;
            state = 1;
        } else if (state == 1) {
            if (type == 13) { cert_request = true; continue; }                              // CertificateRequest: we will send an empty certificate list
            if (type != 11) { rc = TLSE_PROTO; break; }
            certmsg = (uint8_t*)kmalloc(blen); if (!certmsg) { rc = TLSE_MEM; break; }
            mcopy(certmsg, b, blen); certmsg_len = blen;
            const uint8_t* cb = certmsg; int cl = blen;
            if (cl < 4 || cb[0] != 0) { rc = TLSE_PROTO; break; }                           // certificate_request_context must be empty
            int listlen = (cb[1] << 16) | (cb[2] << 8) | cb[3];
            if (listlen + 4 != cl) { rc = TLSE_PROTO; break; }
            const unsigned char* cp[8]; int cls[8]; int nc = 0; int q = 4;
            while (q < cl) {
                if (q + 3 > cl) { rc = TLSE_PROTO; break; }
                int l = (cb[q] << 16) | (cb[q + 1] << 8) | cb[q + 2]; q += 3;
                if (l < 1 || q + l + 2 > cl) { rc = TLSE_PROTO; break; }
                if (nc < 8) { cp[nc] = cb + q; cls[nc] = l; nc++; } else { c->cert_rc = TLSV_TOO_LONG; rc = TLSE_CERT; break; }
                q += l; int xl = (cb[q] << 8) | cb[q + 1]; q += 2 + xl;
                if (q > cl) { rc = TLSE_PROTO; break; }
            }
            if (rc) break;
            if (nc == 0) { rc = TLSE_PROTO; break; }
            int vr = tls_verify_chain(cp, cls, nc, host, now, &leaf);
            if (vr) { c->cert_rc = vr; rc = TLSE_CERT; break; }
            have_leaf = true;
            tls_hash_copy_final(&c->th, th_cert);                                           // transcript up to and including Certificate
            state = 2;
        } else if (state == 2) {
            if (type != 15 || blen < 4) { rc = TLSE_PROTO; break; }
            int scheme = (b[0] << 8) | b[1], sl = (b[2] << 8) | b[3];
            if (4 + sl != blen) { rc = TLSE_PROTO; break; }
            if (scheme != 0x0804 && scheme != 0x0805 && scheme != 0x0403 && scheme != 0x0503) { rc = TLSE_UNSUPPORTED; break; }
            uint8_t content[64 + 33 + 1 + 32];
            for (int i = 0; i < 64; i++) content[i] = 0x20;
            mcopy(content + 64, "TLS 1.3, server CertificateVerify", 33); content[97] = 0; mcopy(content + 98, th_cert, 32);
            if (!have_leaf || tls_verify_with_leaf(&leaf, scheme, content, sizeof(content), b + 4, sl)) { rc = TLSE_SIG; break; }
            state = 3;
        } else {
            if (type != 20 || blen != 32) { rc = TLSE_PROTO; break; }
            // Finished: HMAC over the transcript up to (not including) this message, keyed with the server's handshake key
            uint8_t fin_key[32], expect[32];
            tls_expand_label(TLS_SHA256, fin_key, 32, c->rd.secret, "finished", "", 0);
            tls_hmac(TLS_SHA256, expect, fin_key, 32, c->th_prev, 32);
            crypto_secure_wipe(fin_key, 32);
            if (!crypto_equal(expect, b, 32)) { rc = TLSE_FINISHED; break; }
            state = 4; break;
        }
    }
    if (certmsg) { kfree(certmsg); certmsg = 0; }
    if (rc) { crypto_secure_wipe(c_hs, 32); crypto_secure_wipe(s_hs, 32); c->failed = true; return rc; }

    // ---------------- application keys, client Finished ----------------
    uint8_t th_sf[32], master[32], c_ap[32], s_ap[32], thf[32];
    tls_hash_copy_final(&c->th, th_sf);                                                     // ClientHello .. server Finished
    tls_expand_label(TLS_SHA256, derived, 32, c->hs_secret, "derived", empty_hash, 32);
    tls_hkdf_extract(TLS_SHA256, c->master_secret, derived, 32, zero, 32);
    tls_expand_label(TLS_SHA256, c_ap, 32, c->master_secret, "c ap traffic", th_sf, 32);
    tls_expand_label(TLS_SHA256, s_ap, 32, c->master_secret, "s ap traffic", th_sf, 32);
    (void)master;
    c->wr = wr_hs;                                                                          // from now on we encrypt with the handshake keys
    if (cert_request) {                                                                     // we have no client certificate: say so with an empty list
        static const uint8_t emptycert[8] = {11, 0, 0, 4, 0, 0, 0, 0};
        tls_hash_update(&c->th, emptycert, 8);
        rc = rec_write(c, 22, emptycert, 8); if (rc) return rc;
    }
    tls_hash_copy_final(&c->th, thf);
    uint8_t fkey[32], verify[36];
    tls_expand_label(TLS_SHA256, fkey, 32, c_hs, "finished", "", 0);
    verify[0] = 20; verify[1] = 0; verify[2] = 0; verify[3] = 32;
    tls_hmac(TLS_SHA256, verify + 4, fkey, 32, thf, 32);
    crypto_secure_wipe(fkey, 32);
    rc = rec_write(c, 22, verify, 36); if (rc) return rc;
    set_keys(&c->wr, c_ap);                                                                 // switch our sending keys to the application keys
    set_keys(&c->rd, s_ap);
    crypto_secure_wipe(c_hs, 32); crypto_secure_wipe(s_hs, 32); crypto_secure_wipe(c_ap, 32); crypto_secure_wipe(s_ap, 32);
    crypto_secure_wipe(c->hs_secret, 32); crypto_secure_wipe(&wr_hs, sizeof(wr_hs));
    c->hspos = c->hslen = 0; c->use_deadline = false;
    return 0;
}

// ---------------- using the connection ----------------
int tls_write(TlsConn* c, const void* data, int len, int timeout) {
    if (c->failed || c->closed) return TLSE_IO;
    c->use_deadline = true; c->deadline = c->io.ticks(c->io.ctx) + (unsigned)timeout;
    const uint8_t* p = (const uint8_t*)data;
    while (len > 0) {
        int n = len > 16384 ? 16384 : len;
        int rc = rec_write(c, 23, p, n);
        if (rc) { c->failed = true; c->use_deadline = false; return rc; }
        p += n; len -= n;
    }
    c->use_deadline = false;
    return 0;
}
static int update_keys(Dir* d) {
    uint8_t ns[32]; tls_expand_label(TLS_SHA256, ns, 32, d->secret, "traffic upd", "", 0);
    set_keys(d, ns); crypto_secure_wipe(ns, 32); return 0;
}
int tls_read(TlsConn* c, void* buf, int max) {
    if (max <= 0) return 0;
    uint8_t* out = (uint8_t*)buf;
    for (;;) {
        if (c->plainpos < c->plainlen && c->plaintype == 23) {                              // leftover application data
            int n = c->plainlen - c->plainpos; if (n > max) n = max;
            mcopy(out, c->plain + c->plainpos, n); c->plainpos += n; return n;
        }
        if (c->failed) return TLSE_IO;
        if (c->closed) return c->eof_unclean ? -2 : -1;
        int r = rec_read(c, false);
        if (r == 1) return 0;                                                               // nothing yet
        if (r == -1) { c->closed = true; c->eof_unclean = true; return -2; }                // the TCP stream ended WITHOUT close_notify: the data may be cut short (the caller must check lengths)
        if (r < 0) { c->failed = true; return r; }
        if (c->plaintype == 23) { continue; }
        if (c->plaintype == 21) {
            if (c->plainlen < 2) { c->failed = true; return TLSE_PROTO; }
            c->alert = c->plain[1];
            if (c->plain[1] == 0) { c->closed = true; return -1; }                          // close_notify
            c->failed = true; return TLSE_ALERT;
        }
        if (c->plaintype == 22) {                                                           // post-handshake messages
            int p = 0;
            while (p + 4 <= c->plainlen) {
                int t = c->plain[p], l = (c->plain[p + 1] << 16) | (c->plain[p + 2] << 8) | c->plain[p + 3];
                if (p + 4 + l > c->plainlen) { c->failed = true; return TLSE_PROTO; }
                if (t == 24) {                                                              // KeyUpdate
                    if (l != 1 || c->plain[p + 4] > 1) { c->failed = true; return TLSE_PROTO; }
                    update_keys(&c->rd);
                    if (c->plain[p + 4] == 1) {                                             // the server wants us to change our keys too
                        static const uint8_t ku[5] = {24, 0, 0, 1, 0};
                        if (rec_write(c, 22, ku, 5)) { c->failed = true; return TLSE_IO; }
                        update_keys(&c->wr);
                    }
                } else if (t != 4) { c->failed = true; return TLSE_PROTO; }                // NewSessionTicket is ignored, anything else is wrong
                p += 4 + l;
            }
            if (p != c->plainlen) { c->failed = true; return TLSE_PROTO; }
            c->plainpos = c->plainlen; continue;
        }
        c->failed = true; return TLSE_PROTO;
    }
}
void tls_close_notify(TlsConn* c) {
    if (c->failed || !c->wr.on) return;
    static const uint8_t al[2] = {1, 0};
    c->use_deadline = true; c->deadline = c->io.ticks(c->io.ctx) + 100;
    rec_write(c, 21, al, 2);
    c->use_deadline = false;
}
const char* tls_error_text(int code, int cert) {
    switch (code) {
    case TLSE_IO: return "The connection broke during the secure handshake.";
    case TLSE_TIMEOUT: return "The secure connection timed out.";
    case TLSE_PROTO: return "The server sent invalid secure-connection data.";
    case TLSE_ALERT: return "The server refused the secure connection.";
    case TLSE_UNSUPPORTED: return "This server needs something XIE does not support yet (XIE needs TLS 1.3 with ChaCha20 or AES-128-GCM).";
    case TLSE_SIG: return "The server could not prove that it owns its certificate.";
    case TLSE_FINISHED: return "The secure handshake was tampered with.";
    case TLSE_CRYPTO: return "A secure record failed its integrity check.";
    case TLSE_MEM: return "Not enough memory for a secure connection.";
    case TLSE_CERT:
        switch (cert) {
        case TLSV_BAD_CERT: return "The site's certificate could not be read.";
        case TLSV_NO_ISSUER: {
            static char note[420];
            const char* a = "The site's certificate was not issued by an authority XIE trusts. The chain it sent (subject by issuer): ";
            int n = 0; while (a[n]) { note[n] = a[n]; n++; }
            const char* q = tls_last_issuer(); int k = 0;
            if (!q[0]) q = "(unknown)";
            while (q[k] && n < 410) note[n++] = q[k++];
            note[n++] = '.'; note[n] = 0;
            return note;
        }
        case TLSV_BAD_SIG: return "A signature in the site's certificate chain is wrong.";
        case TLSV_EXPIRED: return "The site's certificate is expired or not valid yet. (If every site says this, the date on this PC is wrong.)";
        case TLSV_BAD_NAME: return "The site's certificate is for a different web site name.";
        case TLSV_NOT_CA: return "The certificate chain has a certificate that may not sign other certificates.";
        case TLSV_BAD_USE: return "The site's certificate may not be used for web servers.";
        case TLSV_UNSUPPORTED: return "The site's certificate uses something XIE does not support.";
        default: return "The site's certificate is not acceptable.";
        }
    }
    return "Secure connection failed.";
}
