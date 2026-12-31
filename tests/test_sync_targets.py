#!/usr/bin/env python3
"""Tests for the S3, Dropbox and OneDrive sync targets against local fake servers.

The fake servers run on 127.0.0.1 over HTTP. The S3 server checks AWS SigV4
signatures with an independent implementation; the Dropbox and OneDrive servers
check the OAuth refresh-token exchange and the REST calls used by Joplin.
"""
import hashlib
import hmac
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_e2ee_sync as base

ROOT = base.ROOT
EXE = base.EXE
ENV = base.ENV


def harness(args, expect_ok=True, timeout=300):
    rc, log = base.run(['wine', EXE] + args, timeout=timeout)
    if expect_ok and rc != 0:
        print(log)
        raise AssertionError('harness failed: %r rc=%d' % (args, rc))
    return log


def winpath(p):
    return 'Z:' + os.path.abspath(p).replace('/', '\\')


def new_profile(name):
    d = tempfile.mkdtemp(prefix='jopxp-' + name + '-')
    return d


def start_server(handler_cls, *args):
    srv = ThreadingHTTPServer(('127.0.0.1', 0), handler_cls)
    srv.state = handler_cls.STATE(args)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv


def base_url(srv):
    return 'http://127.0.0.1:%d' % srv.server_address[1]


# --------------------------------------------------------------------- S3 fake

def aws_quote(s, safe='-_.~'):
    return urllib.parse.quote(s, safe=safe)


