## Context
The client speaks HTTP/3 to Caddy. Uploads are `PUT /files/<path>`. Downloads are `GET`. Parallelism is `curl_multi`. The server handler is `golang.org/x/net/webdav` plus a `file_server` for GET.

Stock WebDAV already does PROPFIND, MKCOL, DELETE, MOVE, and Range GET. It does not assemble byte ranges into an existing object, and a PUT replaces the whole file. Upload resume therefore cannot be `Content-Range` on the final path.

## Goals / Non-Goals
- Goals: resume, tree sync, checksums, chunked upload with cancel, and everyday CLI UX on the current server.
- Non-Goals: cloud provider APIs, bearer/OIDC/IAM auth, two-way sync, a custom QUIC stack, stream priority, 0-RTT, connection migration.

## Decisions

### Resume
- Download resume uses `Range: bytes=<local_size>-`. `206` appends to the partial file. `200` means the server ignored Range: truncate and start over. `416` plus a HEAD `Content-Length` equal to the local size means the file is already complete.
- A small file upload that fails is retried as a full PUT (WebDAV replace is idempotent).
- A chunked upload resumes by skipping parts that are already stored and match the manifest hash. State for an in-flight upload is the manifest under `.quicftp/uploads/<id>/`, not a second database.

### Directory sync
- List is PROPFIND `Depth: 1`. The client walks the tree. It does not send `Depth: infinity`.
- Sync is one-way: `push` (local → remote) or `pull` (remote → local).
- Comparison key is size + modification time. `--checksum` compares SHA-256 sidecars when both sides have one. A missing sidecar falls back to size + mtime and warns. `--checksum-strict` fails that pair instead of falling back.
- `--delete` is required before sync removes destination paths that are not in the source. Default sync never deletes.
- `--dry-run` prints the plan and performs no PUT, GET, DELETE, MKCOL, or MOVE.
- Sync ignores `.quicftp/` on both sides. It does not follow symlinks that resolve outside the source root.

### Integrity
- Hash is SHA-256.
- The sidecar is `PUT /files/.quicftp/sums/<remote-path>` with one line: `<hex> <size>`. Sibling `*.sha256` files are not used, so a user file with that suffix is not treated as metadata.
- Downloads write to a temporary name in the destination directory and rename into place only after the hash matches. On mismatch the temp file is removed and the result is `ChecksumMismatch`.
- Uploads write the sidecar after the object (or after assemble) succeeds.

### Large objects and cancel
- Files larger than the chunk size (default 16 MiB) upload as parts: `PUT /files/.quicftp/uploads/<id>/<index>` plus `manifest.json` (destination, total size, chunk size, per-chunk SHA-256, overall SHA-256).
- Part PUTs use the existing curl_multi batch, bounded by `--transfers` (default 4).
- Completion is `POST /files/.quicftp/uploads/<id>/complete`. The server concatenates parts in order, checks chunk hashes, writes the destination and the sum sidecar, then deletes the upload directory. The destination must be a relative path with no `..` and must not sit under `.quicftp/`.
- Cancel drops the in-flight curl handles and leaves parts in place so a later run can resume. `abort <id>` DELETEs that upload prefix.
- Objects under the chunk size stay a single PUT.

### Operational UX
- Config search: `--config`, then `./quicftp.json`, then `$XDG_CONFIG_HOME/quicftp/config.json` (default `~/.config/quicftp/config.json`).
- A remote entry stores `url`, optional `ca_cert`, `cert`, `key`, `insecure`, `transfers`, `chunk_size`, and `retries`. The positional server argument may be a remote name or a host URL, as today.
- Retry only transient failures: connection failure, timeout, TLS handshake reset, HTTP 408, 429, 500, 502, 503, 504. Backoff starts at 200 ms, doubles, caps at 10 s, with jitter. Default 5 attempts. No retry for other 4xx.
- Progress output adds bytes/sec and ETA from bytes remaining. `--bwlimit <bytes-per-sec>` sets both directions through the existing `set_bandwidth_limit` API.

### CLI surface this change adds
`ls`, `mkdir`, `rm`, `mv`, `sync push`, `sync pull`, `abort`, plus flags `--resume`/`--no-resume`, `--checksum`, `--checksum-strict`, `--dry-run`, `--delete`, `--chunk-size`, `--transfers`, `--retries`, `--config`, `--bwlimit`.

## Risks / Trade-offs
- Assemble is a new route, not stock WebDAV. Without it, chunked upload cannot become one object. The route is limited to the `.quicftp/uploads/` prefix.
- Size + mtime sync can miss same-size edits with a preserved mtime. `--checksum` is the correction; it is opt-in because it costs a sidecar read per file.
- PROPFIND XML parsing is the largest new client parser. Keep it to display name, collection flag, content length, and last modified.

## Migration Plan
No on-disk format exists yet. Implementing behind the new verbs leaves current `upload` / `download` behavior intact except that downloads of objects with a sum sidecar verify before rename.

## Open Questions
None for this change. Cloud backends and auth stay in `ARCHITECTURE_CLOUD_AND_AUTH.md` until a later change.
