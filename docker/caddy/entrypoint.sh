#!/bin/sh
set -e
python3 /usr/local/bin/quicftp-assemble.py &
exec caddy run --config /etc/caddy/Caddyfile --adapter caddyfile
