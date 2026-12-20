#!/usr/bin/env python3
"""Cipher suite tests for XIE's TLS client against real `openssl s_server` processes that allow ONE suite only.
Run: python3 tools/tls_suite_test.py   (after tools/tls_client_test.py has built /tmp/tls_client)"""
import datetime, os, subprocess, sys, tempfile, time
from cryptography import x509
from cryptography.x509.oid import NameOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root, os.path.join(here, 'tls_client_driver.cpp'), os.path.join(root, 'gfx_tls.cpp'),
                       os.path.join(root, 'gfx_tls_x509.cpp'), os.path.join(root, 'gfx_tls_prim.cpp'), os.path.join(root, 'gfx_tls_aes.cpp'), os.path.join(root, 'gfx_monocypher.cpp'), '-o', '/tmp/tls_client'], stderr=subprocess.DEVNULL)
tmp = tempfile.mkdtemp(); NOW = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None); NOWI = NOW.strftime('%Y%m%d%H%M%S')
def nm(cn): return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
def mk(subj, key, iss, ikey, ca=False, san=None):
    b = x509.CertificateBuilder().subject_name(nm(subj)).issuer_name(iss).public_key(key.public_key()).serial_number(x509.random_serial_number())
    b = b.not_valid_before(NOW - datetime.timedelta(days=1)).not_valid_after(NOW + datetime.timedelta(days=30)).add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True)
    if san: b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(s) for s in san]), critical=False)
    return b.sign(ikey, hashes.SHA256())
PEM = serialization.Encoding.PEM
RK = ec.generate_private_key(ec.SECP256R1()); rootc = mk('S Root', RK, nm('S Root'), RK, ca=True)
LK = ec.generate_private_key(ec.SECP256R1()); leaf = mk('site', LK, rootc.subject, RK, san=['site.test'])
cf = os.path.join(tmp, 'chain.pem'); kf = os.path.join(tmp, 'key.pem')
open(cf, 'wb').write(leaf.public_bytes(PEM)); open(kf, 'wb').write(LK.private_bytes(PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
rf = os.path.join(tmp, 'roots.txt')
open(rf, 'w').write(rootc.subject.public_bytes().hex() + ' ' + rootc.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo).hex() + '\n')
fails = 0; port = 24500
def trial(label, suites, mode, expect_ok):
    global fails, port; port += 1
    srv = subprocess.Popen(['openssl', 's_server', '-accept', str(port), '-cert', cf, '-key', kf, '-tls1_3', '-ciphersuites', suites, '-www', '-quiet'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.8)
    try:
        r = subprocess.run(['/tmp/tls_client', '127.0.0.1', str(port), 'site.test', NOWI, rf, mode], capture_output=True, text=True, timeout=60); out = r.stdout + r.stderr
    finally: srv.kill(); srv.wait()
    ok = 'HANDSHAKE_OK' in out
    if mode == 'echo': ok = ok and 'ECHO MATCH' in out
    if ok != expect_ok: fails += 1; print('FAIL', label, out[:300])
    else: print('ok  ', label)
trial('server only ChaCha20          -> page loads', 'TLS_CHACHA20_POLY1305_SHA256', 'get', True)
trial('server only AES-128-GCM       -> page loads', 'TLS_AES_128_GCM_SHA256', 'get', True)
trial('server prefers AES-256-GCM first, AES-128 allowed -> page loads', 'TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256', 'get', True)
trial('server only AES-256-GCM       -> refused', 'TLS_AES_256_GCM_SHA384', 'get', False)
trial('AES-128-GCM, big page (100 KB through many records)', 'TLS_AES_128_GCM_SHA256', 'get', True)
print('suite failures:', fails); sys.exit(1 if fails else 0)
