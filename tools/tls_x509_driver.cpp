// Host-side test driver for gfx_tls_x509.cpp (run by tools/tls_x509_test.py).
#include "gfx_tls_x509.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
extern "C" int crypto_equal(const void* a, const void* b, size_t n) { return memcmp(a, b, n) == 0; }
extern "C" void crypto_secure_wipe(void* p, size_t n) { memset(p, 0, n); }
extern "C" void tls_set_roots(const TlsRoot* r, int n);
const TlsRoot tls_roots[1] = {{0, 0, 0, 0}}; const int tls_nroots = 0;
static std::vector<uint8_t> unhex(const std::string& h) { std::vector<uint8_t> v; for (size_t i = 0; i + 1 < h.size(); i += 2) v.push_back((uint8_t)strtol(h.substr(i, 2).c_str(), 0, 16)); return v; }
int main() {
    static char line[1 << 20];
    std::vector<std::vector<uint8_t>> keep; std::vector<TlsRoot> roots; TlsLeafKey leaf; memset(&leaf, 0, sizeof(leaf));
    std::vector<std::vector<uint8_t>> certs;
    while (fgets(line, sizeof(line), stdin)) {
        std::vector<std::string> t; char* s = strtok(line, " \n"); while (s) { t.push_back(s); s = strtok(0, " \n"); }
        if (t.empty()) continue;
        if (t[0] == "root") { keep.push_back(unhex(t[1])); keep.push_back(unhex(t[2])); TlsRoot r = { keep[keep.size()-2].data(), (int)keep[keep.size()-2].size(), keep.back().data(), (int)keep.back().size() }; roots.push_back(r); tls_set_roots(roots.data(), (int)roots.size()); printf("ok\n"); }
        else if (t[0] == "noroots") { roots.clear(); tls_set_roots(roots.data(), 0); printf("ok\n"); }
        else if (t[0] == "chain") {
            unsigned long long now = strtoull(t[1].c_str(), 0, 10); certs.clear();
            std::vector<const unsigned char*> cp; std::vector<int> cl;
            for (size_t i = 3; i < t.size(); i++) certs.push_back(unhex(t[i]));
            for (auto& c : certs) { cp.push_back(c.data()); cl.push_back((int)c.size()); }
            printf("%d\n", tls_verify_chain(cp.data(), cl.data(), (int)cp.size(), t[2].c_str(), now, &leaf));
        }
        else if (t[0] == "lsig") { auto m = unhex(t[2]), sg = unhex(t[3]); printf("%d\n", tls_verify_with_leaf(&leaf, (int)strtol(t[1].c_str(), 0, 16), m.data(), (int)m.size(), sg.data(), (int)sg.size())); }
        else if (t[0] == "host") { printf("%d\n", tls_hostname_match(t[1].c_str(), (int)t[1].size(), t[2].c_str())); }
        fflush(stdout);
    }
}
