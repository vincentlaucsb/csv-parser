"""Serve the assembled Pages directory with predictable WASM and module types."""

from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


class DocsHandler(SimpleHTTPRequestHandler):
    # Windows may register .mjs as text/plain, which browsers reject for ESM.
    extensions_map = {
        **SimpleHTTPRequestHandler.extensions_map,
        ".js": "text/javascript",
        ".mjs": "text/javascript",
        ".wasm": "application/wasm",
        ".webmanifest": "application/manifest+json",
    }


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[2] / "docs/html"
    if not (root / "javascript/playground.html").is_file():
        raise SystemExit("Build the JavaScript documentation before previewing it.")
    with ThreadingHTTPServer(("127.0.0.1", 4873), partial(DocsHandler, directory=root)) as server:
        print("Preview at http://127.0.0.1:4873/javascript/")
        server.serve_forever()
