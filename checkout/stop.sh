#!/usr/bin/env bash
set -euo pipefail
: "${CHECKOUT_ARTIFACTS:?}"

if [[ -f "$CHECKOUT_ARTIFACTS/pids.txt" ]]; then
  while read -r pid; do
    [[ -n "$pid" ]] || continue
    kill "$pid" 2>/dev/null || true
  done <"$CHECKOUT_ARTIFACTS/pids.txt"
fi

if [[ -f "$CHECKOUT_ARTIFACTS/docker-container.txt" ]]; then
  cname="$(<"$CHECKOUT_ARTIFACTS/docker-container.txt")"
  docker rm -f "$cname" 2>/dev/null || true
fi