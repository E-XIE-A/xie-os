// gfx_tls_x509.h - reading X.509 certificates and checking a server's certificate chain. See gfx_tls.h.
#ifndef GFX_TLS_X509_H
#define GFX_TLS_X509_H
#include "gfx_tls.h"
#ifdef __cplusplus
extern "C" {
#endif

struct TlsRoot { const unsigned char* subject; int subject_len; const unsigned char* spki; int spki_len; };
extern const TlsRoot tls_roots[];       // gfx_tls_roots.cpp (generated)
extern const int tls_nroots;

// Result codes of tls_verify_chain. 0 = the chain is good and the name matches.
#define TLSV_OK            0
#define TLSV_BAD_CERT     -1     // could not read a certificate
const char* tls_last_issuer();   // after TLSV_NO_ISSUER: name of the authority that issued the top certificate (for the error page)
#define TLSV_NO_ISSUER    -2     // chain does not lead to a CA that XIE trusts
#define TLSV_BAD_SIG      -3     // a signature in the chain is wrong
#define TLSV_EXPIRED      -4     // a certificate is expired or not valid yet (also happens when the PC clock is wrong!)
#define TLSV_BAD_NAME     -5     // the certificate is not for this web site name
#define TLSV_NOT_CA       -6     // an "intermediate" certificate is not allowed to sign certificates
#define TLSV_BAD_USE      -7     // the certificate may not be used for web servers
#define TLSV_UNSUPPORTED  -8     // uses an algorithm XIE does not know
#define TLSV_TOO_LONG     -9

// A certificate list as sent by the server: certs[0] is the server's certificate, the rest are helpers (intermediates).
// now = date and time as a number YYYYMMDDhhmmss (UTC). Fills *leaf_key_* with the leaf's public key for the CertificateVerify check.
struct TlsLeafKey {
    int type;                           // 1 = RSA, 2 = EC P-256, 3 = EC P-384
    const unsigned char* n; int nlen;   // RSA modulus, exponent
    const unsigned char* e; int elen;
    const unsigned char* point; int plen;   // EC: 04 || X || Y
};
int tls_verify_chain(const unsigned char* const* certs, const int* lens, int count, const char* hostname,
                     unsigned long long now, TlsLeafKey* leaf);
// verifies a signature made with a key of the form found in a certificate (used for TLS CertificateVerify)
// sigscheme: 0x0401 rsa_pkcs1_sha256, 0x0501 .._sha384, 0x0804 rsa_pss_rsae_sha256, 0x0805 .._sha384, 0x0403 ecdsa_secp256r1_sha256, 0x0503 ecdsa_secp384r1_sha384
int tls_verify_with_leaf(const TlsLeafKey* k, int sigscheme, const unsigned char* msg, int msglen, const unsigned char* sig, int siglen);
int tls_hostname_match(const char* pattern, int plen, const char* host);   // exposed for tests: 1 = match

#ifdef __cplusplus
}
#endif
#endif
