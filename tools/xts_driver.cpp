// test driver for gfx_xts.cpp: lines "E key32hex unit sector512hex" / "D ..." -> result hex; "B" = speed test
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "gfx_xts.h"
static int hv(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
static void unhex(const char* s, uint8_t* o, int n) { for (int i = 0; i < n; i++) o[i] = (uint8_t)(hv(s[2 * i]) * 16 + hv(s[2 * i + 1])); }
int main() {
    static char line[4096]; static Xts x;
    while (fgets(line, sizeof line, stdin)) {
        if (line[0] == 'B') {
            uint8_t k[32], d[512]; for (int i = 0; i < 32; i++) k[i] = (uint8_t)(i * 7 + 1); for (int i = 0; i < 512; i++) d[i] = (uint8_t)i;
            xts_init(&x, k); clock_t t0 = clock();
            for (int i = 0; i < 2000; i++) xts_encrypt_sector(&x, i, d, d);
            double s = (double)(clock() - t0) / CLOCKS_PER_SEC; printf("%.0f sectors/s (%.2f MB/s)\n", 2000 / s, 2000 / s / 2048); continue;
        }
        char op; char kh[80]; unsigned long long unit; static char dh[1100];
        if (sscanf(line, "%c %64s %llu %1030s", &op, kh, &unit, dh) != 4) continue;
        uint8_t k[32], d[512]; unhex(kh, k, 32); unhex(dh, d, 512);
        xts_init(&x, k);
        if (op == 'E') xts_encrypt_sector(&x, unit, d, d); else xts_decrypt_sector(&x, unit, d, d);
        for (int i = 0; i < 512; i++) printf("%02x", d[i]); printf("\n");
    }
}
