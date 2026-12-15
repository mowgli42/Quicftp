// Pure helpers for transfer operations (no network I/O).
#ifndef QUICFTP_OPS_H
#define QUICFTP_OPS_H

#include "quicftp_client.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace quicftp {

// --------------------------------------------------------------------------
// SHA-256
// --------------------------------------------------------------------------

std::string sha256_hex(const void* data, size_t len);
std::string sha256_file(const std::string& path);  // empty on failure

// --------------------------------------------------------------------------
// Retry classification
// --------------------------------------------------------------------------

bool is_transient_failure(ErrorCode code, long http_status);

// Backoff delay in milliseconds for attempt index (0-based after first failure).
int retry_backoff_ms(int failure_index);

// --------------------------------------------------------------------------
// Remote config (quicftp.json)
// --------------------------------------------------------------------------

struct RemoteConfig {
  std::string url;
  std::string ca_cert;
  std::string cert;
  std::string key;
  bool insecure = false;
  bool insecure_set = false;
  size_t transfers = 4;
  size_t chunk_size = 16u * 1024u * 1024u;
  int retries = 5;
};

struct AppConfig {
  std::map<std::string, RemoteConfig> remotes;
};

// Returns nullopt on missing file or parse failure. Empty file → empty remotes.
std::optional<AppConfig> load_config_file(const std::string& path);

// Resolve config path: explicit, ./quicftp.json, then XDG/default.
std::string default_config_path();
std::optional<AppConfig> load_config(const std::string& explicit_path);

// --------------------------------------------------------------------------
// Sync planner
// --------------------------------------------------------------------------

struct RemoteEntry {
  std::string path;       // relative, no leading slash
  bool is_dir = false;
  size_t size = 0;
  int64_t mtime = 0;      // unix seconds; 0 if unknown
  std::string checksum;   // hex SHA-256; empty if unknown
};

enum class SyncAction { Copy, Delete, Mkdir, Skip };

struct SyncItem {
  SyncAction action = SyncAction::Skip;
  std::string relative_path;
  std::string reason;
};

struct SyncOptions {
  bool use_checksum = false;
  bool checksum_strict = false;
  bool do_delete = false;
};

// Source and dest maps keyed by relative path. Ignores paths under .quicftp/.
std::vector<SyncItem> plan_sync(const std::map<std::string, RemoteEntry>& source,
                                const std::map<std::string, RemoteEntry>& dest,
                                const SyncOptions& opts,
                                std::vector<std::string>* warnings = nullptr);

bool path_under_quicftp(const std::string& relative_path);

// --------------------------------------------------------------------------
// Chunked upload manifest
// --------------------------------------------------------------------------

struct UploadManifest {
  std::string id;
  std::string destination;
  size_t total_size = 0;
  size_t chunk_size = 0;
  std::string overall_sha256;
  std::vector<std::string> chunk_sha256;  // per index
};

std::string manifest_to_json(const UploadManifest& m);
std::optional<UploadManifest> manifest_from_json(const std::string& json);

bool safe_destination_path(const std::string& dest);

// --------------------------------------------------------------------------
// Minimal PROPFIND XML parse
// --------------------------------------------------------------------------

struct PropfindItem {
  std::string href;       // decoded path relative to /files/ when possible
  bool is_collection = false;
  size_t content_length = 0;
  int64_t last_modified = 0;
};

std::vector<PropfindItem> parse_propfind_xml(const std::string& xml,
                                            const std::string& files_prefix = "/files/");

// Rank candidates by edit distance to `typed` (best first). Skips exact empty typed.
std::vector<std::string> rank_path_suggestions(const std::string& typed,
                                              const std::vector<std::string>& candidates,
                                              size_t limit = 3);

}  // namespace quicftp

#endif
