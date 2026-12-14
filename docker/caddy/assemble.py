#!/usr/bin/env python3
"""Assemble chunked quicftp uploads. Listens on 127.0.0.1:9999."""
from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import traceback
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(os.environ.get("QUICFTP_FILES_ROOT", "/data/files"))
UPLOADS = ROOT / ".quicftp" / "uploads"
SUMS = ROOT / ".quicftp" / "sums"

ID_RE = re.compile(r"^[0-9a-fA-F]+$")


def safe_dest(dest: str) -> bool:
    if not dest or dest.startswith("/") or ".." in dest.split("/"):
        return False
    parts = dest.split("/")
    if parts and parts[0] == ".quicftp":
        return False
    return True


def assemble(upload_id: str) -> tuple[int, str]:
    if not ID_RE.match(upload_id):
        return 400, "invalid id"
    udir = UPLOADS / upload_id
    man_path = udir / "manifest.json"
    if not man_path.is_file():
        return 404, "unknown upload"
    man = json.loads(man_path.read_text())
    dest = man.get("destination", "")
    if not safe_dest(dest):
        return 400, "unsafe destination"
    chunks = man.get("chunk_sha256") or []
    overall = man.get("overall_sha256", "")
    out_path = ROOT / dest
    out_path.parent.mkdir(parents=True, exist_ok=True)
    h_all = hashlib.sha256()
    tmp = out_path.with_suffix(out_path.suffix + ".quicftp.assembling")
    with tmp.open("wb") as out:
        for i, expect in enumerate(chunks):
            part = udir / str(i)
            if not part.is_file():
                tmp.unlink(missing_ok=True)
                return 400, f"missing part {i}"
            data = part.read_bytes()
            got = hashlib.sha256(data).hexdigest()
            if got != expect:
                tmp.unlink(missing_ok=True)
                return 400, f"part {i} hash mismatch"
            out.write(data)
            h_all.update(data)
    if h_all.hexdigest() != overall:
        tmp.unlink(missing_ok=True)
        return 400, "overall hash mismatch"
    tmp.replace(out_path)
    size = out_path.stat().st_size
    sum_path = SUMS / dest
    sum_path.parent.mkdir(parents=True, exist_ok=True)
    sum_path.write_text(f"{overall} {size}\n")
    shutil.rmtree(udir, ignore_errors=True)
    return 200, "ok"


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt: str, *args) -> None:
        print("[assemble]", fmt % args)

    def do_POST(self) -> None:
        # /files/.quicftp/uploads/<id>/complete
        m = re.match(r"^/files/\.quicftp/uploads/([^/]+)/complete/?$", self.path)
        if not m:
            self.send_response(404)
            self.end_headers()
            self.wfile.write(b"not found")
            return
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length:
            self.rfile.read(length)
        try:
            code, msg = assemble(m.group(1))
        except Exception:
            traceback.print_exc()
            code, msg = 500, "internal error"
        body = msg.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main() -> None:
    UPLOADS.mkdir(parents=True, exist_ok=True)
    SUMS.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer(("127.0.0.1", 9999), Handler)
    print("[assemble] listening on 127.0.0.1:9999 root=", ROOT)
    server.serve_forever()


if __name__ == "__main__":
    main()
