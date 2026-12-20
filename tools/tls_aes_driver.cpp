// Test driver for gfx_tls_aes.cpp. stdin: "S key nonce aad plain" or "O key nonce aad ct tag" (hex, "-" = empty). Prints hex.
#include "gfx_tls_aes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
static std::vector<uint8_t> unhex(const char* s) { std::vector<uint8_t> v; if (!strcmp(s, "-")) return v; for (size_t i = 0; s[i] && s[i+1]; i += 2) { char b[3] = { s[i], s[i+1], 0 }; v.push_back((uint8_t)strtoul(b, 0, 16)); } return v; }
static void hex(const uint8_t* d, size_t n) { if (!n) printf("-"); for (size_t i = 0; i < n; i++) printf("%02x", d[i]); }
int main() {
    char op[4], a[200000], b[100], c[100], d[100000], e[200000];
    char f[100];
    while (scanf("%3s %199999s %99s %99999s %199999s", op, a, c, d, e) == 5) {
        auto key = unhex(a), nonce = unhex(c), aad = unhex(d), body = unhex(e);
        AesGcm g; aesgcm_init(&g, key.data());
        std::vector<uint8_t> out(body.size() + 1);
        if (op[0] == 'S') {
            uint8_t tag[16]; aesgcm_seal(&g, nonce.data(), aad.data(), (int)aad.size(), body.data(), (int)body.size(), out.data(), tag);
            hex(out.data(), body.size()); printf(" "); hex(tag, 16); printf("\n");
        } else {
            if (scanf("%99s", f) != 1) return 2;
            auto tag = unhex(f);
            int r = aesgcm_open(&g, nonce.data(), aad.data(), (int)aad.size(), body.data(), (int)body.size(), tag.data(), out.data());
            if (r) printf("BAD\n"); else { hex(out.data(), body.size()); printf("\n"); }
        }
        fflush(stdout);
    }
    return 0;
}
