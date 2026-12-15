# cli-interactive Specification

## Purpose
Guided interactive CLI for qfc (QuicFiletransferClient): defaults-first prompts, path recovery, progress, and another-transfer/quit loop.

## Requirements

### Requirement: qfc binary name
The project SHALL provide a CLI binary named `qfc` (QuicFiletransferClient). A `quicftpclient` binary MAY remain as a compatibility alias that behaves identically.

#### Scenario: qfc is the interactive-facing command
- **WHEN** a user installs the client
- **THEN** the `qfc` executable SHALL be available
- **THEN** invoking `qfc` with no arguments SHALL start interactive mode when stdin is a TTY (or prompts are otherwise available)

### Requirement: No-args interactive entry
When `qfc` (or the alias) is invoked with no positional command arguments, the CLI SHALL enter interactive mode instead of printing usage and exiting with failure.

#### Scenario: Bare invoke
- **WHEN** the user runs `qfc` with no arguments
- **THEN** the CLI SHALL start an interactive session
- **THEN** the CLI SHALL NOT require memorizing upload/download flag syntax for that session

#### Scenario: Flag mode preserved
- **WHEN** the user runs `qfc <server> <command> …` with arguments
- **THEN** behavior SHALL match the existing non-interactive CLI contract

### Requirement: Guided transfer prompts with defaults
Interactive mode SHALL prompt for remote, local folder, destination folder, and transfer scope. Each prompt SHALL show a bracketed default that Enter accepts.

#### Scenario: Scope choices
- **WHEN** the user reaches the scope prompt
- **THEN** choices SHALL include all files in the local folder, one-way sync, and individual file(s)
- **THEN** the default SHALL be all files unless a remembered prior scope exists

### Requirement: Misspelled path recovery
When a typed local or remote path does not exist, interactive mode SHALL offer ranked near-match suggestions from the current listing and allow the user to pick one, type another path, or cancel.

#### Scenario: Typo in destination
- **WHEN** the user enters a destination path that is not found
- **THEN** the CLI SHALL list close matches (Did you mean?)
- **THEN** choosing a match SHALL continue the session without restarting

### Requirement: Progress and error detail
Interactive transfers SHALL show per-file progress including percent, rate, and ETA when size is known. Errors SHALL include a stable error code, HTTP status when applicable, and a short detail line.

#### Scenario: Failed transfer mid-batch
- **WHEN** a file fails during an interactive batch
- **THEN** the CLI SHALL print structured error details for that file
- **THEN** the session SHALL still offer another transfer or quit afterward

### Requirement: Another transfer or quit
After a completed interactive run (success or failure), the CLI SHALL ask whether to start another transfer or quit. There SHALL be no post-run feedback/rating survey.

#### Scenario: Loop for another folder
- **WHEN** a transfer finishes and the user chooses another transfer
- **THEN** the CLI SHALL prompt again for local folder, destination, and scope (remote MAY be reused)
- **WHEN** the user chooses quit
- **THEN** the process SHALL exit
