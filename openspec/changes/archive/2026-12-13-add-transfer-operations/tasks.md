# Implementation Tasks: Transfer operations

Do not start until this change is approved. Specs: `specs/transfer-operations/spec.md`, `specs/test-server/spec.md`.

## 1. Resume
- [x] 1.1 Range GET resume for downloads, including 200, 206, and 416 handling
- [x] 1.2 Skip completed parts on a retried chunked upload
- [x] 1.3 `--resume` / `--no-resume` (resume is the default)

## 2. Directory operations and sync
- [x] 2.1 PROPFIND list, MKCOL, DELETE, MOVE
- [x] 2.2 `sync push` and `sync pull` using size + mtime
- [x] 2.3 `--dry-run` and `--delete` (delete off unless asked)
- [x] 2.4 Ignore `.quicftp/` and refuse symlinks that leave the source root

## 3. Integrity
- [x] 3.1 Write and read `/files/.quicftp/sums/<path>` SHA-256 sidecars
- [x] 3.2 Verify on download before rename; `ChecksumMismatch` on failure
- [x] 3.3 `--checksum` and `--checksum-strict` for sync

## 4. Large objects and cancel
- [x] 4.1 Chunk PUT + manifest for files larger than chunk size (default 16 MiB)
- [x] 4.2 Parallel parts via curl_multi, bounded by `--transfers`
- [x] 4.3 `POST /files/.quicftp/uploads/<id>/complete` assembler in the Caddy image
- [x] 4.4 Cancel in-flight handles; `abort <id>` deletes the upload prefix

## 5. Operational UX
- [x] 5.1 `quicftp.json` remotes and `--config`
- [x] 5.2 Retry with backoff for transient errors only
- [x] 5.3 Progress rate and ETA; `--bwlimit`

## 6. Checks
- [x] 6.1 Unit tests for the sync planner, retry classifier, config parse, checksum, and manifest
- [x] 6.2 Integration coverage: Range resume, list/mkdir, dry-run sync, checksum mismatch, chunked upload assemble
