#!/usr/bin/env bash
# Generate a fresh local CA plus server/client TLS material (openssl only).
# All PEM output is gitignored under certs/*.pem — nothing is committed.
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"

if ! command -v openssl >/dev/null 2>&1; then
  echo "openssl is required to generate certificates" >&2
  exit 2
fi

exec "$repo_root/certs/generate_certs.sh" "$@"