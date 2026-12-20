#!/usr/bin/env python3
"""Tests XIE's AES-128-GCM (gfx_tls_aes.cpp) against OpenSSL (python 'cryptography'). Run: python3 tools/tls_aes_test.py"""
import os, random, subprocess, sys
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root, os.path.join(here, 'tls_aes_driver.cpp'), os.path.join(root, 'gfx_tls_aes.cpp'), '-o', '/tmp/tls_aes'])
fails = 0; n = 0
def H(b): return b.hex() if b else '-'
def run(lines):
    r = subprocess.run(['/tmp/tls_aes'], input='\n'.join(lines) + '\n', capture_output=True, text=True)
    if r.returncode: print('driver crashed', r.stderr[:500]); sys.exit(1)
    return r.stdout.strip().split('\n')
rnd = random.Random(7)
# NIST GCM test case 4 (K=feffe9928665731c6d6a8f9467308308)
k = bytes.fromhex('feffe9928665731c6d6a8f9467308308'); iv = bytes.fromhex('cafebabefacedbaddecaf888')
pt = bytes.fromhex('d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39')
aad = bytes.fromhex('feedfacedeadbeeffeedfacedeadbeefabaddad2')
exp = AESGCM(k).encrypt(iv, pt, aad)
assert exp[-16:].hex() == '5bc94fbc3221a5db94fae95ae7121a47'   # the published tag
got = run(['S %s %s %s %s' % (k.hex(), iv.hex(), aad.hex(), pt.hex())])[0].split()
n += 1
if bytes.fromhex(got[0]) + bytes.fromhex(got[1]) != exp: fails += 1; print('FAIL nist case 4')
cases = []
lens = list(range(0, 70)) + [127, 128, 129, 255, 256, 257, 1000, 4095, 16384, 16640]
for L in lens:
    for al in (0, 5, 13, 16, 33):
        key = rnd.randbytes(16); nonce = rnd.randbytes(12); a = rnd.randbytes(al); p = rnd.randbytes(L)
        cases.append((key, nonce, a, p))
lines = ['S %s %s %s %s' % (c[0].hex(), c[1].hex(), H(c[2]), H(c[3])) for c in cases]
res = run(lines)
for c, r in zip(cases, res):
    n += 1
    e = AESGCM(c[0]).encrypt(c[1], c[3], c[2] or None)
    ct, tag = e[:-16], e[-16:]
    parts = r.split()
    gct = bytes.fromhex(parts[0]) if parts[0] != '-' else b''
    if gct != ct or bytes.fromhex(parts[1]) != tag: fails += 1; print('FAIL seal len', len(c[3]), 'aad', len(c[2]))
# open: good, then every kind of damage must be refused
lines = []; want = []
for c in cases[::7]:
    e = AESGCM(c[0]).encrypt(c[1], c[3], c[2] or None); ct, tag = e[:-16], e[-16:]
    lines.append('O %s %s %s %s %s' % (c[0].hex(), c[1].hex(), H(c[2]), H(ct), tag.hex())); want.append(c[3])
    bad = bytearray(tag); bad[rnd.randrange(16)] ^= 1 << rnd.randrange(8)
    lines.append('O %s %s %s %s %s' % (c[0].hex(), c[1].hex(), H(c[2]), H(ct), bytes(bad).hex())); want.append(None)
    if ct:
        b2 = bytearray(ct); b2[rnd.randrange(len(ct))] ^= 1 << rnd.randrange(8)
        lines.append('O %s %s %s %s %s' % (c[0].hex(), c[1].hex(), H(c[2]), H(bytes(b2)), tag.hex())); want.append(None)
    if c[2]:
        a2 = bytearray(c[2]); a2[rnd.randrange(len(a2))] ^= 1
        lines.append('O %s %s %s %s %s' % (c[0].hex(), c[1].hex(), H(bytes(a2)), H(ct), tag.hex())); want.append(None)
    n2 = bytearray(c[1]); n2[0] ^= 1
    lines.append('O %s %s %s %s %s' % (c[0].hex(), c[1].hex() if False else bytes(n2).hex(), H(c[2]), H(ct), tag.hex())); want.append(None)
res = run(lines)
for w, r in zip(want, res):
    n += 1
    if w is None:
        if r != 'BAD': fails += 1; print('FAIL: damaged record accepted')
    else:
        if r == 'BAD' or (bytes.fromhex(r) if r != '-' else b'') != w: fails += 1; print('FAIL open good record')
print('aes-gcm checks: %d, failures: %d' % (n, fails)); sys.exit(1 if fails else 0)
