#!/usr/bin/env python3
"""End-to-end tests for JopXP E2EE sync under Wine.

Covers: enabling E2EE on a new target, pulling into another profile, edits
both ways, wrong password, disabling E2EE, and pulling a target created by
a Joplin-format Python reference (native and legacy SJCL encryption).
"""
import json
import os
import secrets
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_crypto_interop as ref
from test_crypto_interop import (b64, b64d, header, message_decrypt_text, message_encrypt_file,
                                 message_encrypt_text, native_decrypt, native_encrypt,
                                 sjcl_encrypt, sjcl_message, utf16_units)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OBJ = os.path.join(ROOT, 'build', 'obj')
EXE = os.path.join(ROOT, 'build', 'test_sync_harness.exe')
ENV = dict(os.environ, WINEDEBUG='-all')


def run(cmd, timeout=300):
    p = subprocess.run(cmd, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


def build():
    flags = ['-O2', '-std=gnu++17', '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0501', '-D_WIN32_WINNT=0x0501', '-Isrc']
    for src, obj in [('src/core/util.cpp', 'util_t.o'), ('src/core/db.cpp', 'db_t.o'), ('src/core/json.cpp', 'json_t.o'),
                     ('src/core/crypto.cpp', 'crypto_t.o'), ('src/core/sync.cpp', 'sync_t.o'), ('src/core/i18n.cpp', 'i18n_t.o'),
                     ('src/platform/win32/util_win32.cpp', 'util_win32_t.o'), ('src/platform/win32/http_winhttp.cpp', 'http_winhttp_t.o')]:
        rc, log = run(['i686-w64-mingw32-g++', '-c', src, '-o', os.path.join(OBJ, obj)] + flags, timeout=240)
        if rc:
            print(log)
            raise SystemExit('compile failed: ' + src)
    if not os.path.exists(os.path.join(OBJ, 'sqlite3.o')):
        rc, log = run(['i686-w64-mingw32-gcc', '-O2', '-c', 'third_party/sqlite/sqlite3.c', '-o', os.path.join(OBJ, 'sqlite3.o'),
                       '-DSQLITE_THREADSAFE=1', '-DSQLITE_OS_WIN=1', '-DSQLITE_OMIT_LOAD_EXTENSION', '-DSQLITE_DQS=0', '-DSQLITE_ENABLE_FTS5', '-w'], timeout=300)
        if rc:
            print(log)
            raise SystemExit('compile failed: sqlite3')
    rc, log = run(['i686-w64-mingw32-g++', 'tests/test_sync_harness.cpp',
                   os.path.join(OBJ, 'util_t.o'), os.path.join(OBJ, 'db_t.o'), os.path.join(OBJ, 'json_t.o'),
                   os.path.join(OBJ, 'crypto_t.o'), os.path.join(OBJ, 'sync_t.o'), os.path.join(OBJ, 'sqlite3.o'),
                   os.path.join(OBJ, 'util_win32_t.o'), os.path.join(OBJ, 'http_winhttp_t.o'), os.path.join(OBJ, 'i18n_t.o'),
                   '-o', EXE, '-lwinhttp', '-ladvapi32', '-lcrypt32', '-lshell32', '-lole32',
                   '-static', '-static-libgcc', '-static-libstdc++'] + flags, timeout=240)
    if rc:
        print(log)
        raise SystemExit('link failed')


def winpath(p):
    return 'Z:' + os.path.abspath(p).replace('/', '\\')


def harness(args, expect_ok=True, timeout=300):
    rc, log = run(['wine', EXE] + args, timeout=timeout)
    if (rc == 0) != expect_ok:
        print(log)
        raise SystemExit('harness failed: %r rc=%d' % (args, rc))
    return log


def iso(ms):
    import datetime
    d = datetime.datetime.fromtimestamp(ms / 1000.0, datetime.timezone.utc)
    return d.strftime('%Y-%m-%dT%H:%M:%S.') + '%03dZ' % (ms % 1000)


def read_text(path):
    with open(path, 'r', encoding='utf-8') as f:
        return f.read()


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(text)


def parse_props(text):
    text = text.replace('\r\n', '\n')
    lines = text.split('\n')
    while lines and not lines[-1].strip():
        lines.pop()
    sep = -1
    for i in range(len(lines) - 1, -1, -1):
        if not lines[i].strip():
            sep = i
            break
    props = {}
    for line in lines[sep + 1:]:
        if ':' not in line:
            continue
        k, v = line.split(':', 1)
        props[k.strip()] = v.strip()
    return props


def target_items(target):
    items = {}
    for name in os.listdir(target):
        if len(name) == 35 and name.endswith('.md') and all(c in '0123456789abcdef' for c in name[:32].lower()):
            items[name[:32]] = read_text(os.path.join(target, name))
    return items


def target_info(target):
    return json.loads(read_text(os.path.join(target, 'info.json')))


def note_plaintext(note_id, parent_id, title, body, updated_ms, todo=False):
    return (title + '\n\n' + body + '\n\n' +
            'id: %s\nparent_id: %s\ncreated_time: %s\nupdated_time: %s\nuser_created_time: %s\nuser_updated_time: %s\n'
            'is_conflict: 0\nis_todo: %d\ntodo_due: 0\ntodo_completed: 0\nmarkup_language: 1\nis_shared: 0\n'
            'deleted_time: 0\nencryption_applied: 0\nfavorite: 0\nsource: joplin-desktop\nsource_application: net.joplin\n'
            'type_: 1' % (note_id, parent_id, iso(updated_ms), iso(updated_ms), iso(updated_ms), iso(updated_ms), 1 if todo else 0))


def encrypted_note_outer(note_id, parent_id, updated_ms, cipher):
    return ('id: %s\nparent_id: %s\nupdated_time: %s\ndeleted_time: 0\ntype_: 1\nencryption_applied: 1\n'
            'encryption_cipher_text: %s' % (note_id, parent_id, iso(updated_ms), cipher))


def verify_encrypted_target(target, password, expect_encrypted=True):
    info = target_info(target)
    if not expect_encrypted:
        assert info['e2ee']['value'] is False, 'info.json e2ee should be false'
        for iid, text in target_items(target).items():
            props = parse_props(text)
            assert 'encryption_cipher_text' not in props, 'item %s is still encrypted' % iid
        return None
    assert info['e2ee']['value'] is True, 'info.json e2ee should be true'
    keys = info.get('masterKeys') or []
    active = info['activeMasterKeyId']['value']
    mk = next((k for k in keys if k['id'] == active), None)
    assert mk is not None, 'active master key missing from info.json'
    assert mk['encryption_method'] in (4, 8), 'unexpected master key method'
    if mk['encryption_method'] == 8:
        mk_hex = native_decrypt(password, mk['content'], 220000).hex()
    else:
        mk_hex = ref.sjcl_decrypt(password, mk['content'], unescape=False)
    items = target_items(target)
    assert len(items) > 0
    decrypted = {}
    for iid, text in items.items():
        props = parse_props(text)
        assert props.get('encryption_applied') == '1', 'item %s not marked encrypted' % iid
        cipher = props.get('encryption_cipher_text', '')
        assert cipher.startswith('JED01'), 'item %s has no JED01 ciphertext' % iid
        assert 'id: ' + iid in text and 'encryption_cipher_text' in text
        method = int(cipher[11:13], 16)
        kid = cipher[13:45]
        if method == 10:
            plain, _, _ = message_decrypt_text(mk_hex, cipher)
        elif method in (5, 7):
            block_len = int(cipher[45:51], 16)
            block = cipher[51:51 + block_len]
            plain = ref.sjcl_decrypt(mk_hex, block, unescape=True)
        else:
            raise AssertionError('unexpected item encryption method %d for %s' % (method, iid))
        assert kid == active, 'item %s encrypted with wrong key' % iid
        decrypted[iid] = plain
        props2 = parse_props(plain)
        assert props2.get('id') == iid, 'decrypted id mismatch for %s' % iid
    # resource blobs
    res_dir = os.path.join(target, '.resource')
    if os.path.isdir(res_dir):
        for name in os.listdir(res_dir):
            data = read_file(os.path.join(res_dir, name), True)
            assert data.startswith(b'JED01'), 'resource blob %s is not encrypted' % name
    return mk_hex, decrypted


def read_file(path, binary=False):
    with open(path, 'rb' if binary else 'r', **({} if binary else {'encoding': 'utf-8'})) as f:
        return f.read()


def make_joplin_target(target, password, mk_hex, key_id, legacy=False):
    """Create a Joplin-style E2EE target with a folder, notes and an attachment."""
    os.makedirs(os.path.join(target, '.resource'), exist_ok=True)
    os.makedirs(os.path.join(target, '.sync'), exist_ok=True)
    write_text(os.path.join(target, '.sync', 'version.txt'), '3')
    if legacy:
        method = 4
        mk_content = sjcl_encrypt(password, mk_hex, 256, 10000)
    else:
        method = 8
        mk_content = native_encrypt(password, bytes.fromhex(mk_hex), 220000)
    info = {
        'version': 3,
        'e2ee': {'value': True, 'updatedTime': 1},
        'activeMasterKeyId': {'value': key_id, 'updatedTime': 1},
        'masterKeys': [{
            'id': key_id, 'created_time': 1, 'updated_time': 1,
            'source_application': 'net.joplin', 'encryption_method': method,
            'checksum': '', 'content': mk_content,
        }],
        'appMinVersion': '3.7.0',
    }
    write_text(os.path.join(target, 'info.json'), json.dumps(info))
    now = 1767200000000
    folder_id = secrets.token_hex(16)
    note_id = secrets.token_hex(16)
    res_id = secrets.token_hex(16)
    tag_id = secrets.token_hex(16)
    nt_id = secrets.token_hex(16)
    blob = b'Joplin attachment bytes\nsecond line\n' * 20

    def enc_put(item_id, plain, legacy_encrypt=False):
        if legacy_encrypt:
            cipher = sjcl_message(5, mk_hex, key_id, plain)
        else:
            cipher = message_encrypt_text(mk_hex, key_id, plain)
        props = parse_props(plain)
        typ = props['type_']
        outer = 'id: %s\n' % item_id
        for k in ('parent_id', 'note_id', 'tag_id'):
            if k in props:
                outer += '%s: %s\n' % (k, props[k])
        outer += 'updated_time: %s\n' % iso(now)
        if 'deleted_time' in props:
            outer += 'deleted_time: %s\n' % props['deleted_time']
        outer += 'type_: %s\nencryption_applied: 1\nencryption_cipher_text: %s' % (typ, cipher)
        write_text(os.path.join(target, item_id + '.md'), outer)

    # Folder
    folder_plain = ('Joplin folder\n\nid: %s\nparent_id: \ncreated_time: %s\nupdated_time: %s\n'
                    'user_created_time: %s\nuser_updated_time: %s\nencryption_applied: 0\ntype_: 2' % (
                        folder_id, iso(now), iso(now), iso(now), iso(now)))
    enc_put(folder_id, folder_plain)
    # Notes (native + legacy)
    native_body = 'Hello from Joplin E2EE.\n\nLine two with caf\u00e9 \u4e2d\u6587.\n\n[attachment](:/' + res_id + ')'
    enc_put(note_id, note_plaintext(note_id, folder_id, 'Joplin E2EE note', native_body, now))
    legacy_note_id = secrets.token_hex(16)
    enc_put(legacy_note_id, note_plaintext(legacy_note_id, folder_id, 'Legacy SJCL note', 'Decrypted with AES-128-CCM fallback.', now + 1000), legacy_encrypt=True)
    # Tag + note_tag
    tag_plain = ('work\n\nid: %s\ncreated_time: %s\nupdated_time: %s\nuser_created_time: %s\n'
                 'user_updated_time: %s\ntype_: 5' % (tag_id, iso(now), iso(now), iso(now), iso(now)))
    enc_put(tag_id, tag_plain)
    nt_plain = ('id: %s\nnote_id: %s\ntag_id: %s\ncreated_time: %s\nupdated_time: %s\n'
                'user_created_time: %s\nuser_updated_time: %s\nencryption_applied: 0\ntype_: 6' % (
                    nt_id, note_id, tag_id, iso(now), iso(now), iso(now), iso(now)))
    enc_put(nt_id, nt_plain)
    # Resource item + encrypted blob
    res_plain = ('data.txt\n\nid: %s\nmime: text/plain\nfilename: data.txt\nfile_extension: txt\nsize: %d\n'
                 'created_time: %s\nupdated_time: %s\nuser_created_time: %s\nuser_updated_time: %s\n'
                 'blob_updated_time: %s\nencryption_blob_encrypted: 1\nencryption_applied: 0\ntype_: 4' % (
                     res_id, len(blob), iso(now), iso(now), iso(now), iso(now), iso(now)))
    enc_put(res_id, res_plain)
    with open(os.path.join(target, '.resource', res_id), 'w', encoding='ascii') as f:
        f.write(message_encrypt_file(mk_hex, key_id, blob))
    return {'folder_id': folder_id, 'note_id': note_id, 'legacy_note_id': legacy_note_id,
            'res_id': res_id, 'blob': blob, 'tag_id': tag_id}


def main():
    build()
    tmp = tempfile.mkdtemp(prefix='jopxp-e2ee-')
    pw = 'correct horse battery staple'
    prof_a = os.path.join(tmp, 'A')
    prof_b = os.path.join(tmp, 'B')
    prof_c = os.path.join(tmp, 'C')
    target = os.path.join(tmp, 'target')

    # 1. Enable E2EE from scratch from profile A (seeded with notes + attachment).
    print('== enable E2EE from scratch ==')
    harness(['e2ee-sync', winpath(prof_a), winpath(target), pw, '1', '1'])
    mk_hex, decrypted = verify_encrypted_target(target, pw, True)
    all_plain = '\n'.join(decrypted.values())
    assert 'E2EE seed note' in all_plain, 'seed note not found encrypted on target'
    assert 'Plain body with unicode caf\u00e9 \u4e2d\u6587.' in all_plain, 'unicode body missing on target'
    blobs = os.listdir(os.path.join(target, '.resource'))
    assert len(blobs) == 1
    blob_msg = read_file(os.path.join(target, '.resource', blobs[0]))
    blob_plain, method, kid = message_decrypt_text(mk_hex, blob_msg)
    assert method == 9 and blob_plain.startswith(b'secret attachment bytes'), 'attachment blob mismatch'
    # Plaintext must not leak to target files.
    for iid, text in target_items(target).items():
        assert 'E2EE seed note' not in text and 'secret attachment' not in text, 'plaintext leaked in %s' % iid
    print('ok  target is encrypted, master key decrypts with password, attachment matches')

    # 2. Pull into a fresh profile B.
    print('== pull encrypted target into fresh profile ==')
    harness(['e2ee-sync', winpath(prof_b), winpath(target), pw, '1', '0'])
    listing = harness(['e2ee-list', winpath(prof_b)])
    assert 'E2EE seed note' in listing and 'Plain body with unicode caf\u00e9 \u4e2d\u6587.' in listing, 'B did not decrypt notes'
    assert 'RESOURCE secret.txt | secret attachment bytes' in listing, 'B did not decrypt attachment'
    print('ok  B decrypts notes and attachment')

    # 3. B adds a note with attachment and syncs encrypted; A pulls it.
    print('== edit on B, upload encrypted, pull on A ==')
    harness(['e2ee-add', winpath(prof_b), 'Note from B', 'Body from B plain ASCII.', 'b.txt', 'attachment from B'])
    harness(['e2ee-sync', winpath(prof_b), winpath(target), pw, '1', '0'])
    mk_hex2, decrypted2 = verify_encrypted_target(target, pw, True)
    assert mk_hex2 == mk_hex, 'master key changed unexpectedly'
    assert any('Note from B' in p for p in decrypted2.values()), 'B note missing on target'
    harness(['e2ee-sync', winpath(prof_a), winpath(target), pw, '1', '0'])
    listing_a = harness(['e2ee-list', winpath(prof_a)])
    assert 'Note from B' in listing_a and 'Body from B plain ASCII.' in listing_a, 'A did not pull B note'
    assert 'RESOURCE b.txt | attachment from B' in listing_a, 'A did not pull B attachment'
    print('ok  edits round-trip while encrypted')

    # 4. Wrong password is refused with a clear error and does not damage the target.
    print('== wrong password ==')
    log = harness(['e2ee-sync', winpath(prof_a), winpath(target), 'wrong password', '1', '0'], expect_ok=False)
    assert 'password' in log.lower() and 'encryption' in log.lower(), 'wrong password error is unclear: ' + log
    verify_encrypted_target(target, pw, True)
    print('ok  wrong password refused, target intact')

    # 5. Disable E2EE on A; target becomes plaintext; B can sync plain.
    print('== disable E2EE ==')
    harness(['e2ee-sync', winpath(prof_a), winpath(target), pw, '0', '0'])
    info = target_info(target)
    assert info['e2ee']['value'] is False and info['activeMasterKeyId']['value'] == '', 'info not updated on disable'
    verify_encrypted_target(target, pw, False)
    plain_items = target_items(target)
    assert any('E2EE seed note' in t for t in plain_items.values()), 'plaintext not restored on target'
    assert any('Note from B' in t for t in plain_items.values()), 'B note not restored plaintext'
    for name in os.listdir(os.path.join(target, '.resource')):
        assert not read_file(os.path.join(target, '.resource', name), True).startswith(b'JED01'), 'blob still encrypted'
    harness(['e2ee-list', winpath(prof_c)]) if False else None
    harness(['e2ee-sync', winpath(prof_c), winpath(target), pw, '0', '0'])
    listing_c = harness(['e2ee-list', winpath(prof_c)])
    assert 'E2EE seed note' in listing_c and 'Note from B' in listing_c, 'C cannot sync disabled target'
    print('ok  disable restores plaintext items, blobs and info.json')

    # 6. Pull a target created by the Python Joplin reference (native + legacy).
    print('== Joplin-format target created by Python ==')
    ref_target = os.path.join(tmp, 'refTarget')
    prof_d = os.path.join(tmp, 'D')
    ref_pw = 'joplin master password'
    ref_mk = secrets.token_hex(256)
    ref_key_id = secrets.token_hex(16)
    meta = make_joplin_target(ref_target, ref_pw, ref_mk, ref_key_id, legacy=False)
    harness(['e2ee-sync', winpath(prof_d), winpath(ref_target), ref_pw, '1', '0'])
    listing_d = harness(['e2ee-list', winpath(prof_d)])
    assert 'Joplin E2EE note' in listing_d, 'native Joplin note not pulled'
    assert 'Hello from Joplin E2EE.' in listing_d and 'caf\u00e9 \u4e2d\u6587' in listing_d, 'native body mismatch'
    assert 'Legacy SJCL note' in listing_d and 'AES-128-CCM fallback' in listing_d, 'legacy SJCL note not pulled'
    assert 'TAG Joplin E2EE note | work' in listing_d, 'tag link not pulled'
    assert 'RESOURCE data.txt | Joplin attachment bytes' in listing_d, 'Joplin attachment not pulled'
    # JopXP edit gets uploaded and Python reference decrypts it.
    harness(['e2ee-add', winpath(prof_d), 'Reply from JopXP', 'Written by JopXP.', '', ''])
    harness(['e2ee-sync', winpath(prof_d), winpath(ref_target), ref_pw, '1', '0'])
    mk_after, dec_after = verify_encrypted_target(ref_target, ref_pw, True)
    assert mk_after == ref_mk, 'JopXP should keep the Joplin master key'
    assert any('Reply from JopXP' in p for p in dec_after.values()), 'JopXP upload missing from Joplin-format target'
    print('ok  Joplin-format target pulls and pushes (native + legacy SJCL)')

    # 7. Legacy master key (method 4, SJCL CCM) created by Python.
    print('== legacy master key (method 4) ==')
    leg_target = os.path.join(tmp, 'legacyTarget')
    prof_e = os.path.join(tmp, 'E')
    leg_pw = 'legacy password'
    leg_mk = secrets.token_hex(256)
    leg_key_id = secrets.token_hex(16)
    make_joplin_target(leg_target, leg_pw, leg_mk, leg_key_id, legacy=True)
    harness(['e2ee-sync', winpath(prof_e), winpath(leg_target), leg_pw, '1', '0'])
    listing_e = harness(['e2ee-list', winpath(prof_e)])
    assert 'Joplin E2EE note' in listing_e and 'Legacy SJCL note' in listing_e, 'legacy master key target not decrypted'
    harness(['e2ee-add', winpath(prof_e), 'From JopXP legacy key', 'Uploaded with StringV1.', '', ''])
    harness(['e2ee-sync', winpath(prof_e), winpath(leg_target), leg_pw, '1', '0'])
    mk_l, dec_l = verify_encrypted_target(leg_target, leg_pw, True)
    assert any('From JopXP legacy key' in p for p in dec_l.values()), 'upload missing on legacy target'
    print('ok  legacy master key decrypted, new data written with KeyV1 settings')

    print('ALL E2EE SYNC TESTS PASSED')


if __name__ == '__main__':
    main()