class S3Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    class STATE:
        def __init__(self, args):
            self.bucket, self.region, self.access, self.secret = args
            self.objects = {}
            self.requests = 0
            self.bad_signatures = 0
            self.list_pages = 0

    def log_message(self, *a):
        pass

    def _send(self, status, body=b'', headers=None, ctype='application/xml'):
        self.send_response(status)
        if body or status not in (204, 304):
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if body and self.command != 'HEAD':
            self.wfile.write(body)

    def _read_body(self):
        n = int(self.headers.get('Content-Length', '0') or 0)
        return self.rfile.read(n) if n else b''

    def _check_sig(self, body):
        st = self.server.state
        auth = self.headers.get('Authorization', '')
        if not auth.startswith('AWS4-HMAC-SHA256 '):
            return False
        parts = dict(p.strip().split('=', 1) for p in auth[len('AWS4-HMAC-SHA256 '):].split(','))
        cred = parts.get('Credential', '')
        signed = parts.get('SignedHeaders', '')
        sig = parts.get('Signature', '')
        cparts = cred.split('/')
        if len(cparts) != 5 or cparts[0] != st.access or cparts[2] != st.region or cparts[3] != 's3' or cparts[4] != 'aws4_request':
            return False
        date_stamp = cparts[1]
        raw_path, _, raw_query = self.path.partition('?')
        q = urllib.parse.parse_qsl(raw_query, keep_blank_values=True)
        canonical_query = '&'.join('%s=%s' % (aws_quote(k), aws_quote(v)) for k, v in sorted(q))
        canonical_uri = urllib.parse.quote(urllib.parse.unquote(raw_path), safe='/-_.~')
        hdrs = {}
        for name in signed.split(';'):
            hdrs[name] = self.headers.get(name, '').strip()
        canonical_headers = ''.join('%s:%s\n' % (n, hdrs[n]) for n in signed.split(';'))
        payload_hash = self.headers.get('x-amz-content-sha256', '')
        real_hash = hashlib.sha256(body).hexdigest()
        if payload_hash != real_hash:
            return False
        canonical = '\n'.join([self.command, canonical_uri, canonical_query, canonical_headers, signed, payload_hash])
        scope = '/'.join(['', date_stamp, st.region, 's3', 'aws4_request']).lstrip('/')
        string_to_sign = '\n'.join(['AWS4-HMAC-SHA256', self.headers.get('x-amz-date', ''), scope,
                                    hashlib.sha256(canonical.encode()).hexdigest()])
        k = ('AWS4' + st.secret).encode()
        for part in (date_stamp, st.region, 's3', 'aws4_request'):
            k = hmac.new(k, part.encode(), hashlib.sha256).digest()
        expect = hmac.new(k, string_to_sign.encode(), hashlib.sha256).hexdigest()
        return hmac.compare_digest(expect, sig)

    def _split_bucket(self):
        raw_path, _, raw_query = self.path.partition('?')
        rel = urllib.parse.unquote(raw_path).lstrip('/')
        seg = rel.split('/', 1)
        bucket = seg[0]
        key = seg[1] if len(seg) > 1 else ''
        return bucket, key, raw_query

    def _handle(self):
        self.server.state.requests += 1
        body = self._read_body()
        if not self._check_sig(body):
            self.server.state.bad_signatures += 1
            self._send(403, b'<?xml version="1.0"?><Error><Code>SignatureDoesNotMatch</Code><Message>bad signature</Message></Error>')
            return
        bucket, key, raw_query = self._split_bucket()
        st = self.server.state
        if bucket != st.bucket:
            self._send(404, b'<?xml version="1.0"?><Error><Code>NoSuchBucket</Code><Message>bucket</Message></Error>')
            return
        q = dict(urllib.parse.parse_qsl(raw_query, keep_blank_values=True))
        if self.command == 'GET' and q.get('list-type') == '2':
            st.list_pages += 1
            max_keys = min(int(q.get('max-keys', '1000')), 3)
            delim = q.get('delimiter', '')
            prefix = q.get('prefix', '')
            token = q.get('continuation-token', '')
            keys = sorted(k for k in st.objects if k.startswith(prefix))
            # With a delimiter, return root objects now and common prefixes once.
            root = [k for k in keys if delim == '' or '/' not in k[len(prefix):]]
            dirs = sorted(set(prefix + k[len(prefix):].split(delim)[0] + delim for k in keys if delim and delim in k[len(prefix):]))
            start = int(token[4:]) if token.startswith('tok:') else 0
            page = root[start:start + max_keys] if max_keys > 0 else []
            more = start + len(page) < len(root)
            out = ['<?xml version="1.0" encoding="UTF-8"?><ListBucketResult xmlns="http://s3.amazonaws.com/doc/2006-03-01/">']
            out.append('<Name>%s</Name><Prefix>%s</Prefix><KeyCount>%d</KeyCount><MaxKeys>%d</MaxKeys><IsTruncated>%s</IsTruncated>' %
                       (bucket, prefix, len(page), max_keys, 'true' if more else 'false'))
            if token:
                out.append('<ContinuationToken>%s</ContinuationToken>' % token)
            if more:
                out.append('<NextContinuationToken>tok:%d</NextContinuationToken>' % (start + len(page)))
            if start == 0:
                for d in dirs:
                    out.append('<CommonPrefixes><Prefix>%s</Prefix></CommonPrefixes>' % d)
            for k in page:
                data = st.objects[k]
                out.append('<Contents><Key>%s</Key><Size>%d</Size><LastModified>2026-01-01T00:00:00.000Z</LastModified></Contents>' % (k, len(data)))
            out.append('</ListBucketResult>')
            self._send(200, ''.join(out).encode())
            return
        if self.command == 'GET':
            if key in st.objects:
                self._send(200, st.objects[key], ctype='application/octet-stream')
            else:
                self._send(404, b'<?xml version="1.0"?><Error><Code>NoSuchKey</Code><Message>missing</Message></Error>')
            return
        if self.command == 'PUT':
            st.objects[key] = body
            self._send(200)
            return
        if self.command == 'DELETE':
            st.objects.pop(key, None)
            self._send(204)
            return
        self._send(405)

    do_GET = do_PUT = do_DELETE = do_HEAD = _handle


# ----------------------------------------------------------------- Dropbox fake

