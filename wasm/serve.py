#!/usr/bin/env python3
"""Static file server with the headers SharedArrayBuffer requires.

Emscripten's pthread support needs SharedArrayBuffer, which browsers only
expose to documents that are cross-origin isolated. Any host serving the port
must send these two headers.

Usage: wasm/serve.py <port> <directory>
"""

import http.server
import socketserver
import sys
from functools import partial


class IsolatedHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        super().end_headers()

    def log_message(self, fmt, *args):
        sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8099
    directory = sys.argv[2] if len(sys.argv) > 2 else "."
    handler = partial(IsolatedHandler, directory=directory)
    socketserver.TCPServer.allow_reuse_address = True
    with socketserver.TCPServer(("127.0.0.1", port), handler) as httpd:
        print(f"serving {directory} on http://127.0.0.1:{port} (cross-origin isolated)")
        httpd.serve_forever()


if __name__ == "__main__":
    main()
