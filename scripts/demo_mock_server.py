#!/usr/bin/env python3
"""Minimal HTTPS WebDAV-ish server for README demo screenshots (not production)."""
from __future__ import annotations

import hashlib
import os
import re
import ssl
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(os.environ["QUICFTP_DEMO_ROOT"])
PORT = int(os.environ.get("QUICFTP_DEMO_PORT", "8443"))


def files_path(url_path: str) -> Path:
    p = url_path
    if p.startswith("/files/"):
        p = p[len("/files/") :]
    elif p == "/files":
        p = ""
    p = p.lstrip("/")
    if ".." in p.split("/"):
        raise ValueError("bad path")
    return ROOT / p


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def _send(self, code: int, body: bytes = b"", content_type: str = "text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)

    def do_PUT(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        data = self.rfile.read(length) if length else b""
        path = files_path(self.path.split("?", 1)[0])
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        if not str(path).startswith(str(ROOT / ".quicftp")):
            # sidecar for user objects
            rel = path.relative_to(ROOT)
            if not str(rel).startswith(".quicftp"):
                sum_path = ROOT / ".quicftp" / "sums" / rel
                sum_path.parent.mkdir(parents=True, exist_ok=True)
                h = hashlib.sha256(data).hexdigest()
                sum_path.write_text(f"{h} {len(data)}\n")
        self._send(201, b"created")

    def do_GET(self):
        path = files_path(self.path.split("?", 1)[0])
        if not path.is_file():
            self._send(404, b"Not Found")
            return
        data = path.read_bytes()
        rng = self.headers.get("Range")
        if rng and rng.startswith("bytes="):
            start = int(rng.split("=", 1)[1].split("-", 1)[0] or 0)
            chunk = data[start:]
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(chunk)))
            self.send_header("Content-Range", f"bytes {start}-{len(data)-1}/{len(data)}")
            self.end_headers()
            self.wfile.write(chunk)
            return
        self._send(200, data, "application/octet-stream")

    def do_HEAD(self):
        path = files_path(self.path.split("?", 1)[0])
        if not path.is_file():
            self._send(404)
            return
        size = path.stat().st_size
        self.send_response(200)
        self.send_header("Content-Length", str(size))
        self.end_headers()

    def do_DELETE(self):
        path = files_path(self.path.split("?", 1)[0])
        if path.is_dir():
            import shutil

            shutil.rmtree(path, ignore_errors=True)
        elif path.exists():
            path.unlink()
        self._send(204)

    def do_MKCOL(self):
        path = files_path(self.path.split("?", 1)[0])
        path.mkdir(parents=True, exist_ok=True)
        self._send(201, b"created")

    def do_MOVE(self):
        src = files_path(self.path.split("?", 1)[0])
        dest_hdr = self.headers.get("Destination", "")
        # Destination may be absolute URL
        m = re.search(r"/files/(.*)$", dest_hdr)
        if not m:
            self._send(400, b"bad destination")
            return
        dest = files_path("/files/" + m.group(1))
        dest.parent.mkdir(parents=True, exist_ok=True)
        src.rename(dest)
        self._send(201, b"moved")

    def do_PROPFIND(self):
        url = self.path.split("?", 1)[0]
        length = int(self.headers.get("Content-Length", "0") or 0)
        if length:
            self.rfile.read(length)
        base = files_path(url)
        if not base.exists():
            base.mkdir(parents=True, exist_ok=True)
        entries = []
        # self
        href = url if url.endswith("/") else url + "/"
        entries.append(self._resp(href, True, 0))
        if base.is_dir():
            for child in sorted(base.iterdir()):
                if child.name == ".quicftp":
                    continue
                rel = child.relative_to(ROOT).as_posix()
                chref = f"/files/{rel}" + ("/" if child.is_dir() else "")
                entries.append(
                    self._resp(chref, child.is_dir(), child.stat().st_size if child.is_file() else 0)
                )
        body = (
            '<?xml version="1.0"?><d:multistatus xmlns:d="DAV:">'
            + "".join(entries)
            + "</d:multistatus>"
        ).encode()
        self._send(207, body, "application/xml")

    def do_POST(self):
        # assemble complete
        m = re.match(r"^/files/\.quicftp/uploads/([^/]+)/complete/?$", self.path)
        length = int(self.headers.get("Content-Length", "0") or 0)
        if length:
            self.rfile.read(length)
        if not m:
            self._send(404, b"not found")
            return
        import json
        import shutil

        udir = ROOT / ".quicftp" / "uploads" / m.group(1)
        man = json.loads((udir / "manifest.json").read_text())
        dest = ROOT / man["destination"]
        dest.parent.mkdir(parents=True, exist_ok=True)
        h = hashlib.sha256()
        with dest.open("wb") as out:
            for i, expect in enumerate(man["chunk_sha256"]):
                data = (udir / str(i)).read_bytes()
                if hashlib.sha256(data).hexdigest() != expect:
                    self._send(400, b"hash mismatch")
                    return
                out.write(data)
                h.update(data)
        if h.hexdigest() != man["overall_sha256"]:
            self._send(400, b"overall mismatch")
            return
        sum_path = ROOT / ".quicftp" / "sums" / man["destination"]
        sum_path.parent.mkdir(parents=True, exist_ok=True)
        sum_path.write_text(f'{man["overall_sha256"]} {dest.stat().st_size}\n')
        shutil.rmtree(udir, ignore_errors=True)
        self._send(200, b"ok")

    @staticmethod
    def _resp(href: str, collection: bool, size: int) -> str:
        rt = "<d:collection/>" if collection else ""
        return (
            f"<d:response><d:href>{href}</d:href><d:propstat><d:prop>"
            f"<d:resourcetype>{rt}</d:resourcetype>"
            f"<d:getcontentlength>{size}</d:getcontentlength>"
            f"<d:getlastmodified>Mon, 01 Jan 2024 00:00:00 GMT</d:getlastmodified>"
            f"</d:prop></d:propstat></d:response>"
        )


def main():
    ROOT.mkdir(parents=True, exist_ok=True)
    cert = Path(tempfile.gettempdir()) / "quicftp-demo-cert.pem"
    key = Path(tempfile.gettempdir()) / "quicftp-demo-key.pem"
    if not cert.exists():
        os.system(
            f'openssl req -x509 -newkey rsa:2048 -keyout {key} -out {cert} '
            f'-days 1 -nodes -subj "/CN=localhost" >/dev/null 2>&1'
        )
    httpd = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(certfile=str(cert), keyfile=str(key))
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    print(f"demo server https://127.0.0.1:{PORT} root={ROOT}", flush=True)
    httpd.serve_forever()


if __name__ == "__main__":
    main()