class DropboxHandler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    class STATE:
        def __init__(self, args):
            self.app_key, self.app_secret, self.refresh_token = args
            self.files = {}      # path -> bytes
            self.folders = {'/'}
            self.token_n = 0
            self.access = None
            self.refreshes = 0
            self.uploads = 0
            self.downloads = 0

    def log_message(self, *a):
        pass

    def _send(self, status, body=b'', ctype='application/json'):
        self.send_response(status)
        if body or status not in (204,):
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if body and self.command != 'HEAD':
            self.wfile.write(body)

    def _read_body(self):
        n = int(self.headers.get('Content-Length', '0') or 0)
        return self.rfile.read(n) if n else b''

    def _entries(self, path):
        base = path if path.endswith('/') else path + '/'
        out = []
        for f in sorted(self.server.state.files):
            if f.startswith(base) and '/' not in f[len(base):]:
                out.append({'.tag': 'file', 'name': f[len(base):], 'path_lower': f.lower(), 'path_display': f})
        for d in sorted(self.server.state.folders):
            if d != '/' and d.startswith(base) and '/' not in d[len(base):]:
                out.append({'.tag': 'folder', 'name': d[len(base):], 'path_lower': d.lower(), 'path_display': d})
        return out

    def _handle(self):
        st = self.server.state
        body = self._read_body()
        path = urllib.parse.urlsplit(self.path).path
        if path == '/oauth2/token':
            form = dict(urllib.parse.parse_qsl(body.decode()))
            if form.get('grant_type') != 'refresh_token' or form.get('refresh_token') != st.refresh_token or \
               form.get('client_id') != st.app_key or form.get('client_secret') != st.app_secret:
                self._send(400, json.dumps({'error': 'invalid_grant', 'error_description': 'bad grant'}).encode())
                return
            st.refreshes += 1
            st.token_n += 1
            st.access = 'dbx-access-%d' % st.token_n
            self._send(200, json.dumps({'access_token': st.access, 'token_type': 'bearer', 'expires_in': 14400}).encode())
            return
        if self.headers.get('Authorization') != 'Bearer %s' % st.access:
            self._send(401, json.dumps({'error_summary': 'expired_access_token/'}).encode())
            return
        if path == '/2/files/list_folder':
            arg = json.loads(body.decode())
            entries = self._entries(arg.get('path', ''))
            self._send(200, json.dumps({'entries': entries, 'cursor': 'c0', 'has_more': False}).encode())
        elif path == '/2/files/list_folder/continue':
            self._send(200, json.dumps({'entries': [], 'cursor': 'c0', 'has_more': False}).encode())
        elif path == '/2/files/download':
            arg = json.loads(self.headers.get('Dropbox-API-Arg', '{}'))
            p = arg.get('path', '')
            st.downloads += 1
            if p in st.files:
                self._send(200, st.files[p], ctype='application/octet-stream')
            else:
                self._send(409, json.dumps({'error_summary': 'path/not_found/', 'error': {'.tag': 'path', 'path': {'.tag': 'not_found'}}}).encode())
        elif path == '/2/files/upload':
            arg = json.loads(self.headers.get('Dropbox-API-Arg', '{}'))
            p = arg.get('path', '')
            parent = p.rsplit('/', 1)[0] or '/'
            if parent not in st.folders:
                self._send(409, json.dumps({'error_summary': 'path/not_found/'}).encode())
                return
            st.files[p] = body
            st.uploads += 1
            self._send(200, json.dumps({'name': p.rsplit('/', 1)[-1], 'path_display': p, 'size': len(body)}).encode())
        elif path == '/2/files/delete_v2':
            arg = json.loads(body.decode())
            p = arg.get('path', '')
            if p in st.files:
                del st.files[p]
                self._send(200, json.dumps({'metadata': {'.tag': 'file', 'name': p}}).encode())
            else:
                self._send(409, json.dumps({'error_summary': 'path_lookup/not_found/'}).encode())
        elif path == '/2/files/create_folder_v2':
            arg = json.loads(body.decode())
            p = arg.get('path', '')
            if p in st.folders:
                self._send(409, json.dumps({'error_summary': 'path/conflict/folder/'}).encode())
            else:
                st.folders.add(p)
                self._send(200, json.dumps({'metadata': {'.tag': 'folder', 'name': p.rsplit('/', 1)[-1]}}).encode())
        else:
            self._send(404, b'{}')

    do_POST = _handle
    do_GET = _handle


