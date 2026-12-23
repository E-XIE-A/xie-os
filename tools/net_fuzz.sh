#!/bin/bash
# Fuzzes and attack-tests XIE's network stack (gfx_net.cpp) on a normal PC (needs g++ with AddressSanitizer).
# Usage:  bash tools/net_fuzz.sh [packets] [seed]      (default 2,000,000 packets)
# What it does: 1) builds gfx_net.cpp into a PC program with a fake network card, 2) runs the behaviour tests ("props": forged resets,
# wrong DNS answers, unasked DHCP ... must all be refused), 3) throws random and mutated hostile packets at it under ASan + UBSan.
set -e
cd "$(dirname "$0")/.."
W=$(mktemp -d)
cp gfx_net.cpp gfx_net.h "$W/"
sed -i '/^extern "C" void\* mem\(cpy\|set\|move\)/d' "$W/gfx_net.cpp"      # the PC's own memcpy is used instead of the kernel's
cp tools/net_fuzz.cpp "$W/fz.cpp"
g++ -std=gnu++17 -g -O1 -I. -I"$W" -fsanitize=address,undefined -fno-sanitize-recover=undefined -w "$W/fz.cpp" -o "$W/fz"
"$W/fz" props
"$W/fz" "${1:-2000000}" "${2:-1}"
rm -rf "$W"
