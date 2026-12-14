# transfer-operations Specification

## Purpose
Resume, directory sync, SHA-256 integrity, chunked upload, and operational CLI UX for the self-hosted `/files/` WebDAV server.

## Requirements
### Requirement: Download Resume
The client SHALL resume an interrupted download from the byte length already stored locally.

#### Scenario: Partial download continues
- **WHEN** a local partial file exists and the client downloads that remote path with resume enabled
- **THEN** the client SHALL send `Range: bytes=<local_size>-`
- **THEN** a `206` response SHALL be appended to the partial file

#### Scenario: Server ignores Range
- **WHEN** the server responds `200` to a Range request
- **THEN** the client SHALL discard the partial file and store the full body

#### Scenario: Already complete
- **WHEN** the server responds `416` and HEAD reports a `Content-Length` equal to the local size
- **THEN** the client SHALL treat the download as already complete

#### Scenario: Resume disabled
- **WHEN** the user passes `--no-resume`
- **THEN** the client SHALL transfer the object from byte 0

### Requirement: Directory Operations
The client SHALL list, create, delete, and move paths under `/files/` using WebDAV.

#### Scenario: List a directory
- **WHEN** the user lists a remote directory
- **THEN** the client SHALL PROPFIND that path with `Depth: 1`
- **THEN** the result SHALL include each child's name, collection flag, size, and modification time

#### Scenario: Create, delete, and move
- **WHEN** the user creates a directory, deletes a path, or moves a path
- **THEN** the client SHALL send MKCOL, DELETE, or MOVE respectively
- **THEN** MOVE SHALL target a destination under `/files/`

### Requirement: One-Way Sync
The client SHALL copy a directory tree in one direction and SHALL NOT delete destination-only paths unless asked.

#### Scenario: Push and pull
- **WHEN** the user runs `sync push` or `sync pull`
- **THEN** the client SHALL copy files that differ in size or modification time toward the destination
- **THEN** the client SHALL create missing destination directories

#### Scenario: Dry run
- **WHEN** the user passes `--dry-run`
- **THEN** the client SHALL print the planned copies and deletes
- **THEN** the client SHALL NOT modify the local disk or the server

#### Scenario: Delete requires a flag
- **WHEN** the destination has a path that the source does not
- **THEN** the client SHALL leave that path in place unless `--delete` is set

#### Scenario: Metadata and links
- **WHEN** a path is under `.quicftp/` or is a symlink that resolves outside the source root
- **THEN** sync SHALL skip that path

### Requirement: SHA-256 Integrity
The client SHALL record a SHA-256 digest for uploaded objects and SHALL verify it before a download replaces the destination.

#### Scenario: Sidecar written on upload
- **WHEN** an upload or assemble completes
- **THEN** the client or assembler SHALL store `<hex> <size>` at `/files/.quicftp/sums/<remote-path>`

#### Scenario: Verified download
- **WHEN** a sum sidecar exists for the object being downloaded
- **THEN** the client SHALL write to a temporary file, hash it, and rename it into place only if the digest and size match
- **THEN** a mismatch SHALL remove the temporary file and return `ChecksumMismatch`

#### Scenario: Checksum sync
- **WHEN** the user passes `--checksum` and both sides have a digest
- **THEN** sync SHALL treat equal digests as unchanged even if modification times differ

#### Scenario: Strict checksum
- **WHEN** the user passes `--checksum-strict` and a digest is missing
- **THEN** sync SHALL fail that path instead of falling back to size and modification time

### Requirement: Chunked Upload
The client SHALL upload files larger than the chunk size as parallel parts and SHALL ask the server to assemble them into one object.

#### Scenario: Parts and manifest
- **WHEN** a file is larger than the chunk size (default 16 MiB)
- **THEN** the client SHALL PUT each part under `/files/.quicftp/uploads/<id>/<index>`
- **THEN** the client SHALL PUT a manifest with the destination path, sizes, and per-chunk SHA-256
- **THEN** the number of concurrent part uploads SHALL NOT exceed `--transfers` (default 4)

#### Scenario: Assemble
- **WHEN** every part is stored
- **THEN** the client SHALL POST `/files/.quicftp/uploads/<id>/complete`
- **THEN** the completed object SHALL match the manifest's overall SHA-256

#### Scenario: Resume parts
- **WHEN** a chunked upload is retried and a stored part matches its manifest hash
- **THEN** the client SHALL NOT upload that part again

#### Scenario: Cancel and abort
- **WHEN** the user cancels an in-flight transfer
- **THEN** the client SHALL stop those HTTP transfers and SHALL leave stored parts in place
- **WHEN** the user aborts an upload id
- **THEN** the client SHALL DELETE `/files/.quicftp/uploads/<id>/`

### Requirement: Remotes, Retries, and Progress
The client SHALL load named remotes, retry transient failures, and report rate and ETA.

#### Scenario: Named remote
- **WHEN** the positional server argument matches a name in the config file
- **THEN** the client SHALL use that entry's URL and TLS settings
- **THEN** config SHALL be read from `--config`, otherwise `./quicftp.json`, otherwise `$XDG_CONFIG_HOME/quicftp/config.json`

#### Scenario: Transient retry
- **WHEN** a transfer fails with a connection error, a timeout, a TLS handshake reset, or HTTP 408, 429, 500, 502, 503, or 504
- **THEN** the client SHALL retry with exponential backoff from 200 ms up to 10 s
- **THEN** the client SHALL NOT retry other HTTP 4xx responses
- **THEN** the default attempt count SHALL be 5 including the first attempt

#### Scenario: Rate, ETA, and bandwidth cap
- **WHEN** progress output is enabled
- **THEN** the client SHALL show bytes transferred, bytes per second, and an ETA
- **WHEN** the user sets `--bwlimit`
- **THEN** both upload and download SHALL be capped at that many bytes per second