# ----------------------------------------------------------------- OneDrive fake

class OneDriveHandler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    class STATE:
        def __init__(self, args):
            self.client_id, self.client_secret, self.refresh_token = args
            self.files = {}      # rel (no leading slash) -> bytes
            self.folders = set()
            self.token_n = 0
            self.access = None
            self.refreshes = 0
            self.uploads = 0
            self.downloads = 0

    def log_message(self, *a):
        pass

    def _send(self, status, body=b'', ctype='application/json'):
        self.send_response(status)
        if body or status not in (204,):
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _read_body(self):
        n = int(self.headers.get('Content-Length', '0') or 0)
        return self.rfile.read(n) if n else b''

    def _error(self, status, code, msg):
        self._send(status, json.dumps({'error': {'code': code, 'message': msg}}).encode())

    def _handle(self):
        st = self.server.state
        body = self._read_body()
        u = urllib.parse.urlsplit(self.path)
        path = urllib.parse.unquote(u.path)
        if path == '/common/oauth2/v2.0/token':
            form = dict(urllib.parse.parse_qsl(body.decode()))
            ok = form.get('grant_type') == 'refresh_token' and form.get('refresh_token') == st.refresh_token and \
                 form.get('client_id') == st.client_id and (not st.client_secret or form.get('client_secret') == st.client_secret)
            if not ok:
                self._send(400, json.dumps({'error': 'invalid_grant', 'error_description': 'bad refresh token'}).encode())
                return
            st.refreshes += 1
            st.token_n += 1
            st.access = 'od-access-%d' % st.token_n
            self._send(200, json.dumps({'access_token': st.access, 'refresh_token': st.refresh_token,
                                        'expires_in': 3600, 'token_type': 'Bearer'}).encode())
            return
        if self.headers.get('Authorization') != 'Bearer %s' % st.access:
            self._error(401, 'InvalidAuthenticationToken', 'bad token')
            return
        if path == '/v1.0/me/drive' and self.command == 'GET':
            self._send(200, json.dumps({'id': 'drive123', 'driveType': 'personal'}).encode())
            return
        if path == '/v1.0/me/drives/drive123/special/approot' and self.command == 'GET':
            self._send(200, json.dumps({'name': 'Joplin', 'parentReference': {'path': '/drive/root:/Apps'}}).encode())
            return
        prefix = '/v1.0/drive/root:/Apps/Joplin'
        if not path.startswith(prefix):
            self._error(404, 'itemNotFound', 'no route')
            return
        rest = path[len(prefix):]
        if rest in ('', ':'):
            rest = ''
        if rest == ':/children' and self.command == 'GET':
            vals = []
            for rel in sorted(st.files):
                if '/' not in rel:
                    vals.append({'name': rel, 'file': {'mimeType': 'application/octet-stream'}, 'size': len(st.files[rel])})
            for rel in sorted(st.folders):
                if '/' not in rel:
                    vals.append({'name': rel, 'folder': {'childCount': 0}})
            self._send(200, json.dumps({'value': vals}).encode())
            return
        if rest == ':/children' and self.command == 'POST':
            arg = json.loads(body.decode())
            name = arg.get('name', '')
            if name in st.folders or name in st.files:
                self._error(409, 'nameAlreadyExists', 'exists')
                return
            st.folders.add(name)
            self._send(201, json.dumps({'name': name, 'folder': {}}).encode())
            return
        if rest.startswith('/'):
            rel = rest[1:]
            if rel.endswith(':/content'):
                rel = rel[:-len(':/content')]
                self._check_parent(st, rel)
                if self.command == 'GET':
                    st.downloads += 1
                    if rel in st.files:
                        self._send(200, st.files[rel], ctype='application/octet-stream')
                    else:
                        self._error(404, 'itemNotFound', 'missing')
                elif self.command == 'PUT':
                    if rel.rsplit('/', 1)[0] not in st.folders and '/' in rel:
                        self._error(404, 'itemNotFound', 'missing folder')
                        return
                    st.files[rel] = body
                    st.uploads += 1
                    self._send(200, json.dumps({'name': rel.rsplit('/', 1)[-1], 'size': len(body)}).encode())
                else:
                    self._error(405, 'notAllowed', 'method')
                return
            if rel.endswith(':/createUploadSession') and self.command == 'POST':
                rel = rel[:-len(':/createUploadSession')]
                self._check_parent(st, rel)
                self._send(200, json.dumps({'uploadUrl': base_url(self.server) + '/upload/' + urllib.parse.quote(rel, safe='')}).encode())
                return
            if self.command == 'DELETE':
                if rel in st.files:
                    del st.files[rel]
                    self._send(204)
                else:
                    self._error(404, 'itemNotFound', 'missing')
                return
        self._error(404, 'itemNotFound', 'no route')

    def _check_parent(self, st, rel):
        pass

    do_GET = do_POST = do_PUT = do_DELETE = do_HEAD = _handle


