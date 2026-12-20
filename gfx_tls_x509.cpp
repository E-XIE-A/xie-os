// gfx_tls_x509.cpp - reads X.509 certificates (DER) and checks a server's certificate chain. See gfx_tls_x509.h.
//
// WHAT IS CHECKED for the server's certificate ("leaf"):
//   * the chain: leaf -> (helper certificates the server sent) -> a certificate authority in gfx_tls_roots.cpp, every signature good
//   * every certificate in the chain is inside its validity dates (needs the PC clock to be right)
//   * every helper certificate is allowed to be a CA (basicConstraints cA, keyUsage keyCertSign, pathLen)
//   * the leaf is for THIS web site name (subjectAltName dNSName, with simple "*." wildcards) and may be used for web servers
//   * any extension marked "critical" that we do not understand makes the certificate unacceptable (RFC 5280)
// NOT checked (honest list): revocation (CRL/OCSP: no network calls while connecting), name constraints (certificates that use
// them are refused), certificate transparency, and the root list is a short list (tools/mkroots.py).
#include "gfx_tls_x509.h"

static const TlsRoot* g_roots = tls_roots;
static int g_nroots_v = -1;
extern "C" void tls_set_roots(const TlsRoot* r, int n) { g_roots = r; g_nroots_v = n; }    // for tests only
static int nroots() { return g_nroots_v >= 0 ? g_nroots_v : tls_nroots; }

static bool meq(const uint8_t* a, const uint8_t* b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return false; return true; }
static void mzero(void* d, size_t n) { uint8_t* a = (uint8_t*)d; while (n--) *a++ = 0; }

// ---- DER reading ----
struct Der { const uint8_t* p; int len; };
static bool der_read(Der* in, int* tag, Der* val, Der* raw = 0) {
    if (in->len < 2) return false;
    const uint8_t* start = in->p;
    int t = in->p[0]; if ((t & 0x1f) == 0x1f) return false;
    int l = in->p[1], hl = 2;
    if (l & 0x80) {
        int nb = l & 0x7f;
        if (nb == 0 || nb > 3 || in->len < 2 + nb) return false;
        l = 0; for (int i = 0; i < nb; i++) l = (l << 8) | in->p[2 + i];
        hl = 2 + nb;
        if (l < 128) return false;                                                      // DER: long form only when needed
    }
    if (l < 0 || l > in->len - hl) return false;
    *tag = t; val->p = in->p + hl; val->len = l;
    if (raw) { raw->p = start; raw->len = hl + l; }
    in->p += hl + l; in->len -= hl + l;
    return true;
}
static bool der_expect(Der* in, int tag, Der* val, Der* raw = 0) { int t; return der_read(in, &t, val, raw) && t == tag; }

// ---- parsed certificate ----
enum { KEY_NONE = 0, KEY_RSA = 1, KEY_P256 = 2, KEY_P384 = 3 };
struct PubKey { int type; Der n, e, point; };
enum { SIG_NONE = 0, SIG_RSA256, SIG_RSA384, SIG_EC256, SIG_EC384 };
struct XCert {
    Der tbs, issuer, subject, sig, san;
    int sigalg;
    uint64_t not_before, not_after;
    PubKey key;
    bool has_bc, is_ca, has_pathlen; int pathlen;
    bool has_ku; int ku;                       // bit 5 (keyCertSign) = 0x04 in first byte, bit 0 (digitalSignature) = 0x80
    bool has_eku, eku_server;
    bool has_san;
};

