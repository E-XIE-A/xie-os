#!/usr/bin/env python3
"""Tests gfx_tls_prim.cpp against OpenSSL / Python's hashlib+cryptography.  Run:  python3 tools/tls_prim_test.py  (from the XIE folder)"""
import hashlib, hmac, os, subprocess, sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, ec, padding, utils
from cryptography.hazmat.primitives.kdf.hkdf import HKDFExpand, HKDF
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(here)
exe = '/tmp/prim_driver'
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root, os.path.join(here, 'tls_prim_driver.cpp'), os.path.join(root, 'gfx_tls_prim.cpp'), '-o', exe])
p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
def ask(*a):
    p.stdin.write(' '.join(a) + '\n'); p.stdin.flush(); return p.stdout.readline().strip()
H = lambda b: b.hex() if b else '-'
fails = 0
def check(name, ok):
    global fails
    if not ok: fails += 1; print('FAIL', name)
algs = {1: (hashlib.sha256, hashes.SHA256()), 2: (hashlib.sha384, hashes.SHA384())}
for alg, (hf, hc) in algs.items():
    for ln in [0, 1, 3, 55, 56, 63, 64, 65, 111, 112, 119, 120, 127, 128, 129, 200, 1000, 5000]:
        d = os.urandom(ln); check(f'hash{alg}/{ln}', ask('hash', str(alg), H(d)) == hf(d).hexdigest())
    for kl in [0, 5, 32, 64, 65, 128, 129, 300]:
        k = os.urandom(kl); d = os.urandom(77)
        check(f'hmac{alg}/{kl}', ask('hmac', str(alg), H(k), H(d)) == hmac.new(k, d, hf).hexdigest())
    for ol in [16, 32, 48, 100]:
        salt, ikm, info = os.urandom(20), os.urandom(32), os.urandom(13)
        want = HKDF(hc, ol, salt, info).derive(ikm).hex()
        check(f'hkdf{alg}/{ol}', ask('hkdf', str(alg), H(salt), H(ikm), H(info), str(ol)) == want)
    sec = os.urandom(hc.digest_size); ctx = os.urandom(hc.digest_size)
    for lab, ol in [('key', 16), ('iv', 12), ('derived', hc.digest_size)]:
        info = (ol).to_bytes(2, 'big') + bytes([6 + len(lab)]) + b'tls13 ' + lab.encode() + bytes([len(ctx)]) + ctx
        want = HKDFExpand(hc, ol, info).derive(sec).hex()
        check(f'label{alg}/{lab}', ask('label', str(alg), H(sec), lab, H(ctx), str(ol)) == want)
# RSA
for bits in [1024, 2048, 3072, 4096]:
    key = rsa.generate_private_key(65537, bits); pn = key.public_key().public_numbers()
    nb = pn.n.to_bytes(bits // 8, 'big'); eb = pn.e.to_bytes(3, 'big')
    for alg, (hf, hc) in algs.items():
        if bits == 1024 and alg == 2: continue
        msg = os.urandom(50); dg = hf(msg).digest()
        s1 = key.sign(msg, padding.PKCS1v15(), hc); s2 = key.sign(msg, padding.PSS(padding.MGF1(hc), hc.digest_size), hc)
        check(f'rsa1/{bits}/{alg}', ask('rsa1', H(nb), H(eb), str(alg), H(dg), H(s1)) == '0')
        check(f'rsapss/{bits}/{alg}', ask('rsapss', H(nb), H(eb), str(alg), H(dg), H(s2)) == '0')
        bad = bytearray(s1); bad[-1] ^= 1; check(f'rsa1-bad/{bits}/{alg}', ask('rsa1', H(nb), H(eb), str(alg), H(dg), H(bytes(bad))) != '0')
        bad = bytearray(s2); bad[5] ^= 4; check(f'rsapss-bad/{bits}/{alg}', ask('rsapss', H(nb), H(eb), str(alg), H(dg), H(bytes(bad))) != '0')
        wrong = hf(b'other').digest(); check(f'rsa1-wrongmsg/{bits}/{alg}', ask('rsa1', H(nb), H(eb), str(alg), H(wrong), H(s1)) != '0')
        check(f'rsapss-wrongmsg/{bits}/{alg}', ask('rsapss', H(nb), H(eb), str(alg), H(wrong), H(s2)) != '0')
        check(f'rsa1-vs-pss/{bits}/{alg}', ask('rsapss', H(nb), H(eb), str(alg), H(dg), H(s1)) != '0')
# ECDSA
for cname, curve, cbits in [('p256', ec.SECP256R1(), 256), ('p384', ec.SECP384R1(), 384)]:
    for i in range(12):
        key = ec.generate_private_key(curve); pub = key.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        for alg, (hf, hc) in algs.items():
            msg = os.urandom(40); dg = hf(msg).digest()
            sig = key.sign(msg, ec.ECDSA(hc)); r, s = utils.decode_dss_signature(sig); cb = cbits // 8
            rb, sb = r.to_bytes(cb, 'big'), s.to_bytes(cb, 'big')
            check(f'ecdsa/{cname}/{alg}/{i}', ask('ecdsa', str(cbits), H(pub), H(dg), H(rb), H(sb)) == '0')
            if i < 3:
                bad = bytearray(sb); bad[10] ^= 1; check(f'ecdsa-bad/{cname}/{alg}', ask('ecdsa', str(cbits), H(pub), H(dg), H(rb), H(bytes(bad))) != '0')
                check(f'ecdsa-wrongmsg/{cname}/{alg}', ask('ecdsa', str(cbits), H(pub), H(hf(b'x').digest()), H(rb), H(sb)) != '0')
                bp = bytearray(pub); bp[5] ^= 1; check(f'ecdsa-offcurve/{cname}/{alg}', ask('ecdsa', str(cbits), H(bytes(bp)), H(dg), H(rb), H(sb)) != '0')
                check(f'ecdsa-zero/{cname}/{alg}', ask('ecdsa', str(cbits), H(pub), H(dg), H(bytes(cb)), H(sb)) != '0')
p.stdin.close(); p.wait()
print('FAILURES:', fails, ' (exit code of driver %d)' % p.returncode)
sys.exit(1 if fails or p.returncode else 0)
