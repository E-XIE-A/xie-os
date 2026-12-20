#!/usr/bin/env python3
"""Tests gfx_tls_x509.cpp with certificate chains made by Python's cryptography library.  Run: python3 tools/tls_x509_test.py"""
import datetime, os, subprocess, sys
from cryptography import x509
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, ec, padding, utils
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
exe = '/tmp/x509_driver'
subprocess.check_call(['g++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-I', root, os.path.join(here, 'tls_x509_driver.cpp'),
                       os.path.join(root, 'gfx_tls_x509.cpp'), os.path.join(root, 'gfx_tls_prim.cpp'), '-o', exe])
p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
def ask(*a): p.stdin.write(' '.join(a) + '\n'); p.stdin.flush(); return p.stdout.readline().strip()
fails = 0
def check(name, got, want):
    global fails
    ok = (got == want) if not callable(want) else want(got)
    if not ok: fails += 1; print('FAIL', name, 'got', got, 'want', want if not callable(want) else '(fn)')
NOW = datetime.datetime(2026, 12, 19, 12, 0, 0); NOWI = '20261219120000'
def newkey(kind):
    return {'rsa2048': lambda: rsa.generate_private_key(65537, 2048), 'rsa3072': lambda: rsa.generate_private_key(65537, 3072),
            'p256': lambda: ec.generate_private_key(ec.SECP256R1()), 'p384': lambda: ec.generate_private_key(ec.SECP384R1())}[kind]()
def name(cn): return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
def make(subj, key, issuer_name, issuer_key, ca=False, pathlen=None, san=None, days=(-30, 300), hash_=hashes.SHA256(), eku=None, ku=None, crit_unknown=False, add_bc=True):
    b = x509.CertificateBuilder().subject_name(name(subj)).issuer_name(issuer_name).public_key(key.public_key()).serial_number(x509.random_serial_number())
    b = b.not_valid_before(NOW + datetime.timedelta(days=days[0])).not_valid_after(NOW + datetime.timedelta(days=days[1]))
    if add_bc: b = b.add_extension(x509.BasicConstraints(ca=ca, path_length=pathlen), critical=True)
    if san: b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(s) for s in san]), critical=False)
    if eku: b = b.add_extension(x509.ExtendedKeyUsage(eku), critical=False)
    if ku: b = b.add_extension(x509.KeyUsage(**ku), critical=True)
    if crit_unknown: b = b.add_extension(x509.NameConstraints(permitted_subtrees=[x509.DNSName('example.com')], excluded_subtrees=None), critical=True)
    return b.sign(issuer_key, hash_)
DER = lambda c: c.public_bytes(serialization.Encoding.DER).hex()
KU_CA = dict(digital_signature=False, content_commitment=False, key_encipherment=False, data_encipherment=False, key_agreement=False, key_cert_sign=True, crl_sign=True, encipher_only=False, decipher_only=False)
KU_LEAF = dict(digital_signature=True, content_commitment=False, key_encipherment=False, data_encipherment=False, key_agreement=False, key_cert_sign=False, crl_sign=False, encipher_only=False, decipher_only=False)
def install_root(c):
    ask('noroots')
    ask('root', c.subject.public_bytes().hex(), c.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo).hex())
