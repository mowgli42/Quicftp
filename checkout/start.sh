#!/usr/bin/env bash
# Quicftp is primarily a client library/CLI; the Caddy test server is optional (Docker).
# Nightly checkout smoke runs the unit test suite without starting a long-lived server.
set -euo pipefail
: "${CHECKOUT_ARTIFACTS:?}"
exit 0