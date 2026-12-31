#!/usr/bin/env python3
"""Tiny threaded WebDAV server for JopXP sync tests (Basic auth, PROPFIND depth 0/1)."""
import base64
import html
import os
import shutil
import sys
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.abspath(sys.argv[1])
PREFIX = '/dav/Joplin'
USER = 'jopxp'
PASSWORD = 'secret'
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8765

os.makedirs(ROOT, exist_ok=True)


def local_path(url_path):
    path = urllib.parse.unquote(urllib.parse.urlsplit(url_path).path)
    if path == PREFIX or path == PREFIX + '/':
        return ROOT, True
    if not path.startswith(PREFIX + '/'):
        return None, False
    rel = path[len(PREFIX) + 1:].rstrip('/')
    full = os.path.abspath(os.path.join(ROOT, rel))
    if not (full == ROOT or full.startswith(ROOT + os.sep)):
        return None, False
    return full, path.endswith('/') or os.path.isdir(full)


def href_for(full, is_dir):
    rel = os.path.relpath(full, ROOT)
    if rel == '.':
        url = PREFIX + '/'
    else:
        url = PREFIX + '/' + urllib.parse.quote(rel.replace(os.sep, '/'))
    if is_dir and not url.endswith('/'):
        url += '/'
    return url


def propfind_xml(full, depth):
    entries = [(full, os.path.isdir(full))]
    if depth != '0' and os.path.isdir(full):
        try:
            for name in sorted(os.listdir(full)):
                entries.append((os.path.join(full, name), os.path.isdir(os.path.join(full, name))))
        except OSError:
            pass
    parts = ['<?xml version="1.0" encoding="utf-8"?>', '<d:multistatus xmlns:d="DAV:">']
    for p, is_dir in entries:
        parts.append('<d:response>')
        parts.append('<d:href>%s</d:href>' % html.escape(href_for(p, is_dir)))
        parts.append('<d:propstat><d:prop>')
        if is_dir:
            parts.append('<d:resourcetype><d:collection/></d:resourcetype>')
        else:
            parts.append('<d:resourcetype/>')
            try:
                st = os.stat(p)
                import email.utils
                parts.append('<d:getlastmodified>%s</d:getlastmodified>' % email.utils.formatdate(st.st_mtime, usegmt=True))
                parts.append('<d:getcontentlength>%d</d:getcontentlength>' % st.st_size)
            except OSError:
                pass
        parts.append('</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>')
        parts.append('</d:response>')
    parts.append('</d:multistatus>')
    return '\n'.join(parts).encode('utf-8')


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        if os.environ.get('DAV_VERBOSE'):
            sys.stderr.write('%s - %s\n' % (self.address_string(), fmt % args))

    def _auth_ok(self):
        hdr = self.headers.get('Authorization', '')
        want = 'Basic ' + base64.b64encode((USER + ':' + PASSWORD).encode()).decode()
        return hdr == want

    def _send(self, code, body=b'', ctype='text/plain; charset=utf-8', extra=None):
        if isinstance(body, str):
            body = body.encode('utf-8')
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if body and self.command != 'HEAD':
            self.wfile.write(body)

    def _require_auth(self):
        if not self._auth_ok():
            self._send(401, 'auth required', extra={'WWW-Authenticate': 'Basic realm="Joplin"'})
            return False
        return True

    def _read_body(self):
        n = int(self.headers.get('Content-Length', '0') or '0')
        return self.rfile.read(n) if n > 0 else b''

    def do_PROPFIND(self):
        body = self._read_body()
        if not self._require_auth():
            return
        full, _ = local_path(self.path)
        if full is None or not os.path.exists(full):
            self._send(404, 'not found')
            return
        depth = self.headers.get('Depth', '1')
        xml = propfind_xml(full, depth)
        self._send(207, xml, 'application/xml; charset=utf-8')

    def do_GET(self):
        if not self._require_auth():
            return
        full, is_dir = local_path(self.path)
        if full is None or not os.path.exists(full) or is_dir:
            self._send(404, 'not found')
            return
        with open(full, 'rb') as f:
            data = f.read()
        self._send(200, data, 'application/octet-stream')

    def do_PUT(self):
        data = self._read_body()
        if not self._require_auth():
            return
        full, is_dir = local_path(self.path)
        if full is None or is_dir:
            self._send(409, 'conflict')
            return
        if not os.path.isdir(os.path.dirname(full)):
            self._send(409, 'parent collection missing')
            return
        existed = os.path.exists(full)
        with open(full, 'wb') as f:
            f.write(data)
        self._send(204 if existed else 201)

    def do_MKCOL(self):
        self._read_body()
        if not self._require_auth():
            return
        path = urllib.parse.urlsplit(self.path).path
        full, _ = local_path(path if path.endswith('/') else path + '/')
        if full is None:
            self._send(409, 'conflict')
            return
        if os.path.isdir(full):
            self._send(405, 'already exists')
            return
        parent = os.path.dirname(full)
        if not os.path.isdir(parent):
            self._send(409, 'parent collection missing')
            return
        os.mkdir(full)
        self._send(201)

    def do_DELETE(self):
        self._read_body()
        if not self._require_auth():
            return
        full, _ = local_path(self.path)
        if full is None or full == ROOT or not os.path.exists(full):
            self._send(404, 'not found')
            return
        if os.path.isdir(full):
            shutil.rmtree(full)
        else:
            os.remove(full)
        self._send(204)


def main():
    srv = ThreadingHTTPServer(('127.0.0.1', PORT), Handler)
    srv.daemon_threads = True
    print('WEBDAV_READY http://127.0.0.1:%d%s' % (PORT, PREFIX), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