# --------------------------------------------------------------------- tests

def check_target(name, srv, args_a, args_b=None):
    a = new_profile(name + 'a')
    b = new_profile(name + 'b')
    try:
        log = harness(['target-test'] + args_a, expect_ok=True)
        assert 'test ok' in log, log
        # Push seed profile A.
        log = harness(['target-sync', winpath(a)] + args_a + ['seed=1'])
        assert 'notes=' in log and 'ERROR' not in log, log
        n_a = int(log.split('notes=')[1].split()[0])
        assert n_a >= 6, log
        # Pull into a fresh profile B.
        log = harness(['target-sync', winpath(b)] + args_a + ['seed=0'])
        assert 'ERROR' not in log, log
        n_b = int(log.split('notes=')[1].split()[0])
        assert n_b == n_a, (n_a, n_b, log)
        # Add an attachment note to B, then sync both profiles to get it on A.
        harness(['e2ee-add', winpath(b), 'Target test note', 'Body from profile B with attachment', 'blob.txt', 'target attachment data 12345'])
        log = harness(['target-sync', winpath(b)] + args_a + ['seed=0'])
        assert 'ERROR' not in log, log
        log = harness(['target-sync', winpath(a)] + (args_b or args_a) + ['seed=0'])
        assert 'ERROR' not in log, log
        listing = harness(['e2ee-list', winpath(a)])
        assert 'Target test note' in listing, listing
        assert 'target attachment data 12345' in listing, listing
        print('  %s: push/pull/add round trip OK (notes=%d)' % (name, n_a))
    finally:
        shutil.rmtree(a, ignore_errors=True)
        shutil.rmtree(b, ignore_errors=True)


