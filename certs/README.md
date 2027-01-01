# Test certificates

Private keys are **not** stored in git (see `.gitignore`: `certs/*-key.pem`).

## Generate (or rotate) locally

From the repo root:

```bash
./scripts/gen-certs.sh
```

That writes a new CA, server, and client key pair under `certs/`. Keys stay gitignored; only public `*-cert.pem` files are suitable to commit when you intentionally rotate the dev CA.

To generate throwaway material elsewhere (e.g. checkout artifacts):

```bash
./scripts/gen-certs.sh "${CHECKOUT_ARTIFACTS:-/tmp/quicftp-certs}"
```

Never print or commit `*-key.pem` files.

## December 2025 key exposure

Commit `cf119ab4` (not on `main`'s history) once contained `ca-key.pem`, `server-key.pem`, and `client-key.pem` paired with the old dev CA now removed from `main`. Treat any copy of those private keys as compromised.

**Where old keys might still live**

- Developer machines that ran `./certs/generate_certs.sh` before rotation and still have `certs/*-key.pem` from the previous CA.
- Any clone or fork checked out at `cf119ab4`, or tooling that fetched blobs from that commit.
- README/API examples that reference `certs/client-key.pem` on disk (paths are local-only).

**Not affected**

- `docker/caddy` test server uses Caddy `tls internal`, not these PEMs.
- GitHub Actions integration tests use the Docker image above, not the repo `certs/` tree.

## Re-key a environment still using the old material

On each machine or workspace that used the pre-rotation dev CA:

```bash
cd /path/to/Quicftp
git pull
rm -f certs/*-key.pem certs/*-cert.pem
./scripts/gen-certs.sh
```

Point clients at the new trust anchor (`--ca-cert certs/ca-cert.pem`) or use `--insecure` only for local experiments. Reload any custom TLS server that was configured with the old `server-cert.pem` / `server-key.pem` pair.

These certs are for local development only (`CN=localhost`). Do not reuse them in production.