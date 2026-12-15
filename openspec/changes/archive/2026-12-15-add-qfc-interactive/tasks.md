## 1. Binary and entry
- [x] 1.1 Build/install `qfc` as primary CLI; keep `quicftpclient` alias for scripts/CI
- [x] 1.2 No-args (and `--interactive`) enter interactive mode; other argv keeps flag CLI

## 2. Interactive session
- [x] 2.1 Prompts: remote, local folder, destination, scope (all / sync / individual)
- [x] 2.2 Defaults in brackets; Enter accepts default
- [x] 2.3 Confirm plan; run with progress (rate + ETA)
- [x] 2.4 Path miss → ranked suggestions; transfer errors with code/HTTP/detail
- [x] 2.5 Post-run: another transfer or quit (no feedback ask)

## 3. Specs and docs
- [x] 3.1 Spec delta for `cli-interactive`
- [x] 3.2 README + AGENTS: `qfc` vocabulary and interactive usage
- [x] 3.3 Unit test for path suggestion ranking
