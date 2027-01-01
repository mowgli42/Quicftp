#!/usr/bin/env bash
# Generate a fresh local CA plus server/client TLS material (openssl only).
# Private keys are never printed and must not be committed. Public certs may be
# committed after rotation — keys stay gitignored (certs/*-key.pem).
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
out_dir="${1:-${CERT_DIR:-$repo_root/certs}}"
out_dir="$(cd "$out_dir" 2>/dev/null && pwd || { mkdir -p "$out_dir" && cd "$out_dir" && pwd; })"

if ! command -v openssl >/dev/null 2>&1; then
  echo "openssl is required to generate certificates" >&2
  exit 2
fi

exec "$repo_root/certs/generate_certs.sh" "$out_dir"