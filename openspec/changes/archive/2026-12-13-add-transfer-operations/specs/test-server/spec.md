## ADDED Requirements

### Requirement: WebDAV File Methods
The test server SHALL support the WebDAV methods the transfer-operations client uses under `/files/`.

#### Scenario: Range download
- **WHEN** a client sends GET with `Range: bytes=<offset>-` for an existing object
- **THEN** the server SHALL respond `206` with the remaining bytes

#### Scenario: List, make directory, delete, and move
- **WHEN** a client sends PROPFIND `Depth: 1`, MKCOL, DELETE, or MOVE under `/files/`
- **THEN** the server SHALL complete that WebDAV operation on the `/data/files` tree

### Requirement: Chunk Assemble
The test server SHALL assemble a completed chunked upload into one object.

#### Scenario: Complete an upload
- **WHEN** a client POSTs `/files/.quicftp/uploads/<id>/complete` and the manifest and parts are present
- **THEN** the server SHALL write the destination object by concatenating parts in index order
- **THEN** the server SHALL reject a destination that is absolute, contains `..`, or is under `.quicftp/`
- **THEN** the server SHALL reject the request if a part's SHA-256 does not match the manifest
- **THEN** the server SHALL write the sum sidecar and delete the upload directory

#### Scenario: Unknown upload
- **WHEN** the upload id does not exist
- **THEN** the server SHALL respond with a client error and SHALL NOT write a destination object
