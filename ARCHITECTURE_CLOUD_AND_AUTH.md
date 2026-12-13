# Architecture review: cloud backends and auth

Status: approach only. Not part of `openspec/changes/add-transfer-operations`. No beads for this work until a later change.

The transfer-operations change stays on Caddy WebDAV at `/files/`. Cloud buckets and non-certificate login do not fit that server. This note is how to add them later without rewriting sync, resume, or checksums.

## Recommendation

Keep one sync planner. Put provider differences behind a small remote interface. Ship the WebDAV adapter first (the open change). Add a credential hook when the first cloud adapter starts. Implement S3 first among cloud backends, because multipart upload and Range GET match the chunk and resume model already specified.

Do not require HTTP/3 for cloud adapters. Amazon S3, Google Cloud Storage, and Azure Blob Storage terminate public APIs on HTTP/1.1 or HTTP/2. QUIC remains the advantage for the self-hosted Caddy path and for any later endpoint that actually offers HTTP/3.

## Remote interface

The planner should call the adapter, not libcurl and not an S3 SDK.

| Operation | WebDAV (this change) | Later cloud adapter |
| --- | --- | --- |
| stat / list | PROPFIND `Depth: 1` | ListObjects / list API, paged |
| get range | GET `Range` | GET `Range` |
| put small | PUT | PUT |
| put part / complete | `.quicftp/uploads` + POST complete | native multipart / resumable / block APIs |
| checksum | `.quicftp/sums/<path>` | provider checksum where it exists (S3 checksum header, GCS CRC32C); otherwise the same sidecar if the bucket allows that key prefix |
| mkdir / move / delete | MKCOL / MOVE / DELETE | prefix keys; copy+delete where the API has no rename |

Config gains a `type` field: `webdav` now; `s3`, `gcs`, or `azure` only when that adapter exists. The planner rules stay shared: one-way push/pull, `--dry-run`, `--delete` off by default, `--checksum`, ignore the metadata prefix, no symlink escape.

## Auth

Self-hosted access stays mutual TLS and a CA bundle. That already works and matches Caddy `tls internal` in development.

Cloud credentials stay out of the repo and out of committed config. A remote entry may name an environment variable or a `credential_process` command. It must not contain a secret value. `--insecure` stays a development escape for the WebDAV TLS check, not a cloud default.

When an adapter is built:

- S3: use the AWS SDK credential chain (environment, profile, role). Sign with that SDK. A hand-rolled SigV4 is the wrong place to save a dependency.
- GCS: Application Default Credentials or an external JSON key path. Prefer workload identity where the process already has it.
- Azure: the default Azure credential chain (environment, managed identity, CLI).
- Refresh: on HTTP 401, refresh once and retry the request once. Do not loop.

The client needs one hook the WebDAV adapter can ignore and cloud adapters can use: a callback that supplies `Authorization` (and any provider-specific headers) per request. The same hook is how a future Caddy OIDC front door would work (`Bearer` tokens). It does not replace client certificates for the current server.

## What not to build yet

- A second sync implementation per provider.
- Two-way sync. The open change is push and pull only; bisync has its own conflict rules and should be a separate change if it is ever needed.
- HTTP/3-only cloud support, or a gateway that re-wraps S3 in QUIC just so the client can stay on one transport.
- Storing long-lived cloud keys in `quicftp.json`.

## When this starts

Open a new OpenSpec change per adapter. Suggested order: credential hook and `type` field, then S3 (multipart + Range), then GCS or Azure if a real target needs them. Each adapter must pass the same planner tests as WebDAV: dry-run, no delete by default, checksum match skips a transfer, failed checksum does not publish a partial file.
