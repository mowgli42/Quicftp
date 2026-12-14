Feature: File transfer over HTTP/3
  Behavior scenarios for the quicftp CLI against the Caddy WebDAV test server.
  These mirror scripts/integration_test.sh and the README usage examples.
  Specs: openspec/specs/file-transfer/spec.md, openspec/specs/transfer-operations/spec.md
  Tracking: Beads (bd) — do not duplicate OpenSpec or Beads here.

  Background:
    Given the quicftp client is built at build/quicftpclient
    And a Caddy WebDAV server is running on localhost:443 over HTTP/3

  Scenario: Single file upload
    Given a local file "upload_test.txt" with content "test content"
    When I run "quicftpclient localhost:443 upload upload_test.txt"
    Then the output contains "Uploaded"
    And the server stores the file at "/files/upload_test.txt"

  Scenario: Single file download with content verified
    Given the server has file "upload_test.txt" with content "test content"
    And the local file "upload_test.txt" is absent
    When I run "quicftpclient localhost:443 download upload_test.txt"
    Then the output contains "Downloaded"
    And the local file "upload_test.txt" contains "test content"

  Scenario: Parallel upload of 3 files
    Given local files:
      | path    | content |
      | t_a.txt | alpha   |
      | t_b.txt | bravo   |
      | t_c.txt | charlie |
    When I run "quicftpclient localhost:443 upload t_a.txt t_b.txt t_c.txt"
    Then the output contains "3/3"
    And each file is stored on the server under "/files/"

  Scenario: Parallel download of 3 files
    Given the server has files "t_a.txt", "t_b.txt", and "t_c.txt"
    And the local files "t_a.txt", "t_b.txt", and "t_c.txt" are absent
    When I run "quicftpclient localhost:443 download t_a.txt t_b.txt t_c.txt"
    Then the output contains "3/3"
    And the three local files exist

  Scenario: Large file transfer with checksum
    Given a local file "large_test.bin" of approximately 5MB random bytes
    When I upload and then download "large_test.bin" via quicftpclient
    Then the MD5 of the downloaded file matches the original

  Scenario: 404 error handling leaves no partial file
    When I run "quicftpclient localhost:443 download nonexistent_xyz_test.bin"
    Then the output contains "404"
    And the local file "nonexistent_xyz_test.bin" does not exist

  Scenario: List and mkdir
    When the user creates a remote directory
    And the user lists the remote root
    Then the directory name appears in the listing

  Scenario: Resume a partial download
    Given a remote file and a local partial of half its size
    When the user downloads with resume enabled
    Then the local file matches the remote size

  Scenario: Sync dry-run does not upload
    Given a local directory with a new file
    When the user runs sync push --dry-run
    Then the plan lists an upload
    And the remote object is not created

  Scenario: Chunked upload assembles
    Given a local file larger than the chunk size
    When the user uploads with --chunk-size
    Then a subsequent download matches the original checksum
