#!/usr/bin/env bash
set -euo pipefail
: "${CHECKOUT_ARTIFACTS:?}"
mkdir -p "$CHECKOUT_ARTIFACTS"

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo_root"

# Fast idempotent build + unit tests (under ~5 min on laptop hardware).
if [[ ! -d build ]]; then
  mkdir -p build
fi
cmake -S . -B build -DCMAKE_CXX_COMPILER=g++ -DBUILD_TESTING=ON
cmake --build build -j"$(nproc 2>/dev/null || echo 2)"
ctest --test-dir build --output-on-failure

# Minimal CLI sanity (no network).
./build/qfc --version | grep -q .
./build/qfc --help 2>&1 | grep -q 'Usage'

echo "smoke ok" >"$CHECKOUT_ARTIFACTS/smoke.ok"