HOST = 'www.example.org'
# ---- good chains of every key type mix ----
for rk, ik, lk in [('rsa2048','rsa2048','rsa2048'), ('rsa3072','rsa2048','p256'), ('p384','p256','p256'), ('p256','p384','p384'), ('rsa2048','p256','rsa2048'), ('p384','rsa2048','p384')]:
    RK, IK, LK = newkey(rk), newkey(ik), newkey(lk)
    root = make('Test Root', RK, name('Test Root'), RK, ca=True, ku=KU_CA, hash_=hashes.SHA384() if rk == 'p384' else hashes.SHA256())
    inter = make('Test Inter', IK, root.subject, RK, ca=True, pathlen=0, ku=KU_CA, hash_=hashes.SHA384() if rk == 'p384' else hashes.SHA256())
    leaf = make(HOST, LK, inter.subject, IK, san=[HOST, '*.wild.example.org'], eku=[ExtendedKeyUsageOID.SERVER_AUTH], ku=KU_LEAF, hash_=hashes.SHA384() if ik == 'p384' else hashes.SHA256())
    install_root(root)
    tag = f'{rk}/{ik}/{lk}'
    check('good ' + tag, ask('chain', NOWI, HOST, DER(leaf), DER(inter)), '0')
    check('good +extra root sent ' + tag, ask('chain', NOWI, HOST, DER(leaf), DER(inter), DER(root)), '0')
    check('wrong host ' + tag, ask('chain', NOWI, 'evil.example.org', DER(leaf), DER(inter)), '-5')
    check('wildcard ok ' + tag, ask('chain', NOWI, 'a.wild.example.org', DER(leaf), DER(inter)), '0')
    check('wildcard needs a label ' + tag, ask('chain', NOWI, 'wild.example.org', DER(leaf), DER(inter)), '-5')
    check('missing intermediate ' + tag, ask('chain', NOWI, HOST, DER(leaf)), lambda r: r != '0')
    check('expired (future clock) ' + tag, ask('chain', '20300101000000', HOST, DER(leaf), DER(inter)), '-4')
    check('not yet valid (past clock) ' + tag, ask('chain', '20200101000000', HOST, DER(leaf), DER(inter)), '-4')
    ask('noroots'); check('no trusted root ' + tag, ask('chain', NOWI, HOST, DER(leaf), DER(inter)), '-2')
    install_root(root)
    # certificate verify with the leaf's key
    ask('chain', NOWI, HOST, DER(leaf), DER(inter))
    msg = os.urandom(100)
    if lk.startswith('rsa'):
        for sch, h in [(0x804, hashes.SHA256()), (0x805, hashes.SHA384())]:
            sg = LK.sign(msg, padding.PSS(padding.MGF1(h), h.digest_size), h)
            check(f'leafsig pss {sch:x} {tag}', ask('lsig', '%x' % sch, msg.hex(), sg.hex()), '0')
            check(f'leafsig pss bad {sch:x} {tag}', ask('lsig', '%x' % sch, os.urandom(50).hex(), sg.hex()), lambda r: r != '0')
    else:
        sch, h = (0x403, hashes.SHA256()) if lk == 'p256' else (0x503, hashes.SHA384())
        sg = LK.sign(msg, ec.ECDSA(h))
        check(f'leafsig ecdsa {tag}', ask('lsig', '%x' % sch, msg.hex(), sg.hex()), '0')
        check(f'leafsig ecdsa wrong scheme {tag}', ask('lsig', '%x' % (0x503 if sch == 0x403 else 0x403), msg.hex(), sg.hex()), lambda r: r != '0')
        bad = bytearray(sg); bad[-3] ^= 8; check(f'leafsig ecdsa tampered {tag}', ask('lsig', '%x' % sch, msg.hex(), bytes(bad).hex()), lambda r: r != '0')
