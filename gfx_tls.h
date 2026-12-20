// gfx_tls.h - the building blocks of XIE's HTTPS (TLS 1.3) support.
//
// gfx_tls_prim.cpp : hashes (SHA-256/384), HMAC, HKDF, big numbers, RSA and ECDSA signature CHECKING
// gfx_tls_x509.cpp : reading certificates and checking the chain against the built-in root list
// gfx_tls.cpp      : the TLS 1.3 handshake and the encrypted record layer
//
// Everything here only VERIFIES other people's signatures (public keys only), so no secret keys are handled by the big-number
// code and it does not need to be constant time. Secrets (X25519, ChaCha20-Poly1305) use the Monocypher code in gfx_crypto.
#ifndef GFX_TLS_H
#define GFX_TLS_H
#include "gfx_crypto.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- hashes ----
#define TLS_SHA256 1
#define TLS_SHA384 2
struct TlsHash {
    int alg;                    // TLS_SHA256 or TLS_SHA384
    unsigned int len;           // bytes in the result: 32 or 48
    unsigned int block;         // block size: 64 or 128
    uint64_t total;             // bytes fed so far
    unsigned int fill;          // bytes waiting in buf
    uint8_t buf[128];
    uint64_t h[8];              // SHA-256 uses the low 32 bits of each entry
};
void tls_hash_init(TlsHash* c, int alg);
void tls_hash_update(TlsHash* c, const void* data, size_t n);
void tls_hash_final(TlsHash* c, uint8_t* out);            // out gets c->len bytes; c may NOT be used afterwards
void tls_hash_copy_final(const TlsHash* c, uint8_t* out); // result so far, c stays usable (for the handshake transcript)
void tls_hash_once(int alg, uint8_t* out, const void* data, size_t n);
unsigned int tls_hash_len(int alg);

// ---- HMAC and HKDF (RFC 2104, RFC 5869) ----
void tls_hmac(int alg, uint8_t* out, const void* key, size_t klen, const void* data, size_t dlen);
void tls_hkdf_extract(int alg, uint8_t* prk, const void* salt, size_t slen, const void* ikm, size_t ilen);
void tls_hkdf_expand(int alg, uint8_t* okm, size_t olen, const uint8_t* prk, const void* info, size_t ilen);
// TLS 1.3 "HKDF-Expand-Label" (RFC 8446 7.1) and "Derive-Secret"
void tls_expand_label(int alg, uint8_t* out, size_t olen, const uint8_t* secret, const char* label, const void* ctx, size_t clen);

// ---- signature checking. All return 0 = signature is GOOD, anything else = bad ----
// RSA: n and e are big-endian byte strings (as found in the certificate). "digest" is the hash of the signed message.
int tls_rsa_pkcs1_verify(const uint8_t* n, int nlen, const uint8_t* e, int elen, int hashalg,
                         const uint8_t* digest, const uint8_t* sig, int siglen);
int tls_rsa_pss_verify(const uint8_t* n, int nlen, const uint8_t* e, int elen, int hashalg,
                       const uint8_t* digest, const uint8_t* sig, int siglen);
// ECDSA: curve 256 or 384. pub = 04 || X || Y. r and s are big-endian integers (DER already taken apart).
int tls_ecdsa_verify(int curve, const uint8_t* pub, int publen, const uint8_t* digest, int dlen,
                     const uint8_t* r, int rlen, const uint8_t* s, int slen);


// ================================================================================================================
// The TLS 1.3 client connection (gfx_tls.cpp)
// ================================================================================================================
// The connection does not know about the network card: you give it two small functions (TlsIO). In XIE they call tcp_read/tcp_write;
// the test programs on the host use ordinary sockets.
struct TlsIO {
    int (*send)(void* ctx, const uint8_t* data, int len);   // bytes accepted (0 = try again later), negative = connection broken
    int (*recv)(void* ctx, uint8_t* buf, int max);          // bytes read, 0 = nothing yet, negative = closed / broken
    unsigned int (*ticks)(void* ctx);                       // a clock in hundredths of a second
    void* ctx;
};
struct TlsConn;
// error codes (negative)
#define TLSE_IO          -101    // the connection broke
#define TLSE_TIMEOUT     -102
#define TLSE_PROTO       -103    // the server sent something that makes no sense
#define TLSE_ALERT       -104    // the server sent an alert (tls_alert_code tells which)
#define TLSE_UNSUPPORTED -105    // the server wants something XIE does not do (older TLS versions, other ciphers ...)
#define TLSE_CERT        -110    // the certificate is not acceptable (tls_cert_code tells why: TLSV_*)
#define TLSE_SIG         -111    // the server could not prove it owns the certificate
#define TLSE_FINISHED    -112    // the handshake was tampered with
#define TLSE_CRYPTO      -113    // a record failed its integrity check
#define TLSE_MEM         -114
TlsConn* tls_new(const TlsIO* io);
void tls_free(TlsConn* c);                                   // also wipes all keys
// Runs the handshake. now = date/time as YYYYMMDDhhmmss (UTC). Returns 0 or a TLSE_ code.
int tls_connect(TlsConn* c, const char* hostname, unsigned long long now, int timeout_hundredths);
int tls_write(TlsConn* c, const void* data, int len, int timeout_hundredths);       // sends everything (0) or fails (TLSE_*)
int tls_read(TlsConn* c, void* buf, int max);               // >0 bytes, 0 = nothing yet, -1 = server said close_notify (complete), -2 = the TCP stream just ended (maybe cut short!), other negative = error
void tls_close_notify(TlsConn* c);                          // politely says goodbye
int tls_cert_code(const TlsConn* c);                        // TLSV_* of the last failed certificate check
int tls_alert_code(const TlsConn* c);
const char* tls_error_text(int code, int cert_code);        // a sentence for the user

#ifdef __cplusplus
}
#endif
#endif
