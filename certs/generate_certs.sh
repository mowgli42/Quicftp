#!/usr/bin/env bash
# Generate test certificates for Quicftp development.
# Output stays under certs/ (gitignored *.pem). Never commit PEM files.

set -euo pipefail

FORCE=0
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_ARG=""

usage() {
  echo "Usage: $0 [--force] [output_dir]" >&2
  echo "  Refuses to overwrite existing *-key.pem unless --force." >&2
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --force) FORCE=1; shift ;;
    -h|--help) usage; exit 0 ;;
    -*) echo "unknown option: $1" >&2; usage; exit 2 ;;
    *)
      [[ -z "$OUT_ARG" ]] || { echo "extra argument: $1" >&2; exit 2; }
      OUT_ARG="$1"
      shift
      ;;
  esac
done

CERT_DIR="$(mkdir -p "${OUT_ARG:-${CERT_DIR:-$SCRIPT_DIR}}" && cd "${OUT_ARG:-${CERT_DIR:-$SCRIPT_DIR}}" && pwd)"
cd "$CERT_DIR"

for keyfile in ca-key.pem server-key.pem client-key.pem; do
  if [[ -f "$keyfile" && "$FORCE" -ne 1 ]]; then
    echo "Refusing to overwrite existing key: $CERT_DIR/$keyfile (pass --force to replace)" >&2
    exit 1
  fi
done

if [[ "$FORCE" -eq 1 ]]; then
  rm -f ca-key.pem server-key.pem client-key.pem \
    ca-cert.pem server-cert.pem client-cert.pem \
    server.csr client.csr ca-cert.srl
fi

echo "Generating local-only test certificates in $CERT_DIR ..."

openssl genrsa -out ca-key.pem 2048 2>/dev/null

openssl req -new -x509 -days 365 -key ca-key.pem -out ca-cert.pem \
    -subj "/C=US/ST=State/L=City/O=Quicftp/CN=Quicftp CA"

openssl genrsa -out server-key.pem 2048 2>/dev/null

openssl req -new -key server-key.pem -out server.csr \
    -subj "/C=US/ST=State/L=City/O=Quicftp/CN=localhost"

openssl x509 -req -days 365 -in server.csr -CA ca-cert.pem -CAkey ca-key.pem \
    -CAcreateserial -out server-cert.pem 2>/dev/null

openssl genrsa -out client-key.pem 2048 2>/dev/null

openssl req -new -key client-key.pem -out client.csr \
    -subj "/C=US/ST=State/L=City/O=Quicftp/CN=client"

openssl x509 -req -days 365 -in client.csr -CA ca-cert.pem -CAkey ca-key.pem \
    -CAcreateserial -out client-cert.pem 2>/dev/null

rm -f server.csr client.csr ca-cert.srl

echo "Done. Public certs: ca-cert.pem, server-cert.pem, client-cert.pem (private keys are local-only)."