# ---- attacks on the chain ----
RK, IK, LK = newkey('rsa2048'), newkey('p256'), newkey('p256')
root = make('Test Root', RK, name('Test Root'), RK, ca=True, ku=KU_CA)
inter = make('Test Inter', IK, root.subject, RK, ca=True, ku=KU_CA)
leaf = make(HOST, LK, inter.subject, IK, san=[HOST])
install_root(root)
check('base chain ok', ask('chain', NOWI, HOST, DER(leaf), DER(inter)), '0')
# a forged leaf signed by the attacker's own key but claiming the same issuer name
EV = newkey('p256'); forged = make(HOST, LK, inter.subject, EV, san=[HOST])
check('forged signature', ask('chain', NOWI, HOST, DER(forged), DER(inter)), '-3')
# attacker has his own CA with the SAME NAME as the trusted one
FK = newkey('rsa2048'); fake_root = make('Test Root', FK, name('Test Root'), FK, ca=True, ku=KU_CA)
fake_inter = make('Test Inter', IK, fake_root.subject, FK, ca=True, ku=KU_CA)
fake_leaf = make(HOST, LK, fake_inter.subject, IK, san=[HOST])
check('fake CA with same name', ask('chain', NOWI, HOST, DER(fake_leaf), DER(fake_inter), DER(fake_root)), lambda r: r != '0')
# cross-signed root: a helper cert with the trusted root's KEY but another name, issued by an old root the client does not have
UK = newkey('rsa2048')
old_root = make('Old Root', UK, name('Old Root'), UK, ca=True, ku=KU_CA)
cross = make('Test Root Alt Name', RK, old_root.subject, UK, ca=True, ku=KU_CA)
inter_x = make('Test Inter', IK, cross.subject, RK, ca=True, ku=KU_CA)
leaf_x = make(HOST, LK, inter_x.subject, IK, san=[HOST])
check('cross-signed root sent, accepted', ask('chain', NOWI, HOST, DER(leaf_x), DER(inter_x), DER(cross)), '0')
check('cross-signed root NOT sent, refused', ask('chain', NOWI, HOST, DER(leaf_x), DER(inter_x)), lambda r: r != '0')
cross_evil = make('Test Root Alt Name', FK, old_root.subject, UK, ca=True, ku=KU_CA)      # attacker: same name, his own key
inter_e = make('Test Inter', IK, cross_evil.subject, FK, ca=True, ku=KU_CA)
leaf_e = make(HOST, LK, inter_e.subject, IK, san=[HOST])
check('same name, other key, refused', ask('chain', NOWI, HOST, DER(leaf_e), DER(inter_e), DER(cross_evil)), lambda r: r != '0')
cross_nonca = make('Test Root Alt Name', RK, old_root.subject, UK, ca=False)
inter_n = make('Test Inter', IK, cross_nonca.subject, RK, ca=True, ku=KU_CA)
leaf_n = make(HOST, LK, inter_n.subject, IK, san=[HOST])
check('key matches but copy is not a CA, refused', ask('chain', NOWI, HOST, DER(leaf_n), DER(inter_n), DER(cross_nonca)), lambda r: r != '0')
inter_bad = make('Test Inter', IK, cross.subject, newkey('rsa2048'), ca=True, ku=KU_CA)   # intermediate signed by someone else
leaf_b = make(HOST, LK, inter_bad.subject, IK, san=[HOST])
check('intermediate not signed by the cross copy key, refused', ask('chain', NOWI, HOST, DER(leaf_b), DER(inter_bad), DER(cross)), lambda r: r != '0')
# an intermediate that is not a CA signs a leaf
notca = make('Not A CA', IK, root.subject, RK, ca=False, ku=KU_LEAF)
l2 = make(HOST, LK, notca.subject, IK, san=[HOST])
check('intermediate not a CA', ask('chain', NOWI, HOST, DER(l2), DER(notca)), '-6')
# a leaf (valid, for a different site) used as a CA
leafca = make('victim.example.com', IK, root.subject, RK, ca=False, san=['victim.example.com'])
l3 = make(HOST, LK, leafca.subject, IK, san=[HOST])
check('ordinary leaf used as CA', ask('chain', NOWI, HOST, DER(l3), DER(leafca)), '-6')
# pathlen 0 but two levels below
i1 = make('I1', IK, root.subject, RK, ca=True, pathlen=0, ku=KU_CA)
K2 = newkey('p256'); i2 = make('I2', K2, i1.subject, IK, ca=True, ku=KU_CA)
l4 = make(HOST, LK, i2.subject, K2, san=[HOST])
check('pathlen violated', ask('chain', NOWI, HOST, DER(l4), DER(i2), DER(i1)), lambda r: r != '0')
i1b = make('I1', IK, root.subject, RK, ca=True, pathlen=1, ku=KU_CA)
check('pathlen 1 with one below ok', ask('chain', NOWI, HOST, DER(l4), DER(i2), DER(i1b)), '0')
# expired intermediate
exp_i = make('Test Inter', IK, root.subject, RK, ca=True, ku=KU_CA, days=(-400, -10))
l5 = make(HOST, LK, exp_i.subject, IK, san=[HOST])
check('expired intermediate', ask('chain', NOWI, HOST, DER(l5), DER(exp_i)), lambda r: r != '0')
# critical unknown extension (name constraints) on the leaf
l6 = make(HOST, LK, inter.subject, IK, san=[HOST], crit_unknown=True)
check('critical unsupported extension', ask('chain', NOWI, HOST, DER(l6), DER(inter)), '-8')
# EKU: clientAuth only
l7 = make(HOST, LK, inter.subject, IK, san=[HOST], eku=[ExtendedKeyUsageOID.CLIENT_AUTH])
check('wrong EKU', ask('chain', NOWI, HOST, DER(l7), DER(inter)), '-7')
# no SAN
l8 = make(HOST, LK, inter.subject, IK, san=None)
check('no SAN (CN only)', ask('chain', NOWI, HOST, DER(l8), DER(inter)), '-5')
# SHA-1 signature is not supported (cryptography refuses to make one, so tamper with the algorithm instead)
d = bytearray(bytes.fromhex(DER(leaf))); check('garbage cert', ask('chain', NOWI, HOST, bytes(d[:50]).hex()), lambda r: r != '0')
d2 = bytearray(bytes.fromhex(DER(leaf))); d2[len(d2)//2] ^= 1; check('bit flip in leaf', ask('chain', NOWI, HOST, bytes(d2).hex(), DER(inter)), lambda r: r != '0')
d3 = bytearray(bytes.fromhex(DER(inter))); d3[len(d3)//2] ^= 1; check('bit flip in intermediate', ask('chain', NOWI, HOST, DER(leaf), bytes(d3).hex()), lambda r: r != '0')
check('empty', ask('chain', NOWI, HOST), lambda r: r != '0')
# host name matching table
for pat, host, want in [('example.com', 'example.com', '1'), ('Example.COM', 'example.com', '1'), ('example.com', 'www.example.com', '0'), ('*.example.com', 'www.example.com', '1'),
                        ('*.example.com', 'example.com', '0'), ('*.example.com', 'a.b.example.com', '0'), ('*.com', 'example.com', '0'), ('w*.example.com', 'www.example.com', '0'),
                        ('*.example.com', '.example.com', '0'), ('example.com.', 'example.com', '1'), ('*.example.com', 'www.example.com.evil.com', '0'), ('a.*.example.com', 'a.b.example.com', '0'),
                        ('*', 'localhost', '0'), ('exa mple.com', 'exa mple.com', '0')]:
    check(f'host {pat} {host}', ask('host', pat, host), want)
p.stdin.close(); p.wait()
print('FAILURES:', fails, '(driver exit %d)' % p.returncode); sys.exit(1 if fails or p.returncode else 0)
