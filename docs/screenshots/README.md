# CLI screenshots

Rendered from real `quicftpclient` output against `scripts/demo_mock_server.py`.

Regenerate:

```bash
export QUICFTP_DEMO_ROOT=$(mktemp -d) QUICFTP_DEMO_PORT=8443
python3 scripts/demo_mock_server.py &
# capture command transcripts piped to:
#   python3 scripts/render_terminal_png.py --title "..." docs/screenshots/NN-name.png
```
