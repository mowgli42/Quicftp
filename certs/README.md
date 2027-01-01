# Test certificates

No PEM files are stored in git (`certs/*.pem` is gitignored).

## Generate locally

From the repo root:

```bash
./scripts/gen-certs.sh
```

Writes a matching CA, server, and client pair under `certs/`. Re-running fails if `*-key.pem` already exist; use `./scripts/gen-certs.sh --force` to replace (e.g. after rotation).

Throwaway output (checkout artifacts):

```bash
./scripts/gen-certs.sh "${CHECKOUT_ARTIFACTS:-/tmp/quicftp-certs}"
```

Never print or commit key material.

## Exposed dev CA (commit cf119ab4, 2026-09-26)

Commit `cf119ab4` (not on `main`'s history) once contained `ca-key.pem`, `server-key.pem`, and `client-key.pem`, plus public certs chained to that CA. Those private keys must be treated as compromised. Committed `*-cert.pem` files were removed from the tree; generate a fresh pair locally.

**Where old keys might still live**

- Developer machines that still have `certs/*-key.pem` from before rotation.
- Clones or forks checked out at `cf119ab4`, or tooling that fetched blobs from that commit.
- README/API examples that reference `certs/client-*.pem` on disk after you run `./scripts/gen-certs.sh`.

**Not affected**

- `docker/caddy` test server uses Caddy `tls internal`, not repo PEMs.
- GitHub Actions integration tests use that Docker image, not `certs/`.

## Re-key a machine still using the old material

```bash
cd /path/to/Quicftp
git pull
./scripts/gen-certs.sh --force
```

Point clients at `./scripts/gen-certs.sh` output (`--ca-cert certs/ca-cert.pem`) or use `--insecure` only for local experiments. Reload any custom TLS server using the old server pair.

These certs are for local development only (`CN=localhost`). Do not reuse them in production.