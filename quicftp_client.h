// quicftp_client.h

#ifndef QUICFTP_CLIENT_H
#define QUICFTP_CLIENT_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace quicftp {

enum class ErrorCode {
  Ok = 0,
  ConnectionFailed,
  AuthenticationFailed,
  FileNotFound,
  FileOpenError,
  UploadFailed,
  DownloadFailed,
  ServerError,
  Timeout,
  SSLError,
  NotConnected,
  InvalidArgument,
  ChecksumMismatch,
  Cancelled,
  Unknown
};

const char* error_code_str(ErrorCode code);

struct TransferResult {
  bool success = false;
  ErrorCode error = ErrorCode::Ok;
  std::string message;
  long http_status = 0;
  size_t bytes_transferred = 0;

  explicit operator bool() const { return success; }

  static TransferResult ok(size_t bytes = 0);
  static TransferResult fail(ErrorCode code, const std::string& msg, long http_status = 0);
};

struct BatchTransferResult {
  bool all_success = false;
  std::vector<std::pair<std::string, TransferResult>> results;
  size_t succeeded_count = 0;
  size_t failed_count = 0;

  explicit operator bool() const { return all_success; }
};

struct DirEntry {
  std::string name;
  bool is_dir = false;
  size_t size = 0;
  int64_t mtime = 0;
};

struct ListResult {
  bool success = false;
  ErrorCode error = ErrorCode::Ok;
  std::string message;
  long http_status = 0;
  std::vector<DirEntry> entries;

  explicit operator bool() const { return success; }
};

struct SyncResult {
  bool success = false;
  ErrorCode error = ErrorCode::Ok;
  std::string message;
  size_t copied = 0;
  size_t deleted = 0;
  size_t skipped = 0;
  std::vector<std::string> planned;  // dry-run lines
};

using ProgressCallback = std::function<void(const std::string&, size_t, size_t)>;

class Client {
public:
  Client();
  ~Client();

  bool connect(const std::string& server_url);
  bool authenticate(const std::string& cert_path, const std::string& key_path = "");

  TransferResult upload(const std::string& local_path, const std::string& remote_path);
  TransferResult download(const std::string& remote_path, const std::string& local_path);

  BatchTransferResult upload_batch(const std::vector<std::pair<std::string, std::string>>& files);
  BatchTransferResult download_batch(const std::vector<std::pair<std::string, std::string>>& files);

  bool upload_file(const std::string& local_path, const std::string& remote_path);
  bool download_file(const std::string& remote_path, const std::string& local_path);
  bool upload_files(const std::vector<std::pair<std::string, std::string>>& files);
  bool download_files(const std::vector<std::pair<std::string, std::string>>& files);

  // Directory / WebDAV
  ListResult list(const std::string& remote_dir = "");
  TransferResult mkdir(const std::string& remote_dir);
  TransferResult remove(const std::string& remote_path);
  TransferResult move(const std::string& from, const std::string& to);

  // Sync
  SyncResult sync_push(const std::string& local_dir, const std::string& remote_dir,
                       bool dry_run, bool do_delete, bool checksum, bool checksum_strict);
  SyncResult sync_pull(const std::string& remote_dir, const std::string& local_dir,
                       bool dry_run, bool do_delete, bool checksum, bool checksum_strict);

  // Chunked upload control
  TransferResult abort_upload(const std::string& upload_id);
  void cancel();  // cancel in-flight transfers

  void set_progress_callback(ProgressCallback callback);
  void set_verbose(bool verbose);
  void set_ca_cert(const std::string& ca_path);
  void set_insecure(bool insecure);
  void set_bandwidth_limit(size_t upload_bps, size_t download_bps);

  void set_resume(bool enabled);
  void set_chunk_size(size_t bytes);
  void set_transfers(size_t n);
  void set_retries(int n);
  void set_verify_checksum(bool enabled);  // download verify when sidecar present (default true)

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace quicftp

#endif
