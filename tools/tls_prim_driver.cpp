// Host-side test driver for gfx_tls_prim.cpp (run by tools/tls_prim_test.py). Reads one command per line, prints the result.
#include "gfx_tls.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
extern "C" int crypto_equal(const void* a, const void* b, size_t n) { return memcmp(a, b, n) == 0; }
extern "C" void crypto_secure_wipe(void* p, size_t n) { memset(p, 0, n); }
static std::vector<uint8_t> unhex(const std::string& h) { std::vector<uint8_t> v; for (size_t i = 0; i + 1 < h.size(); i += 2) v.push_back((uint8_t)strtol(h.substr(i, 2).c_str(), 0, 16)); return v; }
static void prhex(const uint8_t* p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); printf("\n"); }
int main() {
    char line[1 << 16];
    while (fgets(line, sizeof(line), stdin)) {
        std::vector<std::string> t; char* s = strtok(line, " \n");
        while (s) { t.push_back(s); s = strtok(0, " \n"); }
        if (t.empty()) continue;
        auto A = [&](int i) { return i < (int)t.size() && t[i] != "-" ? unhex(t[i]) : std::vector<uint8_t>(); };
        if (t[0] == "hash") { auto d = A(2); uint8_t o[48]; tls_hash_once(atoi(t[1].c_str()), o, d.data(), d.size()); prhex(o, tls_hash_len(atoi(t[1].c_str()))); }
        else if (t[0] == "hmac") { auto k = A(2), d = A(3); uint8_t o[48]; tls_hmac(atoi(t[1].c_str()), o, k.data(), k.size(), d.data(), d.size()); prhex(o, tls_hash_len(atoi(t[1].c_str()))); }
        else if (t[0] == "hkdf") { int alg = atoi(t[1].c_str()); auto salt = A(2), ikm = A(3), info = A(4); int olen = atoi(t[5].c_str());
            uint8_t prk[48], okm[512]; tls_hkdf_extract(alg, prk, salt.data(), salt.size(), ikm.data(), ikm.size()); tls_hkdf_expand(alg, okm, olen, prk, info.data(), info.size()); prhex(okm, olen); }
        else if (t[0] == "label") { int alg = atoi(t[1].c_str()); auto sec = A(2), ctx = A(4); int olen = atoi(t[5].c_str()); uint8_t o[256];
            tls_expand_label(alg, o, olen, sec.data(), t[3].c_str(), ctx.data(), ctx.size()); prhex(o, olen); }
        else if (t[0] == "rsa1" || t[0] == "rsapss") { auto n = A(1), e = A(2), d = A(4), sg = A(5); int alg = atoi(t[3].c_str());
            int rc = t[0] == "rsa1" ? tls_rsa_pkcs1_verify(n.data(), n.size(), e.data(), e.size(), alg, d.data(), sg.data(), sg.size())
                                    : tls_rsa_pss_verify(n.data(), n.size(), e.data(), e.size(), alg, d.data(), sg.data(), sg.size());
            printf("%d\n", rc); }
        else if (t[0] == "ecdsa") { auto pub = A(2), d = A(3), r = A(4), sg = A(5);
            printf("%d\n", tls_ecdsa_verify(atoi(t[1].c_str()), pub.data(), pub.size(), d.data(), d.size(), r.data(), r.size(), sg.data(), sg.size())); }
        fflush(stdout);
    }
}
