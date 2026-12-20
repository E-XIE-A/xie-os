#!/usr/bin/env python3
"""Tests XIE's TLS 1.3 client (gfx_tls.cpp) against a real OpenSSL server (Python's ssl module). Run: python3 tools/tls_client_test.py"""
import datetime, os, socket, ssl, subprocess, sys, tempfile, threading, time
from cryptography import x509
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, ec
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root, os.path.join(here, 'tls_client_driver.cpp'), os.path.join(root, 'gfx_tls.cpp'),
                       os.path.join(root, 'gfx_tls_x509.cpp'), os.path.join(root, 'gfx_tls_prim.cpp'), os.path.join(root, 'gfx_tls_aes.cpp'), os.path.join(root, 'gfx_monocypher.cpp'), '-o', '/tmp/tls_client'], stderr=subprocess.DEVNULL)
tmp = tempfile.mkdtemp()
NOW = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None); NOWI = NOW.strftime('%Y%m%d%H%M%S')
def name(cn): return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
def mk(subj, key, iss, ikey, ca=False, san=None, days=(-1, 30)):
    b = x509.CertificateBuilder().subject_name(name(subj)).issuer_name(iss).public_key(key.public_key()).serial_number(x509.random_serial_number())
    b = b.not_valid_before(NOW + datetime.timedelta(days=days[0])).not_valid_after(NOW + datetime.timedelta(days=days[1]))
    b = b.add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True)
    if san: b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(s) for s in san]), critical=False)
    return b.sign(ikey, hashes.SHA256())
PEM = serialization.Encoding.PEM
fails = 0
def check(n, ok, info=''):
    global fails
    if not ok: fails += 1; print('FAIL', n, info)
def serve(chain_certs, key, ctxmod=None, handler=None):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    cf = os.path.join(tmp, 'chain%d.pem' % time.time_ns()); kf = cf + '.key'
    open(cf, 'wb').write(b''.join(c.public_bytes(PEM) for c in chain_certs)); open(kf, 'wb').write(key.private_bytes(PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    ctx.load_cert_chain(cf, kf)
    if ctxmod: ctxmod(ctx)
    ls = socket.socket(); ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); ls.bind(('127.0.0.1', 0)); ls.listen(5); port = ls.getsockname()[1]
    def run():
        ls.settimeout(8)
        try:
            while True:
                s, _ = ls.accept()
                try:
                    t = ctx.wrap_socket(s, server_side=True)
                    if handler: handler(t)
                    else:
                        data = b''
                        while b'\r\n\r\n' not in data:
                            d = t.recv(4096)
                            if not d: break
                            data += d
                        t.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nhello from TLS ' + ssl.OPENSSL_VERSION.encode())
                    t.close()
                except Exception as e: s.close()
        except Exception: pass
    threading.Thread(target=run, daemon=True).start(); return port
def echo_handler(t):
    n = 0
    while n < 100000:
        d = t.recv(7000)
        if not d: break
        t.sendall(d); n += len(d)
def client(port, sni, rootcerts, now=NOWI, mode='get'):
    rf = os.path.join(tmp, 'roots%d.txt' % time.time_ns())
    with open(rf, 'w') as f:
        for r in rootcerts: f.write(r.subject.public_bytes().hex() + ' ' + r.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo).hex() + '\n')
    r = subprocess.run(['/tmp/tls_client', '127.0.0.1', str(port), sni, now, rf, mode], capture_output=True, text=True, timeout=60)
    return r.stdout + r.stderr
for kind in ['rsa', 'p256', 'p384']:
    RK = rsa.generate_private_key(65537, 2048); root_c = mk('T Root', RK, name('T Root'), RK, ca=True)
    IK = ec.generate_private_key(ec.SECP256R1()) if kind != 'rsa' else rsa.generate_private_key(65537, 2048)
    inter = mk('T Inter', IK, root_c.subject, RK, ca=True)
    LK = rsa.generate_private_key(65537, 2048) if kind == 'rsa' else ec.generate_private_key(ec.SECP256R1() if kind == 'p256' else ec.SECP384R1())
    leaf = mk('site', LK, inter.subject, IK, san=['site.test', '*.wild.test'])
    port = serve([leaf, inter], LK)
    out = client(port, 'site.test', [root_c])
    check(f'{kind}: normal fetch', 'HANDSHAKE_OK' in out and 'hello from TLS' in out, out)
    port = serve([leaf, inter], LK, handler=echo_handler)
    out = client(port, 'site.test', [root_c], mode='echo')
    check(f'{kind}: 100000 byte echo', 'ECHO MATCH 100000' in out, out)
    port = serve([leaf, inter], LK)
    check(f'{kind}: wildcard name', 'HANDSHAKE_OK' in client(port, 'x.wild.test', [root_c]))
    port = serve([leaf, inter], LK); out = client(port, 'other.test', [root_c])
    check(f'{kind}: wrong host refused', 'HANDSHAKE_FAIL' in out and 'cert=-5' in out, out)
    port = serve([leaf, inter], LK); out = client(port, 'site.test', [])
    check(f'{kind}: no trusted root refused', 'HANDSHAKE_FAIL' in out and 'cert=-2' in out, out)
    port = serve([leaf], LK); out = client(port, 'site.test', [root_c])
    check(f'{kind}: missing intermediate refused', 'HANDSHAKE_FAIL' in out, out)
    port = serve([leaf, inter], LK); out = client(port, 'site.test', [root_c], now=(NOW + datetime.timedelta(days=400)).strftime('%Y%m%d%H%M%S'))
    check(f'{kind}: expired refused', 'HANDSHAKE_FAIL' in out and 'cert=-4' in out, out)
    # a different server key than the certificate (stolen/copied certificate): CertificateVerify must fail
    other = rsa.generate_private_key(65537, 2048) if kind == 'rsa' else ec.generate_private_key(ec.SECP256R1())
    try:
        port = serve([leaf, inter], other); out = client(port, 'site.test', [root_c]); check(f'{kind}: copied certificate refused', 'HANDSHAKE_OK' not in out, out)
    except ssl.SSLError: pass
# TLS 1.2-only server must be refused with a clear message
def only12(ctx): ctx.maximum_version = ssl.TLSVersion.TLSv1_2
port = serve([leaf, inter], LK, ctxmod=only12); out = client(port, 'site.test', [root_c])
check('TLS1.2-only server refused', 'HANDSHAKE_FAIL' in out and 'TLS 1.3' in out, out)
print('FAILURES:', fails); sys.exit(1 if fails else 0)