static bool oid_is(const Der& d, const uint8_t* o, int n) { return d.len == n && meq(d.p, o, n); }
static const uint8_t OID_RSA256[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b};
static const uint8_t OID_RSA384[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0c};
static const uint8_t OID_EC256[] = {0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02};
static const uint8_t OID_EC384[] = {0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x03};
static const uint8_t OID_RSAENC[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
static const uint8_t OID_ECPUB[] = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
static const uint8_t OID_P256[] = {0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
static const uint8_t OID_P384[] = {0x2b,0x81,0x04,0x00,0x22};
static const uint8_t OID_SERVERAUTH[] = {0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x01};
static const uint8_t OID_ANYEKU[] = {0x55,0x1d,0x25,0x00};

static int sigalg_of(const Der& algid) {                       // algid = the content of AlgorithmIdentifier
    Der a = algid, oid; if (!der_expect(&a, 0x06, &oid)) return SIG_NONE;
    if (oid_is(oid, OID_RSA256, 9)) return SIG_RSA256;
    if (oid_is(oid, OID_RSA384, 9)) return SIG_RSA384;
    if (oid_is(oid, OID_EC256, 8)) return SIG_EC256;
    if (oid_is(oid, OID_EC384, 8)) return SIG_EC384;
    return SIG_NONE;                                           // SHA-1, SHA-512, PSS certificates ...: not accepted
}

// SubjectPublicKeyInfo content -> PubKey
static bool parse_spki(Der spki, PubKey* k) {
    Der alg, bits, oid; int t;
    mzero(k, sizeof(*k));
    if (!der_expect(&spki, 0x30, &alg) || !der_expect(&spki, 0x03, &bits) || spki.len != 0) return false;
    if (bits.len < 2 || bits.p[0] != 0) return false;
    Der key = { bits.p + 1, bits.len - 1 };
    if (!der_expect(&alg, 0x06, &oid)) return false;
    if (oid_is(oid, OID_RSAENC, 9)) {
        Der seq, n, e;
        if (!der_expect(&key, 0x30, &seq) || key.len != 0) return false;
        if (!der_expect(&seq, 0x02, &n) || !der_expect(&seq, 0x02, &e) || seq.len != 0) return false;
        while (n.len > 1 && n.p[0] == 0) { n.p++; n.len--; }
        while (e.len > 1 && e.p[0] == 0) { e.p++; e.len--; }
        if (n.len < 64 || n.len > 512 || e.len < 1 || e.len > 4) return false;
        k->type = KEY_RSA; k->n = n; k->e = e; return true;
    }
    if (oid_is(oid, OID_ECPUB, 7)) {
        Der cv; if (!der_expect(&alg, 0x06, &cv)) return false;
        if (oid_is(cv, OID_P256, 8) && key.len == 65 && key.p[0] == 4) { k->type = KEY_P256; k->point = key; return true; }
        if (oid_is(cv, OID_P384, 5) && key.len == 97 && key.p[0] == 4) { k->type = KEY_P384; k->point = key; return true; }
    }
    return false;
}

static bool parse_time(const Der& d, int tag, uint64_t* out) {
    const uint8_t* p = d.p; int digits = tag == 0x17 ? 12 : 14;
    if (d.len != digits + 1 || p[digits] != 'Z') return false;
    uint64_t v = 0;
    for (int i = 0; i < digits; i++) { if (p[i] < '0' || p[i] > '9') return false; v = v * 10 + (p[i] - '0'); }
    if (tag == 0x17) { int yy = (p[0] - '0') * 10 + (p[1] - '0'); v += (yy >= 50 ? 1900ull : 2000ull) * 10000000000ull; }
    *out = v; return true;
}

static int parse_cert(const uint8_t* data, int len, XCert* c) {
    mzero(c, sizeof(*c));
    Der top = { data, len }, cert, tbsraw, tbs, algid, sigbits;
    if (!der_expect(&top, 0x30, &cert) || top.len != 0) return TLSV_BAD_CERT;
    if (!der_expect(&cert, 0x30, &tbs, &tbsraw)) return TLSV_BAD_CERT;
    if (!der_expect(&cert, 0x30, &algid) || !der_expect(&cert, 0x03, &sigbits) || cert.len != 0) return TLSV_BAD_CERT;
    if (sigbits.len < 2 || sigbits.p[0] != 0) return TLSV_BAD_CERT;
    c->tbs = tbsraw; c->sig.p = sigbits.p + 1; c->sig.len = sigbits.len - 1;
    c->sigalg = sigalg_of(algid);
    int t; Der v, raw;
    if (tbs.len < 2) return TLSV_BAD_CERT;
    if (tbs.p[0] == 0xA0) { if (!der_read(&tbs, &t, &v)) return TLSV_BAD_CERT; }          // version
    if (!der_expect(&tbs, 0x02, &v)) return TLSV_BAD_CERT;                                  // serial number
    Der inner;
    if (!der_expect(&tbs, 0x30, &inner)) return TLSV_BAD_CERT;                              // signature algorithm (must repeat the outer one)
    if (sigalg_of(inner) != c->sigalg) return TLSV_BAD_CERT;
    if (!der_expect(&tbs, 0x30, &v, &c->issuer)) return TLSV_BAD_CERT;
    Der validity; if (!der_expect(&tbs, 0x30, &validity)) return TLSV_BAD_CERT;
    Der tv; int tt;
    if (!der_read(&validity, &tt, &tv) || (tt != 0x17 && tt != 0x18) || !parse_time(tv, tt, &c->not_before)) return TLSV_BAD_CERT;
    if (!der_read(&validity, &tt, &tv) || (tt != 0x17 && tt != 0x18) || !parse_time(tv, tt, &c->not_after)) return TLSV_BAD_CERT;
    if (!der_expect(&tbs, 0x30, &v, &c->subject)) return TLSV_BAD_CERT;
    Der spki;
    if (!der_expect(&tbs, 0x30, &spki)) return TLSV_BAD_CERT;
    if (!parse_spki(spki, &c->key)) c->key.type = KEY_NONE;                                 // unsupported key: fine unless we need it
    // optional [1] [2] then [3] extensions
    while (tbs.len > 0) {
        Der body;
        if (!der_read(&tbs, &t, &body)) return TLSV_BAD_CERT;
        if (t == 0xA1 || t == 0xA2) continue;
        if (t != 0xA3) return TLSV_BAD_CERT;
        Der exts; if (!der_expect(&body, 0x30, &exts) || body.len != 0) return TLSV_BAD_CERT;
        while (exts.len > 0) {
            Der ext, oid, val; bool critical = false;
            if (!der_expect(&exts, 0x30, &ext) || !der_expect(&ext, 0x06, &oid)) return TLSV_BAD_CERT;
            if (ext.len > 0 && ext.p[0] == 0x01) { Der b; if (!der_expect(&ext, 0x01, &b) || b.len != 1) return TLSV_BAD_CERT; critical = b.p[0] != 0; }
            if (!der_expect(&ext, 0x04, &val) || ext.len != 0) return TLSV_BAD_CERT;
            bool known = false;
            if (oid.len == 3 && oid.p[0] == 0x55 && oid.p[1] == 0x1d) {
                switch (oid.p[2]) {
                case 0x13: {                                                                // basicConstraints
                    known = true; Der s; Der x = val;
                    if (!der_expect(&x, 0x30, &s) || x.len != 0) return TLSV_BAD_CERT;
                    c->has_bc = true;
                    if (s.len > 0 && s.p[0] == 0x01) { Der b; if (!der_expect(&s, 0x01, &b) || b.len != 1) return TLSV_BAD_CERT; c->is_ca = b.p[0] != 0; }
                    if (s.len > 0) { Der pl; if (!der_expect(&s, 0x02, &pl) || pl.len < 1 || pl.len > 2) return TLSV_BAD_CERT; c->has_pathlen = true; c->pathlen = pl.p[pl.len - 1]; }
                    break; }
                case 0x0f: {                                                                // keyUsage
                    known = true; Der x = val, b;
                    if (!der_expect(&x, 0x03, &b) || b.len < 2) return TLSV_BAD_CERT;
                    c->has_ku = true; c->ku = b.p[1]; break; }
                case 0x25: {                                                                // extendedKeyUsage
                    known = true; Der x = val, s;
                    if (!der_expect(&x, 0x30, &s)) return TLSV_BAD_CERT;
                    c->has_eku = true;
                    while (s.len > 0) { Der o; if (!der_expect(&s, 0x06, &o)) return TLSV_BAD_CERT; if (oid_is(o, OID_SERVERAUTH, 8) || oid_is(o, OID_ANYEKU, 4)) c->eku_server = true; }
                    break; }
                case 0x11: {                                                                // subjectAltName
                    known = true; Der x = val, s;
                    if (!der_expect(&x, 0x30, &s)) return TLSV_BAD_CERT;
                    c->has_san = true; c->san = s; break; }
                case 0x0e: case 0x23: case 0x1f: case 0x20: case 0x24: case 0x36: known = true; break;   // SKI AKI CRLDP policies policyConstraints inhibitAny
                }
            } else if (oid.len == 8 && oid.p[0] == 0x2b && oid.p[1] == 0x06 && oid.p[6] == 0x01 && oid.p[7] == 0x01) known = true;      // AIA
            else if (oid.len >= 9 && oid.p[0] == 0x2b && oid.p[1] == 0x06 && oid.p[2] == 0x01 && oid.p[3] == 0x04 && oid.p[4] == 0x01 && oid.p[5] == 0xd6 && oid.p[6] == 0x79) known = true;   // SCT list
            if (critical && !known) return TLSV_UNSUPPORTED;                                // includes nameConstraints (2.5.29.30)
        }
    }
    return 0;
}

// ---- signature of a certificate ----
static int ec_sig_parse(const Der& sig, Der* r, Der* s) {
    Der x = sig, seq;
    if (!der_expect(&x, 0x30, &seq) || x.len != 0) return -1;
    if (!der_expect(&seq, 0x02, r) || !der_expect(&seq, 0x02, s) || seq.len != 0) return -1;
    if (r->len < 1 || s->len < 1) return -1;
    if (r->p[0] & 0x80 || s->p[0] & 0x80) return -1;                                        // negative numbers are not valid signatures
    return 0;
}
static int verify_cert_sig(const XCert* c, const PubKey* k) {
    int alg = c->sigalg;
    if (alg == SIG_NONE) return TLSV_UNSUPPORTED;
    int hashalg = (alg == SIG_RSA384 || alg == SIG_EC384) ? TLS_SHA384 : TLS_SHA256;
    uint8_t dg[48]; tls_hash_once(hashalg, dg, c->tbs.p, c->tbs.len);
    if (alg == SIG_RSA256 || alg == SIG_RSA384) {
        if (k->type != KEY_RSA) return TLSV_BAD_SIG;
        return tls_rsa_pkcs1_verify(k->n.p, k->n.len, k->e.p, k->e.len, hashalg, dg, c->sig.p, c->sig.len) == 0 ? 0 : TLSV_BAD_SIG;
    }
    if (k->type != KEY_P256 && k->type != KEY_P384) return TLSV_BAD_SIG;
    Der r, s; if (ec_sig_parse(c->sig, &r, &s)) return TLSV_BAD_SIG;
    return tls_ecdsa_verify(k->type == KEY_P384 ? 384 : 256, k->point.p, k->point.len, dg, tls_hash_len(hashalg), r.p, r.len, s.p, s.len) == 0 ? 0 : TLSV_BAD_SIG;
}

// ---- host names ----
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
int tls_hostname_match(const char* pat, int plen, const char* host) {
    int hl = 0; while (host[hl]) hl++;
    if (plen <= 0 || hl <= 0 || plen > 253 || hl > 253) return 0;
    for (int i = 0; i < plen; i++) if (pat[i] == 0 || (unsigned char)pat[i] < 33 || (unsigned char)pat[i] > 126) return 0;
    if (pat[plen - 1] == '.') plen--;
    if (host[hl - 1] == '.') hl--;
    if (plen >= 2 && pat[0] == '*' && pat[1] == '.') {
        const char* rest = pat + 1; int rl = plen - 1;                                      // ".example.com"
        int dots = 0; for (int i = 1; i < rl; i++) if (rest[i] == '.') dots++;
        for (int i = 0; i < rl; i++) if (rest[i] == '*') return 0;
        if (dots < 1) return 0;                                                             // "*.com" is not allowed
        int first = 0; while (first < hl && host[first] != '.') first++;                   // the first label of the host
        if (first == 0 || hl - first != rl) return 0;
        for (int i = 0; i < rl; i++) if (lower(host[first + i]) != lower(rest[i])) return 0;
        return 1;
    }
    for (int i = 0; i < plen; i++) if (pat[i] == '*') return 0;
    if (plen != hl) return 0;
    for (int i = 0; i < hl; i++) if (lower(pat[i]) != lower(host[i])) return 0;
    return 1;
}
static bool name_ok(const XCert* c, const char* host) {
    if (!c->has_san) return false;                                                          // the old "common name" is not used any more
    bool allnum = true; for (const char* h = host; *h; h++) if (!((*h >= '0' && *h <= '9') || *h == '.' || *h == ':')) allnum = false;
    if (allnum) return false;                                                               // https://1.2.3.4/ : IP names are not supported
    Der s = c->san; int t; Der v;
    while (s.len > 0) {
        if (!der_read(&s, &t, &v)) return false;
        if (t == 0x82 && tls_hostname_match((const char*)v.p, v.len, host)) return true;
    }
    return false;
}

static bool dates_ok(const XCert* c, uint64_t now) { return now >= c->not_before && now <= c->not_after; }
static bool ca_ok(const XCert* c) { return c->has_bc && c->is_ca && (!c->has_ku || (c->ku & 0x04)); }
static bool der_eq(const Der& a, const Der& b) { return a.len == b.len && meq(a.p, b.p, a.len); }

// For the error page: which certificates the server sent, as plain text: "subject (by issuer); subject (by issuer)". Only a cleaned-up
// common name of each is kept (letters, digits, a few symbols), so a hostile server can not put anything dangerous on the page.
static char g_chain_note[300];
const char* tls_last_issuer() { return g_chain_note; }
static int cn_text(const Der& name, char* out, int cap) {                    // appends the commonName (or the first text) of a DN, returns how many chars
    int n = 0;
    for (int i = 0; i + 7 < name.len; i++) {
        if (name.p[i] == 0x06 && name.p[i + 1] == 0x03 && name.p[i + 2] == 0x55 && name.p[i + 3] == 0x04 && name.p[i + 4] == 0x03) {   // OID 2.5.4.3
            int l = name.p[i + 6], o = i + 7;
            if (l > 100 || o + l > name.len) break;
            for (int k = 0; k < l && n < cap; k++) {
                uint8_t ch = name.p[o + k];
                bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ' || ch == '.' || ch == '-' || ch == '_';
                out[n++] = ok ? (char)ch : '?';
            }
            break;
        }
    }
    return n;
}
static void note_chain(const XCert* cs, int count) {
    int n = 0;
    for (int i = 0; i < count && i < 5; i++) {
        if (n > 200) break;
        if (i) { g_chain_note[n++] = ';'; g_chain_note[n++] = ' '; }
        n += cn_text(cs[i].subject, g_chain_note + n, 30);
        const char* by = " by ";
        for (int k = 0; by[k]; k++) g_chain_note[n++] = by[k];
        n += cn_text(cs[i].issuer, g_chain_note + n, 36);
    }
    g_chain_note[n] = 0;
}

int tls_verify_chain(const unsigned char* const* certs, const int* lens, int count, const char* hostname,
                     unsigned long long now, TlsLeafKey* leaf) {
    const int MAXC = 8;
    mzero(leaf, sizeof(*leaf));                                                             // never leave stale pointers behind
    g_chain_note[0] = 0;
    if (count < 1 || count > MAXC) return TLSV_TOO_LONG;
    XCert cs[MAXC];
    for (int i = 0; i < count; i++) { int rc = parse_cert(certs[i], lens[i], &cs[i]); if (rc) return rc; }
    const XCert* L = &cs[0];
    if (!dates_ok(L, now)) return TLSV_EXPIRED;
    if (L->has_eku && !L->eku_server) return TLSV_BAD_USE;
    if (L->has_ku && (L->ku & 0x04)) { /* a CA key used as a server key: allowed only if it also lists digitalSignature */ if (!(L->ku & 0x80)) return TLSV_BAD_USE; }
    if (!name_ok(L, hostname)) return TLSV_BAD_NAME;
    if (L->key.type == KEY_NONE) return TLSV_UNSUPPORTED;
    leaf->type = L->key.type;
    leaf->n = L->key.n.p; leaf->nlen = L->key.n.len; leaf->e = L->key.e.p; leaf->elen = L->key.e.len;
    leaf->point = L->key.point.p; leaf->plen = L->key.point.len;
    int cur = 0, below = 0; unsigned used = 1;
    int firstbad = 0;
    for (int depth = 0; depth < MAXC + 1; depth++) {
        // 0. a helper certificate the server sent whose PUBLIC KEY is a trusted authority's key ends the chain right here. A trust anchor
        //    is a key; the name is only a label. This is how "cross-signed" roots work: the real USERTrust / COMODO roots are also published
        //    signed by an older root (AAA Certificate Services) and servers send that copy: same key, different issuer. (That helper was
        //    already checked as a CA, in its dates and for the signature below it when the chain moved up to it.)
        if (cur > 0) {
            for (int r = 0; r < nroots(); r++) {
                Der spki = { g_roots[r].spki, g_roots[r].spki_len }, content; int t;
                if (!der_read(&spki, &t, &content) || t != 0x30) continue;
                PubKey k; if (!parse_spki(content, &k)) continue;
                if (k.type == cs[cur].key.type && k.type != KEY_NONE && der_eq(k.n, cs[cur].key.n) && der_eq(k.e, cs[cur].key.e) && der_eq(k.point, cs[cur].key.point)) return TLSV_OK;
            }
        }
        // 1. is the issuer one of the trusted authorities?
        for (int r = 0; r < nroots(); r++) {
            Der subj = { g_roots[r].subject, g_roots[r].subject_len };
            if (!der_eq(subj, cs[cur].issuer)) continue;
            Der spki = { g_roots[r].spki, g_roots[r].spki_len }, content; int t;
            if (!der_read(&spki, &t, &content) || t != 0x30) continue;
            PubKey k; if (!parse_spki(content, &k)) continue;
            int rc = verify_cert_sig(&cs[cur], &k);
            if (rc == 0) return TLSV_OK;
            if (!firstbad) firstbad = rc;
        }
        // 2. otherwise look for the issuer among the helper certificates the server sent
        bool moved = false;
        for (int j = 1; j < count && !moved; j++) {
            if ((used >> j) & 1) continue;
            if (!der_eq(cs[j].subject, cs[cur].issuer)) continue;
            if (!ca_ok(&cs[j])) { if (!firstbad) firstbad = TLSV_NOT_CA; continue; }
            if (cs[j].has_pathlen && cs[j].pathlen < below) { if (!firstbad) firstbad = TLSV_NOT_CA; continue; }
            if (!dates_ok(&cs[j], now)) { if (!firstbad) firstbad = TLSV_EXPIRED; continue; }
            if (cs[j].key.type == KEY_NONE) { if (!firstbad) firstbad = TLSV_UNSUPPORTED; continue; }
            int rc = verify_cert_sig(&cs[cur], &cs[j].key);
            if (rc) { if (!firstbad) firstbad = rc; continue; }
            used |= 1u << j; cur = j; below++; moved = true;
        }
        if (!moved) { if (!firstbad) note_chain(cs, count); return firstbad ? firstbad : TLSV_NO_ISSUER; }
    }
    return TLSV_NO_ISSUER;
}

int tls_verify_with_leaf(const TlsLeafKey* k, int scheme, const unsigned char* msg, int msglen, const unsigned char* sig, int siglen) {
    int hashalg = (scheme == 0x0805 || scheme == 0x0503) ? TLS_SHA384 : TLS_SHA256;
    uint8_t dg[48]; tls_hash_once(hashalg, dg, msg, msglen);
    if (scheme == 0x0804 || scheme == 0x0805) {
        if (k->type != KEY_RSA) return -1;
        return tls_rsa_pss_verify(k->n, k->nlen, k->e, k->elen, hashalg, dg, sig, siglen);
    }
    if ((scheme == 0x0403 && k->type == KEY_P256) || (scheme == 0x0503 && k->type == KEY_P384)) {
        Der r, s, d = { sig, siglen };
        if (ec_sig_parse(d, &r, &s)) return -2;
        return tls_ecdsa_verify(k->type == KEY_P384 ? 384 : 256, k->point, k->plen, dg, tls_hash_len(hashalg), r.p, r.len, s.p, s.len);
    }
    return -3;
}
