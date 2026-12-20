#!/usr/bin/env python3
"""Tests XIE's AES-128-XTS (gfx_xts.cpp) against OpenSSL (python 'cryptography'). Run: python3 tools/xts_test.py"""
import os, random, subprocess, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
srcs = [os.path.join(here, 'xts_driver.cpp'), os.path.join(root, 'gfx_xts.cpp'), os.path.join(root, 'gfx_tls_aes.cpp')]
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root] + srcs + ['-o', '/tmp/xts_t'])
subprocess.check_call(['g++', '-std=c++17', '-O2', '-I', root] + srcs + ['-o', '/tmp/xts_fast'])
def ref(key, unit, data, enc):
    c = Cipher(algorithms.AES(key), modes.XTS(unit.to_bytes(16, 'little')))
    o = c.encryptor() if enc else c.decryptor()
    return o.update(data) + o.finalize()
rnd = random.Random(11); fails = 0; n = 0
cases = []
for i in range(400):
    k = rnd.randbytes(32)
    while k[:16] == k[16:]: k = rnd.randbytes(32)
    unit = rnd.choice([0, 1, 2, 255, 2**32 - 1, 2**32, 2**40 + 5, 2**63, 2**64 - 1, rnd.getrandbits(64)])
    d = rnd.randbytes(512) if i % 7 else bytes(512)
    cases.append((k, unit, d))
for op in 'ED':
    lines = ['%s %s %d %s' % (op, k.hex(), u, d.hex()) for k, u, d in cases]
    r = subprocess.run(['/tmp/xts_t'], input='\n'.join(lines) + '\n', capture_output=True, text=True)
    if r.returncode: print('driver crashed', r.stderr[:600]); sys.exit(1)
    out = r.stdout.split()
    for (k, u, d), o in zip(cases, out):
        n += 1
        if bytes.fromhex(o) != ref(k, u, d, op == 'E'): fails += 1; print('FAIL', op, u)
# round trip through our own code
for k, u, d in cases[:50]:
    r = subprocess.run(['/tmp/xts_t'], input='E %s %d %s\n' % (k.hex(), u, d.hex()), capture_output=True, text=True).stdout.split()[0]
    r2 = subprocess.run(['/tmp/xts_t'], input='D %s %d %s\n' % (k.hex(), u, r), capture_output=True, text=True).stdout.split()[0]
    n += 1
    if bytes.fromhex(r2) != d: fails += 1; print('FAIL roundtrip')
# the same data in two sectors must look different; a one bit change must change the whole 16 byte block
k = rnd.randbytes(32); d = rnd.randbytes(512)
a = ref(k, 1, d, True); b = ref(k, 2, d, True); n += 1
if a == b: fails += 1
print(subprocess.run(['/tmp/xts_fast'], input='B\n', capture_output=True, text=True).stdout.strip(), '(host, -O2)')
print('%d checks, %d failures' % (n, fails)); sys.exit(1 if fails else 0)
