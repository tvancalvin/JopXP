#!/usr/bin/env python3
"""Mock Joplin Server REST API for JopXP sync tests.

Implements the subset of the Joplin Server API that the JopXP Joplin Server
target uses:

  POST   /api/sessions
  GET    /api/items/root:/:/children?limit=..&cursor=..
  GET    /api/items/root:/<name>:/content
  PUT    /api/items/root:/<name>:/content
  DELETE /api/items/root:/<name>:

Usage: test_sync_joplinserver.py <port>
Prints "JOPLIN_SERVER_READY http://127.0.0.1:<port>" on stdout.
State can be inspected with GET /__debug/items for the test driver.
"""
import base64
import json
import sys
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

EMAIL = "jopxp@example.com"
PASSWORD = "secret-pass"
PAGE_SIZE = 7  # small pages force the client to follow cursors
EXPIRE_ONCE = True

lock = threading.Lock()
state = {
    "items": {},          # name -> bytes
    "tokens": set(),
    "next_token": 0,
    "expired_once": False,
}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def _send(self, code, body, content_type="application/json"):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _json(self, code, obj):
        self._send(code, json.dumps(obj))

    def _read_body(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        return self.rfile.read(n) if n > 0 else b""

    def _auth(self):
        token = self.headers.get("X-API-AUTH", "")
        with lock:
            return token in state["tokens"]

    def _item_and_link(self, path):
        # path begins with /api/items/
        rest = path[len("/api/items/"):]
        if not rest.startswith("root:/"):
            return None, None
        rest = rest[len("root:"):]  # /<name>:/content  or /<name>:
        close = rest.find(":", 1)
        if close < 0:
            return None, None
        name = urllib.parse.unquote(rest[1:close])
        link = rest[close + 1:].strip("/")
        return name, link

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        if path == "/__debug/items":
            with lock:
                out = {name: base64.b64encode(data).decode("ascii") for name, data in state["items"].items()}
            return self._json(200, out)
        if path == "/api/items/root:/:/children":
            if not self._auth():
                return self._json(403, {"error": "Your session has expired. Please login again."})
            # Simulate an expired session once, to test the client's re-login retry.
            with lock:
                if EXPIRE_ONCE and not state["expired_once"]:
                    state["expired_once"] = True
                    state["tokens"].clear()
                    return self._json(403, {"error": "Your session has expired. Please login again."})
            limit = int((qs.get("limit") or ["100"])[0])
            limit = max(1, min(limit, PAGE_SIZE))
            cursor = (qs.get("cursor") or [""])[0]
            offset = 0
            if cursor:
                try:
                    cursor_json = base64.b64decode(cursor.encode("ascii")).decode("utf-8")
                    offset = int(json.loads(cursor_json).get("offset", 0))
                except Exception:
                    return self._json(400, {"error": "Invalid cursor"})
            with lock:
                names = sorted(state["items"].keys())
            page = names[offset:offset + limit]
            has_more = offset + limit < len(names)
            next_cursor = None
            if has_more:
                raw = json.dumps({"offset": offset + limit}).encode("utf-8")
                next_cursor = base64.b64encode(raw).decode("ascii")
            items = []
            for name in page:
                data = state["items"][name]
                items.append({
                    "name": name,
                    "updated_time": 1,
                    "jop_type": 1 if name.endswith(".md") else 0,
                    "content_size": len(data),
                })
            return self._json(200, {"items": items, "has_more": has_more, "cursor": next_cursor})
        name, link = self._item_and_link(path)
        if name is not None and link == "content":
            if not self._auth():
                return self._json(403, {"error": "Your session has expired. Please login again."})
            with lock:
                data = state["items"].get(name)
            if data is None:
                return self._json(404, {"error": "Not found: %s" % name})
            ctype = "application/octet-stream"
            if name.endswith(".md"):
                ctype = "text/plain; charset=utf-8"
            return self._send(200, data, ctype)
        return self._json(404, {"error": "Not found"})

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        body = self._read_body()
        if path == "/api/sessions":
            try:
                fields = json.loads(body.decode("utf-8") or "{}")
            except Exception:
                return self._json(400, {"error": "Invalid JSON"})
            if fields.get("email") != EMAIL or fields.get("password") != PASSWORD:
                return self._json(401, {"error": "Invalid username or password"})
            with lock:
                state["next_token"] += 1
                token = "session-%d" % state["next_token"]
                state["tokens"].add(token)
            return self._json(200, {"id": token, "user_id": "user-1"})
        return self._json(404, {"error": "Not found"})

    def do_PUT(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        data = self._read_body()
        name, link = self._item_and_link(path)
        if name is not None and link == "content":
            if not self._auth():
                return self._json(403, {"error": "Your session has expired. Please login again."})
            if not name:
                return self._json(400, {"error": "Item name is empty"})
            with lock:
                state["items"][name] = data
            return self._json(200, {"item": {"name": name, "content_size": len(data)}})
        return self._json(404, {"error": "Not found"})

    def do_DELETE(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        name, link = self._item_and_link(path)
        if name is not None and link == "":
            if not self._auth():
                return self._json(403, {"error": "Your session has expired. Please login again."})
            with lock:
                state["items"].pop(name, None)
            # Joplin Server treats a missing item as a successful no-op delete.
            return self._json(200, None)
        return self._json(404, {"error": "Not found"})


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18766
    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    srv.daemon_threads = True
    print("JOPLIN_SERVER_READY http://127.0.0.1:%d" % port, flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()


if __name__ == "__main__":
    main()
