# Change: Transfer operations (resume, sync, integrity, large objects, UX)

## Why
quicftpclient can PUT and GET named files through Caddy WebDAV over HTTP/3. That is not enough to move trees into and out of a server the way rclone or rsync users expect. Interrupted transfers restart, there is no directory sync, completed bytes are not verified, large files are a single PUT, and there is no saved remote, retry, or ETA.

Cloud object backends and non-certificate auth are real gaps too. They need a different remote adapter and credential model, so they are described in `ARCHITECTURE_CLOUD_AND_AUTH.md` and are out of this change.

## What Changes
- Add a `transfer-operations` capability for the self-hosted `/files/` WebDAV target. These are items 1, 2, 3, 6, and 7 from the gap review (resume, directory sync, integrity, large objects, operational UX):
  - Resume interrupted downloads (HTTP Range) and interrupted large uploads (completed chunks are not sent again).
  - Directory operations and one-way sync: list, mkdir, delete, move, `sync push`, `sync pull`, dry-run, optional delete.
  - SHA-256 integrity via a `.quicftp/sums/` sidecar, verified before a download is published into place.
  - Large-object upload: fixed-size chunks, parallel PUT, manifest, server assemble, cancel/abort.
  - Operational UX: remote config file, retries with backoff, transfer rate and ETA, CLI bandwidth limit.
- Extend the test server contract so Range GET, PROPFIND, MKCOL, DELETE, and MOVE stay available, and add one assemble route for chunked uploads.

## Impact
- Affected specs: new `transfer-operations`; `test-server` (added requirements only).
- Affected code when implemented: `quicftp_client.h`, `quicftp_client.cc`, `quicftpclient-cli.cc`, `docker/caddy/`, `tests/`, `scripts/integration_test.sh`.
- Unchanged: root `AGENTS.md`, `openspec/specs/file-transfer/spec.md` (transport requirements already recorded there). This change does not implement them and does not rewrite them.
- Out of scope: S3/GCS/Azure/B2 adapters, API keys, IAM, OAuth. See `ARCHITECTURE_CLOUD_AND_AUTH.md`.