def test_s3():
    print('[S3-compatible]')
    srv = start_server(S3Handler, 'joplin-test-bucket', 'eu-west-1', 'AKTEST123', 'S3SECRET/KEY+123')
    try:
        url = base_url(srv)
        dirs = []
        a = new_profile('s3a'); b = new_profile('s3b')
        args = ['target=s3', 'endpoint=' + url, 'bucket=joplin-test-bucket', 'region=eu-west-1',
                'access=AKTEST123', 'secret=S3SECRET/KEY+123', 'pathstyle=1', 'allowself=1']
        try:
            # Bucket starts empty; checkBase should pass (empty list).
            log = harness(['target-test'] + args)
            assert 'test ok' in log, log
            log = harness(['target-sync', winpath(a)] + args + ['seed=1'])
            assert 'ERROR' not in log, log
            n_a = int(log.split('notes=')[1].split()[0])
            assert n_a >= 6, log
            assert srv.state.bad_signatures == 0, 'SigV4 signature was rejected'
            # The fake server caps listings at 3 keys, so the client must follow continuation tokens.
            assert srv.state.list_pages >= 2, 'listing was not paginated'
            assert any(k == 'info.json' for k in srv.state.objects)
            # Pull into B.
            log = harness(['target-sync', winpath(b)] + args + ['seed=0'])
            assert 'ERROR' not in log, log
            assert int(log.split('notes=')[1].split()[0]) == n_a
            # New note with attachment on B, sync, pull on A.
            harness(['e2ee-add', winpath(b), 'S3 target note', 'Body from B', 's3.txt', 's3 attachment data'])
            harness(['target-sync', winpath(b)] + args + ['seed=0'])
            assert any(k.startswith('.resource/') for k in srv.state.objects), 'resource blob missing'
            harness(['target-sync', winpath(a)] + args + ['seed=0'])
            assert 'S3 target note' in harness(['e2ee-list', winpath(a)])
            assert 's3 attachment data' in harness(['e2ee-list', winpath(a)])
            # Enable E2EE on S3 from B, verify objects are encrypted, pull into A.
            pw = 's3 secret pw'
            harness(['e2ee-add', winpath(b), 'S3 secret title', 'TOP SECRET S3 BODY'])
            log = harness(['target-sync', winpath(b)] + args + ['e2ee=1', 'e2epass=' + pw, 'seed=0'])
            assert 'ERROR' not in log, log
            raw = b''.join(srv.state.objects.values())
            assert b'TOP SECRET S3 BODY' not in raw and b'S3 secret title' not in raw, 'E2EE data leaked to S3 in plain text'
            info = json.loads(srv.state.objects['info.json'])
            assert info['e2ee']['value'] is True
            log = harness(['target-sync', winpath(a)] + args + ['e2ee=1', 'e2epass=' + pw, 'seed=0'])
            assert 'ERROR' not in log, log
            assert 'S3 secret title' in harness(['e2ee-list', winpath(a)])
            # Wrong password is refused.
            log = harness(['target-sync', winpath(a)] + args + ['e2ee=1', 'e2epass=wrong', 'seed=0'], expect_ok=False)
            assert 'password' in log.lower() or 'encryption' in log.lower(), log
            print('  S3: SigV4 verified, attachments and E2EE round trip OK (requests=%d)' % srv.state.requests)
        finally:
            shutil.rmtree(a, ignore_errors=True); shutil.rmtree(b, ignore_errors=True)
    finally:
        srv.shutdown()


def test_dropbox():
    print('[Dropbox]')
    srv = start_server(DropboxHandler, 'app-key-1', 'app-secret-1', 'refresh-token-1')
    try:
        url = base_url(srv)
        args = ['target=dropbox', 'appkey=app-key-1', 'appsecret=app-secret-1', 'refresh=refresh-token-1',
                'api=' + url, 'content=' + url, 'oauth=' + url, 'allowself=1']
        check_target('dropbox', srv, args)
        st = srv.state
        assert st.refreshes >= 2 and st.uploads > 0 and st.downloads > 0, (st.refreshes, st.uploads, st.downloads)
        assert '/info.json' in st.files
        assert any(p.startswith('/.resource/') for p in st.files), 'resource blob missing'
    finally:
        srv.shutdown()


def test_onedrive():
    print('[OneDrive]')
    srv = start_server(OneDriveHandler, 'client-id-1', 'client-secret-1', 'od-refresh-1')
    try:
        url = base_url(srv)
        args = ['target=onedrive', 'clientid=client-id-1', 'clientsecret=client-secret-1', 'odrefresh=od-refresh-1',
                'graph=' + url, 'auth=' + url, 'allowself=1']
        check_target('onedrive', srv, args)
    finally:
        srv.shutdown()


def main():
    base.build()
    test_s3()
    test_dropbox()
    test_onedrive()
    print('ALL SYNC TARGET TESTS PASSED')


if __name__ == '__main__':
    main()
