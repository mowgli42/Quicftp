# Change: add-qfc-interactive

## Why
Flag-only `quicftpclient` is expert-shaped. Users need a short guided path that picks local folder, destination, and transfer scope without memorizing argv.

## What Changes
- Ship CLI binary name **`qfc`** (QuicFiletransferClient); keep `quicftpclient` as a compatibility alias.
- When invoked with **no arguments**, enter interactive mode (TTY prompts with bracketed defaults).
- Prompt flow: remote → local folder → destination → all files | sync | individual file(s) → confirm → transfer with progress.
- On path miss, offer ranked “Did you mean?” picks.
- After a run: **another transfer** or **quit** (no feedback survey).
- Flag-driven scripting unchanged when args are present.

## Impact
- Affected specs: new `cli-interactive`
- Affected code: CLI binary targets, interactive prompt module, ops path-suggest helper, README/AGENTS vocabulary
