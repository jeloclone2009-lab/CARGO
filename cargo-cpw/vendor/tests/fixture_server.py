#!/usr/bin/env python3
"""Local HTTP fixture server for the Logistics network tests.

Endpoints:
  /hello     -> 200 "hello logistics"            (Content-Length framing)
  /echo      -> 200 body of the POST request     (echoes request body)
  /redirect  -> 302 to /after                    (Location + 200 "after redirect")
  /after     -> 200 "after redirect"
  /chunked   -> 200 chunked "chunk one and chunk two"
"""
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def _send(self, code, body, ctype="text/plain", extra=None):
        data = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        if extra:
            for k, v in extra:
                self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/hello":
            self._send(200, "hello logistics")
        elif self.path == "/redirect":
            self._send(302, "", extra=[("Location", "/after")])
        elif self.path == "/after":
            self._send(200, "after redirect")
        elif self.path == "/chunked":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for part in (b"chunk one ", b"and chunk two"):
                self.wfile.write(f"{len(part):x}\r\n".encode() + part + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
        else:
            self._send(404, "not found")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(n)
        if self.path == "/echo":
            self._send(200, body.decode(errors="replace"))
        else:
            self._send(404, "not found")

    def do_HEAD(self):
        self._send(200, "")


def main():
    port = int(sys.argv[1])
    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    srv.serve_forever()


if __name__ == "__main__":
    main()
