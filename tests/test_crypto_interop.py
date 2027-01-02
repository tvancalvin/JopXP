#!/usr/bin/env python3
"""Cross-checks JopXP's crypto module against a Python Joplin-format reference.

Builds tests/test_crypto_win.cpp into build/test_crypto.exe and exchanges
master keys, item messages and file blobs with the Windows binary under Wine.
"""
import base64
import hashlib
import json
import os
import secrets
import subprocess
import sys
import tempfile

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import AESCCM, AESGCM
from cryptography.hazmat.primitives.kdf.pbkdf2 import PBKDF2HMAC

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, 'build', 'test_crypto.exe')
OBJ = os.path.join(ROOT, 'build', 'obj')
ENV = dict(os.environ, WINEDEBUG='-all')
MAGIC = b'\xfe\xff'  # sentinel for UTF-16LE test strings (see write_utf8)


def run(cmd, timeout=120):
    p = subprocess.run(cmd, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


def build():
    flags = ['-O2', '-std=gnu++17', '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0501', '-D_WIN32_WINNT=0x0501', '-Isrc']
    for src, obj in [('src/core/crypto.cpp', 'crypto.o'), ('src/core/json.cpp', 'json.o'), ('src/core/util.cpp', 'util.o'), ('src/core/i18n.cpp', 'i18n.o'), ('src/platform/win32/util_win32.cpp', 'util_win32.o')]:
        rc, log = run(['i686-w64-mingw32-g++', '-c', src, '-o', os.path.join(OBJ, obj)] + flags, timeout=180)
        if rc:
            print(log)
            raise SystemExit('compile failed: ' + src)
    rc, log = run(['i686-w64-mingw32-g++', 'tests/test_crypto_win.cpp',
                   os.path.join(OBJ, 'crypto.o'), os.path.join(OBJ, 'json.o'), os.path.join(OBJ, 'util.o'), os.path.join(OBJ, 'util_win32.o'), os.path.join(OBJ, 'i18n.o'),
                   '-o', EXE, '-ladvapi32', '-lcrypt32', '-lole32', '-lshell32',
                   '-static', '-static-libgcc', '-static-libstdc++'] + flags, timeout=180)
    if rc:
        print(log)
        raise SystemExit('link failed')


def b64(b):
    return base64.b64encode(b).decode()


def b64d(s):
    return base64.b64decode(s)


def pbkdf2(password, salt, iterations, length, algo):
    return PBKDF2HMAC(algorithm=algo, length=length, salt=salt, iterations=iterations).derive(password)


# ---- Joplin native methods (8 KeyV1, 9 FileV1, 10 StringV1) ----

def native_encrypt(key_str, data, iterations, aad=b''):
    salt = secrets.token_bytes(32)
    iv = secrets.token_bytes(12)
    key = pbkdf2(key_str.encode('utf-8'), salt, iterations, 32, hashes.SHA512())
    ct = AESGCM(key).encrypt(iv, data, aad)
    return json.dumps({'salt': b64(salt), 'iv': b64(iv), 'ct': b64(ct)}, separators=(',', ':'))


def native_decrypt(key_str, content, iterations, aad=b''):
    j = json.loads(content)
    key = pbkdf2(key_str.encode('utf-8'), b64d(j['salt']), iterations, 32, hashes.SHA512())
    return AESGCM(key).decrypt(b64d(j['iv']), b64d(j['ct']), aad)


def header(method, key_id):
    md = '%02x' % method + key_id
    return 'JED01' + '%06x' % len(md) + md


def message_encrypt_text(key_str, key_id, text):
    out = header(10, key_id)
    units = utf16_units(text)
    for i in range(0, len(units), 65536):
        chunk = units[i:i + 65536]
        data = b''.join(u.to_bytes(2, 'little') for u in chunk)
        block = native_encrypt(key_str, data, 3)
        out += '%06x' % len(block) + block
    return out


def message_decrypt_text(key_str, message, legacy_unescape=False):
    assert message[:3] == 'JED'
    md_len = int(message[5:11], 16)
    method = int(message[11:13], 16)
    key_id = message[13:45]
    p = 11 + md_len
    parts = []
    while p < len(message):
        length = int(message[p:p + 6], 16)
        p += 6
        block = message[p:p + length]
        p += length
        if method == 10:
            data = native_decrypt(key_str, block, 3)
            parts.append(data.decode('utf-16-le'))
        elif method == 9:
            data = native_decrypt(key_str, block, 3)
            parts.append(data)
        elif method in (5, 7):
            parts.append(sjcl_decrypt(key_str, block, unescape=legacy_unescape))
        else:
            raise ValueError('method %d' % method)
    if method == 9:
        return b''.join(parts), method, key_id
    return ''.join(parts), method, key_id


def message_encrypt_file(key_str, key_id, binary):
    b64text = b64(binary)
    out = header(9, key_id)
    for i in range(0, len(b64text), 131072):
        part = b64text[i:i + 131072]
        block = native_encrypt(key_str, base64.b64decode(part), 3)
        out += '%06x' % len(block) + block
    return out


# ---- legacy SJCL CCM ----

def utf16_units(s):
    b = s.encode('utf-16-le')
    return [int.from_bytes(b[i:i + 2], 'little') for i in range(0, len(b), 2)]


def js_escape(s):
    out = []
    for u in utf16_units(s):
        ch = chr(u)
        if u < 128 and (ch.isalnum() or ch in '@*_+-./'):
            out.append(ch)
        elif u < 256:
            out.append('%%%02X' % u)
        else:
            out.append('%%u%04X' % u)
    return ''.join(out)


def js_unescape(s):
    units = []
    i = 0
    while i < len(s):
        if s[i] == '%' and s[i + 1:i + 2] == 'u' and len(s) >= i + 6:
            try:
                units.append(int(s[i + 2:i + 6], 16))
                i += 6
                continue
            except ValueError:
                pass
        elif s[i] == '%' and len(s) >= i + 3:
            try:
                units.append(int(s[i + 1:i + 3], 16))
                i += 3
                continue
            except ValueError:
                pass
        units.extend(utf16_units(s[i]))
        i += 1
    raw = b''.join(u.to_bytes(2, 'little') for u in units)
    return raw.decode('utf-16-le', 'surrogatepass')


def sjcl_encrypt(key_str, plaintext, ks, iterations, tag_bits=64):
    salt = secrets.token_bytes(16)
    iv = secrets.token_bytes(16)
    key = pbkdf2(key_str.encode('utf-8'), salt, iterations, ks // 8, hashes.SHA256())
    data = plaintext.encode('utf-8')
    L = 2
    while L < 4 and (len(data) >> (8 * L)) > 0:
        L += 1
    nonce = iv[:15 - L]
    ct = AESCCM(key, tag_length=tag_bits // 8).encrypt(nonce, data, None)
    return json.dumps({
        'v': 1, 'iter': iterations, 'ks': ks, 'ts': tag_bits, 'mode': 'ccm',
        'adata': '', 'cipher': 'aes', 'salt': b64(salt), 'iv': b64(iv), 'ct': b64(ct),
    }, separators=(',', ':'))


def sjcl_decrypt(key_str, content, unescape=False):
    j = json.loads(content)
    salt, iv, ct = b64d(j['salt']), b64d(j['iv']), b64d(j['ct'])
    ks, iterations, ts = j['ks'], j['iter'], j['ts']
    key = pbkdf2(key_str.encode('utf-8'), salt, iterations, ks // 8, hashes.SHA256())
    data_len = len(ct) - ts // 8
    L = 2
    while L < 4 and (data_len >> (8 * L)) > 0:
        L += 1
    nonce = iv[:15 - L]
    plain = AESCCM(key, tag_length=ts // 8).decrypt(nonce, ct, None).decode('utf-8')
    return js_unescape(plain) if unescape else plain


def sjcl_message(method, key_str, key_id, text):
    if method == 5:
        ks, it = 128, 101
        block = sjcl_encrypt(key_str, js_escape(text), ks, it)
    elif method == 7:
        ks, it = 256, 101
        block = sjcl_encrypt(key_str, js_escape(text), ks, it)
    else:
        raise ValueError(method)
    return header(method, key_id) + '%06x' % len(block) + block


def winpath(p):
    return 'Z:' + os.path.abspath(p).replace('/', '\\')


def main():
    build()
    tmp = tempfile.mkdtemp(prefix='jopxp-crypto-')
    rc, log = run(['wine', EXE, 'selftest'])
    print(log.strip())
    if rc != 0 or 'PASSED' not in log:
        raise SystemExit('crypto selftest failed')

    def path(name):
        return os.path.join(tmp, name)

    def write(name, data):
        mode = 'wb' if isinstance(data, bytes) else 'w'
        with open(path(name), mode, **({} if isinstance(data, bytes) else {'encoding': 'utf-8'})) as f:
            f.write(data)
        return winpath(path(name))

    def read(name, binary=False):
        with open(path(name), 'rb' if binary else 'r', **({} if binary else {'encoding': 'utf-8'})) as f:
            return f.read()

    def cpp_expect(args, label):
        rc, log = run(['wine', EXE] + args)
        if rc != 0:
            raise SystemExit('%s: C++ failed (%d): %s' % (label, rc, log))

    # 1. master keys: Python -> C++, C++ -> Python (methods 8 and legacy 4)
    mk_hex = secrets.token_hex(256)
    for method, it, ks in [(8, 220000, 256), (4, 10000, 256)]:
        if method == 8:
            content = native_encrypt('master-pw', bytes.fromhex(mk_hex), 220000)
        else:
            content = sjcl_encrypt('master-pw', mk_hex, 256, 10000)
        write('mk_in.txt', content)
        cpp_expect(['dec-master', str(method), 'master-pw', winpath(path('mk_in.txt')), winpath(path('mk_out.txt'))], 'dec-master %d' % method)
        got = read('mk_out.txt')
        assert got == mk_hex, 'master key decrypt mismatch for method %d' % method
    cpp_expect(['enc-master', 'new-pw', mk_hex, winpath(path('mk_enc.txt'))], 'enc-master')
    cpp_content = read('mk_enc.txt')
    assert native_decrypt('new-pw', cpp_content, 220000).hex() == mk_hex, 'Python cannot decrypt C++ master key'
    print('ok  master keys (KeyV1, legacy SJCL4, both directions)')

    # 2. item text messages method 10 (unicode + chunk boundary)
    key_id = secrets.token_hex(16)
    texts = [
        'Hello\nworld\n\nid: abc\ntype_: 1\n',
        'Unicode: caf\u00e9 \u4e2d\u6587 \U0001F436 \U0001F680\n',
        ('line\n' * 30000),
    ]
    # Python -> C++: dec-text <key> <inFile> <outFile>
    for i, text in enumerate(texts):
        msg = message_encrypt_text(mk_hex, key_id, text)
        write('msg_in.txt', msg)
        cpp_expect(['dec-text', mk_hex, winpath(path('msg_in.txt')), winpath(path('msg_out.txt'))], 'dec-text %d' % i)
        out = read('msg_out.txt')
        plain, method, kid = out.rsplit('\n', 2)
        assert plain == text and method == '10' and kid == key_id, 'text decrypt mismatch %d' % i
    # C++ -> Python
    for i, text in enumerate(texts):
        write('plain_in.txt', text)
        cpp_expect(['enc-text', '10', mk_hex, key_id, winpath(path('plain_in.txt')), winpath(path('plain_enc.txt'))], 'enc-text %d' % i)
        msg = read('plain_enc.txt')
        plain, method, kid = message_decrypt_text(mk_hex, msg)
        assert plain == text and method == 10 and kid == key_id, 'Python cannot decrypt C++ text %d' % i
    print('ok  text messages (StringV1, unicode, multi-chunk)')

    # 3. legacy SJCL item methods 5 and 7 decrypted by C++ (with JS escape/unescape)
    for method, text in [(5, 'Legacy caf\u00e9 \u4e2d \U0001F436 text'), (7, 'Legacy2 more \u00e9\u00e8 text')]:
        msg = sjcl_message(method, mk_hex, key_id, text)
        write('legacy_in.txt', msg)
        cpp_expect(['dec-text', mk_hex, winpath(path('legacy_in.txt')), winpath(path('legacy_out.txt'))], 'legacy dec-text %d' % method)
        out = read('legacy_out.txt')
        plain, dm, kid = out.rsplit('\n', 2)
        assert plain == text, 'legacy text mismatch method %d: %r vs %r' % (method, plain, text)
        assert dm == str(method)
    print('ok  legacy SJCL item messages (methods 5 and 7)')

    # 4. file/resource messages method 9 (both directions, multi-chunk)
    for size in [0, 17, 5000, 300000]:
        binary = secrets.token_bytes(size)
        msg = message_encrypt_file(mk_hex, key_id, binary)
        write('file_in.txt', msg)
        cpp_expect(['dec-file', mk_hex, winpath(path('file_in.txt')), winpath(path('file_out.bin'))], 'dec-file %d' % size)
        assert read('file_out.bin', binary=True) == binary, 'file decrypt mismatch size %d' % size
        write('file_src.bin', binary)
        cpp_expect(['enc-file', mk_hex, key_id, winpath(path('file_src.bin')), winpath(path('file_enc.txt'))], 'enc-file %d' % size)
        enc = read('file_enc.txt')
        plain_bin, method, kid = message_decrypt_text(mk_hex, enc)
        assert method == 9 and plain_bin == binary, 'Python cannot decrypt C++ file size %d' % size
    print('ok  resource files (FileV1, both directions, multi-chunk)')
    print('ALL CRYPTO INTEROP TESTS PASSED')


if __name__ == '__main__':
    main()
