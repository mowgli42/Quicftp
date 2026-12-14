// quicftp_client.cc

#include "quicftp_client.h"
#include "quicftp_ops.h"

#include <curl/curl.h>

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <vector>

namespace quicftp {
namespace fs = std::filesystem;

const char* error_code_str(ErrorCode code) {
  switch (code) {
    case ErrorCode::Ok: return "Ok";
    case ErrorCode::ConnectionFailed: return "ConnectionFailed";
    case ErrorCode::AuthenticationFailed: return "AuthenticationFailed";
    case ErrorCode::FileNotFound: return "FileNotFound";
    case ErrorCode::FileOpenError: return "FileOpenError";
    case ErrorCode::UploadFailed: return "UploadFailed";
    case ErrorCode::DownloadFailed: return "DownloadFailed";
    case ErrorCode::ServerError: return "ServerError";
    case ErrorCode::Timeout: return "Timeout";
    case ErrorCode::SSLError: return "SSLError";
    case ErrorCode::NotConnected: return "NotConnected";
    case ErrorCode::InvalidArgument: return "InvalidArgument";
    case ErrorCode::ChecksumMismatch: return "ChecksumMismatch";
    case ErrorCode::Cancelled: return "Cancelled";
    case ErrorCode::Unknown: return "Unknown";
  }
  return "Unknown";
}

TransferResult TransferResult::ok(size_t bytes) {
  TransferResult r;
  r.success = true;
  r.error = ErrorCode::Ok;
  r.bytes_transferred = bytes;
  return r;
}

TransferResult TransferResult::fail(ErrorCode code, const std::string& msg, long http_status) {
  TransferResult r;
  r.success = false;
  r.error = code;
  r.message = msg;
  r.http_status = http_status;
  return r;
}

namespace {

ErrorCode curl_to_error_code(CURLcode code) {
  switch (code) {
    case CURLE_OK: return ErrorCode::Ok;
    case CURLE_COULDNT_CONNECT:
    case CURLE_COULDNT_RESOLVE_HOST: return ErrorCode::ConnectionFailed;
    case CURLE_OPERATION_TIMEDOUT: return ErrorCode::Timeout;
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_SSL_CERTPROBLEM:
      return ErrorCode::SSLError;
    case CURLE_REMOTE_FILE_NOT_FOUND: return ErrorCode::FileNotFound;
    case CURLE_ABORTED_BY_CALLBACK: return ErrorCode::Cancelled;
    default: return ErrorCode::Unknown;
  }
}

ErrorCode http_status_to_error_code(long status) {
  if (status >= 200 && status < 300) return ErrorCode::Ok;
  if (status == 401 || status == 403) return ErrorCode::AuthenticationFailed;
  if (status == 404) return ErrorCode::FileNotFound;
  if (status == 408) return ErrorCode::Timeout;
  if (status >= 500) return ErrorCode::ServerError;
  return ErrorCode::Unknown;
}

size_t write_data_cb(void* ptr, size_t size, size_t nmemb, void* stream) {
  auto* out = static_cast<std::ostream*>(stream);
  out->write(static_cast<char*>(ptr), static_cast<std::streamsize>(size * nmemb));
  return size * nmemb;
}

size_t write_string_cb(void* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* s = static_cast<std::string*>(userdata);
  s->append(static_cast<char*>(ptr), size * nmemb);
  return size * nmemb;
}

size_t discard_write_cb(void*, size_t size, size_t nmemb, void*) {
  return size * nmemb;
}

size_t read_data_cb(char* ptr, size_t size, size_t nmemb, void* stream) {
  auto* in = static_cast<std::istream*>(stream);
  in->read(ptr, static_cast<std::streamsize>(size * nmemb));
  return static_cast<size_t>(in->gcount());
}

struct ProgressData {
  std::string file_path;
  ProgressCallback* callback = nullptr;
  std::atomic<bool>* cancel_flag = nullptr;
  size_t resume_offset = 0;
};

int xfer_info_cb(void* clientp, curl_off_t dltotal, curl_off_t dlnow,
                 curl_off_t ultotal, curl_off_t ulnow) {
  auto* pd = static_cast<ProgressData*>(clientp);
  if (pd && pd->cancel_flag && pd->cancel_flag->load()) return 1;
  if (pd && pd->callback && *pd->callback) {
    size_t total = static_cast<size_t>(dltotal > 0 ? dltotal : ultotal);
    size_t now = static_cast<size_t>(dlnow > 0 ? dlnow : ulnow);
    if (pd->resume_offset > 0 && dltotal > 0) {
      total += pd->resume_offset;
      now += pd->resume_offset;
    }
    (*pd->callback)(pd->file_path, now, total);
  }
  return 0;
}

int debug_cb(CURL*, curl_infotype type, char* data, size_t size, void*) {
  if (type == CURLINFO_TEXT) std::cerr << "CURL: " << std::string(data, size);
  return 0;
}

std::string basename_of(const std::string& p) {
  auto pos = p.find_last_of('/');
  return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string join_remote(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
  if (dir.back() == '/') return dir + name;
  return dir + "/" + name;
}

std::string make_upload_id() {
  static std::mt19937_64 rng{std::random_device{}()};
  std::uniform_int_distribution<uint64_t> dist;
  std::ostringstream o;
  o << std::hex << dist(rng) << dist(rng);
  return o.str();
}

}  // namespace

class Client::Impl {
public:
  std::string server_url_;
  std::string cert_path_;
  std::string key_path_;
  std::string ca_cert_path_;
  bool verbose_ = false;
  bool insecure_ = true;
  size_t upload_bps_ = 0;
  size_t download_bps_ = 0;
  bool resume_ = true;
  size_t chunk_size_ = 16u * 1024u * 1024u;
  size_t transfers_ = 4;
  int retries_ = 5;
  bool verify_checksum_ = true;
  ProgressCallback progress_callback_;
  std::atomic<bool> cancel_{false};
  std::mutex mutex_;

  Impl() { curl_global_init(CURL_GLOBAL_ALL); }
  ~Impl() { curl_global_cleanup(); }

  void configure_handle(CURL* curl, ProgressData* pd = nullptr) {
    if (verbose_) {
      curl_easy_setopt(curl, CURLOPT_VERBOSE, 1L);
      curl_easy_setopt(curl, CURLOPT_DEBUGFUNCTION, debug_cb);
    }
    // Never dump HTTP response bodies to stdout (PUT/MKCOL/etc. often return text).
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, nullptr);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3);
    if (insecure_) {
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
      if (!ca_cert_path_.empty()) curl_easy_setopt(curl, CURLOPT_CAINFO, ca_cert_path_.c_str());
    }
    if (!cert_path_.empty()) curl_easy_setopt(curl, CURLOPT_SSLCERT, cert_path_.c_str());
    if (!key_path_.empty()) curl_easy_setopt(curl, CURLOPT_SSLKEY, key_path_.c_str());
    if (upload_bps_ > 0)
      curl_easy_setopt(curl, CURLOPT_MAX_SEND_SPEED_LARGE, static_cast<curl_off_t>(upload_bps_));
    if (download_bps_ > 0)
      curl_easy_setopt(curl, CURLOPT_MAX_RECV_SPEED_LARGE, static_cast<curl_off_t>(download_bps_));
    if (pd) {
      pd->cancel_flag = &cancel_;
      if (progress_callback_) {
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_info_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, pd);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
      } else if (pd->cancel_flag) {
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_info_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, pd);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
      }
    }
  }

  std::string files_url(const std::string& remote_path) const {
    std::string p = remote_path;
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    return server_url_ + "/files/" + p;
  }

  std::string sum_url(const std::string& remote_path) const {
    std::string p = remote_path;
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    return server_url_ + "/files/.quicftp/sums/" + p;
  }

  TransferResult with_retries(const std::function<TransferResult()>& fn) {
    TransferResult last;
    for (int attempt = 0; attempt < retries_; ++attempt) {
      if (cancel_.load()) return TransferResult::fail(ErrorCode::Cancelled, "Cancelled");
      last = fn();
      if (last.success) return last;
      if (!is_transient_failure(last.error, last.http_status)) return last;
      if (attempt + 1 >= retries_) break;
      int ms = retry_backoff_ms(attempt);
      ms += (ms * (attempt % 3)) / 10;  // light jitter
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    return last;
  }

  TransferResult http_put_stream(const std::string& url, std::istream& in, curl_off_t size,
                                 const std::string& progress_name) {
    CURL* curl = curl_easy_init();
    if (!curl) return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    ProgressData pd{progress_name, &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
    curl_easy_setopt(curl, CURLOPT_READFUNCTION, read_data_cb);
    curl_easy_setopt(curl, CURLOPT_READDATA, &in);
    curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, size);
    CURLcode res = curl_easy_perform(curl);
    TransferResult result;
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res),
                                    std::string("Upload failed: ") + curl_easy_strerror(res));
    } else {
      long http_code = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      result.http_status = http_code;
      if (http_code >= 200 && http_code < 300) {
        result = TransferResult::ok(static_cast<size_t>(size));
        result.http_status = http_code;
      } else {
        result = TransferResult::fail(http_status_to_error_code(http_code),
                                      "Upload failed with HTTP " + std::to_string(http_code),
                                      http_code);
      }
    }
    curl_easy_cleanup(curl);
    return result;
  }

  TransferResult http_put_bytes(const std::string& url, const std::string& body,
                                const std::string& progress_name = {}) {
    std::istringstream in(body);
    return http_put_stream(url, in, static_cast<curl_off_t>(body.size()), progress_name);
  }

  TransferResult http_delete(const std::string& url) {
    CURL* curl = curl_easy_init();
    if (!curl) return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    ProgressData pd{"delete", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Depth: infinity");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    CURLcode res = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    TransferResult result;
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res), curl_easy_strerror(res));
    } else {
      long http_code = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      result.http_status = http_code;
      if ((http_code >= 200 && http_code < 300) || http_code == 404) {
        // 404 on delete is fine (already gone)
        result = TransferResult::ok();
        result.http_status = http_code;
      } else {
        result = TransferResult::fail(http_status_to_error_code(http_code),
                                      "DELETE failed HTTP " + std::to_string(http_code), http_code);
      }
    }
    curl_easy_cleanup(curl);
    return result;
  }

  TransferResult http_mkcol(const std::string& url) {
    CURL* curl = curl_easy_init();
    if (!curl) return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    ProgressData pd{"mkdir", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "MKCOL");
    CURLcode res = curl_easy_perform(curl);
    TransferResult result;
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res), curl_easy_strerror(res));
    } else {
      long http_code = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      result.http_status = http_code;
      // 201 created, 405 already exists — treat exists as ok
      if ((http_code >= 200 && http_code < 300) || http_code == 405) {
        result = TransferResult::ok();
        result.http_status = http_code;
      } else {
        result = TransferResult::fail(http_status_to_error_code(http_code),
                                      "MKCOL failed HTTP " + std::to_string(http_code), http_code);
      }
    }
    curl_easy_cleanup(curl);
    return result;
  }

  TransferResult http_move(const std::string& from_url, const std::string& to_url) {
    CURL* curl = curl_easy_init();
    if (!curl) return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    ProgressData pd{"move", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, from_url.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "MOVE");
    struct curl_slist* headers = nullptr;
    std::string dest = "Destination: " + to_url;
    headers = curl_slist_append(headers, dest.c_str());
    headers = curl_slist_append(headers, "Overwrite: T");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    CURLcode res = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    TransferResult result;
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res), curl_easy_strerror(res));
    } else {
      long http_code = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      result.http_status = http_code;
      if (http_code >= 200 && http_code < 300) {
        result = TransferResult::ok();
        result.http_status = http_code;
      } else {
        result = TransferResult::fail(http_status_to_error_code(http_code),
                                      "MOVE failed HTTP " + std::to_string(http_code), http_code);
      }
    }
    curl_easy_cleanup(curl);
    return result;
  }

  TransferResult http_get_to_stream(const std::string& url, std::ostream& out,
                                   const std::string& range_header,
                                   size_t resume_offset, const std::string& name,
                                   long* out_http = nullptr) {
    CURL* curl = curl_easy_init();
    if (!curl) return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    ProgressData pd{name, &progress_callback_, &cancel_, resume_offset};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_data_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    struct curl_slist* headers = nullptr;
    if (!range_header.empty()) {
      headers = curl_slist_append(headers, range_header.c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    CURLcode res = curl_easy_perform(curl);
    if (headers) curl_slist_free_all(headers);
    TransferResult result;
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (out_http) *out_http = http_code;
    curl_off_t dl = 0;
    curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &dl);
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res),
                                    std::string("Download failed: ") + curl_easy_strerror(res));
    } else if (http_code == 416) {
      result = TransferResult::fail(ErrorCode::DownloadFailed, "HTTP 416", 416);
      result.http_status = 416;
    } else if (http_code >= 200 && http_code < 300) {
      result = TransferResult::ok(static_cast<size_t>(dl) + resume_offset);
      result.http_status = http_code;
    } else {
      result = TransferResult::fail(http_status_to_error_code(http_code),
                                    "Download failed with HTTP " + std::to_string(http_code),
                                    http_code);
    }
    curl_easy_cleanup(curl);
    return result;
  }

  long http_head_length(const std::string& url) {
    CURL* curl = curl_easy_init();
    if (!curl) return -1;
    ProgressData pd{"head", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_off_t cl = -1;
    if (res == CURLE_OK) {
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
    }
    curl_easy_cleanup(curl);
    if (http_code >= 200 && http_code < 300) return static_cast<long>(cl);
    return -1;
  }

  std::string http_get_string(const std::string& url, TransferResult* err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
      if (err) *err = TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
      return {};
    }
    ProgressData pd{"get", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK) {
      if (err)
        *err = TransferResult::fail(curl_to_error_code(res), curl_easy_strerror(res));
      return {};
    }
    if (http_code == 404) {
      if (err) *err = TransferResult::fail(ErrorCode::FileNotFound, "Not found", 404);
      return {};
    }
    if (http_code < 200 || http_code >= 300) {
      if (err)
        *err = TransferResult::fail(http_status_to_error_code(http_code),
                                    "HTTP " + std::to_string(http_code), http_code);
      return {};
    }
    if (err) *err = TransferResult::ok(body.size());
    return body;
  }

  TransferResult write_sum_sidecar(const std::string& remote_path, const std::string& hex,
                                   size_t size) {
    std::ostringstream body;
    body << hex << " " << size << "\n";
    // Ensure parent dirs for nested sums via recursive MKCOL of .quicftp/sums/...
    ensure_remote_parents(".quicftp/sums/" + remote_path);
    return http_put_bytes(sum_url(remote_path), body.str(), "sum:" + remote_path);
  }

  std::string read_sum_sidecar(const std::string& remote_path) {
    TransferResult err;
    std::string body = http_get_string(sum_url(remote_path), &err);
    if (!err.success) return {};
    auto sp = body.find(' ');
    if (sp == std::string::npos) sp = body.find('\t');
    std::string hex = (sp == std::string::npos) ? trim_ws(body) : trim_ws(body.substr(0, sp));
    return hex;
  }

  static std::string trim_ws(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
  }

  void ensure_remote_parents(const std::string& remote_file) {
    std::string p = remote_file;
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    std::string cur;
    size_t start = 0;
    while (true) {
      auto slash = p.find('/', start);
      if (slash == std::string::npos) break;
      std::string part = p.substr(0, slash);
      if (!part.empty()) {
        http_mkcol(files_url(part));
      }
      start = slash + 1;
    }
  }

  TransferResult upload_simple(const std::string& local_path, const std::string& remote_path) {
    std::ifstream file(local_path, std::ios::binary);
    if (!file)
      return TransferResult::fail(ErrorCode::FileOpenError, "Could not open local file: " + local_path);
    file.seekg(0, std::ios::end);
    curl_off_t file_size = file.tellg();
    file.seekg(0, std::ios::beg);
    ensure_remote_parents(remote_path);
    auto result = http_put_stream(files_url(remote_path), file, file_size, local_path);
    if (!result.success) return result;
    std::string hex = sha256_file(local_path);
    if (!hex.empty()) {
      auto sum = write_sum_sidecar(remote_path, hex, static_cast<size_t>(file_size));
      if (!sum.success && verbose_) {
        std::cerr << "Warning: failed to write checksum sidecar: " << sum.message << std::endl;
      }
    }
    return result;
  }

  TransferResult put_part(const std::string& part_url, const std::string& part_path) {
    std::ifstream file(part_path, std::ios::binary);
    if (!file)
      return TransferResult::fail(ErrorCode::FileOpenError, "Cannot open part: " + part_path);
    file.seekg(0, std::ios::end);
    curl_off_t sz = file.tellg();
    file.seekg(0, std::ios::beg);
    return http_put_stream(part_url, file, sz, part_path);
  }

  TransferResult upload_chunked(const std::string& local_path, const std::string& remote_path) {
    if (!safe_destination_path(remote_path))
      return TransferResult::fail(ErrorCode::InvalidArgument, "Unsafe remote path");

    std::string hex = sha256_file(local_path);
    if (hex.empty())
      return TransferResult::fail(ErrorCode::FileOpenError, "Cannot hash: " + local_path);

    auto fsize = static_cast<size_t>(fs::file_size(local_path));
    std::string id = make_upload_id();
    UploadManifest man;
    man.id = id;
    man.destination = remote_path;
    man.total_size = fsize;
    man.chunk_size = chunk_size_;
    man.overall_sha256 = hex;

    std::ifstream in(local_path, std::ios::binary);
    if (!in) return TransferResult::fail(ErrorCode::FileOpenError, "Cannot open: " + local_path);

    fs::path tmpdir = fs::temp_directory_path() / ("quicftp-" + id);
    fs::create_directories(tmpdir);

    size_t index = 0;
    std::vector<std::string> part_paths;
    std::vector<char> buf(chunk_size_);
    while (in) {
      in.read(buf.data(), static_cast<std::streamsize>(chunk_size_));
      std::streamsize n = in.gcount();
      if (n <= 0) break;
      std::string chunk_hex = sha256_hex(buf.data(), static_cast<size_t>(n));
      man.chunk_sha256.push_back(chunk_hex);
      fs::path part = tmpdir / std::to_string(index);
      {
        std::ofstream out(part, std::ios::binary);
        out.write(buf.data(), n);
      }
      part_paths.push_back(part.string());
      ++index;
    }

    ensure_remote_parents(".quicftp/uploads/" + id + "/0");
    auto man_put = http_put_bytes(files_url(".quicftp/uploads/" + id + "/manifest.json"),
                                  manifest_to_json(man), "manifest");
    if (!man_put.success) {
      fs::remove_all(tmpdir);
      return man_put;
    }

    // Upload parts with concurrency limit; skip if remote part hash matches (HEAD+GET sum via re-get)
    for (size_t i = 0; i < part_paths.size();) {
      if (cancel_.load()) {
        fs::remove_all(tmpdir);
        return TransferResult::fail(ErrorCode::Cancelled, "Cancelled");
      }
      size_t wave = std::min(transfers_, part_paths.size() - i);
      // Sequential within wave via multi would be better; keep simple: sequential with skip check
      for (size_t w = 0; w < wave; ++w) {
        size_t idx = i + w;
        std::string part_remote = ".quicftp/uploads/" + id + "/" + std::to_string(idx);
        // Skip if remote exists with same size (lazy); re-upload otherwise
        long cl = http_head_length(files_url(part_remote));
        auto local_sz = static_cast<long>(fs::file_size(part_paths[idx]));
        if (resume_ && cl == local_sz) {
          // Verify by comparing remote body hash is expensive; trust size+manifest for resume.
          continue;
        }
        auto pr = put_part(files_url(part_remote), part_paths[idx]);
        if (!pr.success) {
          fs::remove_all(tmpdir);
          return pr;
        }
      }
      i += wave;
    }

    // POST complete
    std::string complete_url = server_url_ + "/files/.quicftp/uploads/" + id + "/complete";
    CURL* curl = curl_easy_init();
    if (!curl) {
      fs::remove_all(tmpdir);
      return TransferResult::fail(ErrorCode::Unknown, "Failed to initialize curl");
    }
    ProgressData pd{"complete", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    curl_easy_setopt(curl, CURLOPT_URL, complete_url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
    CURLcode res = curl_easy_perform(curl);
    TransferResult result;
    if (res != CURLE_OK) {
      result = TransferResult::fail(curl_to_error_code(res), curl_easy_strerror(res));
    } else {
      long http_code = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
      result.http_status = http_code;
      if (http_code >= 200 && http_code < 300) {
        result = TransferResult::ok(fsize);
        result.http_status = http_code;
      } else {
        result = TransferResult::fail(http_status_to_error_code(http_code),
                                      "Assemble failed HTTP " + std::to_string(http_code),
                                      http_code);
      }
    }
    curl_easy_cleanup(curl);
    fs::remove_all(tmpdir);
    return result;
  }

  ListResult propfind(const std::string& remote_dir) {
    ListResult out;
    CURL* curl = curl_easy_init();
    if (!curl) {
      out.error = ErrorCode::Unknown;
      out.message = "Failed to initialize curl";
      return out;
    }
    ProgressData pd{"list", &progress_callback_, &cancel_, 0};
    configure_handle(curl, &pd);
    std::string url = files_url(remote_dir);
    if (!remote_dir.empty() && remote_dir.back() != '/') url.push_back('/');
    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PROPFIND");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Depth: 1");
    headers = curl_slist_append(headers, "Content-Type: application/xml");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    const char* prop =
        "<?xml version=\"1.0\"?><d:propfind xmlns:d=\"DAV:\">"
        "<d:prop><d:resourcetype/><d:getcontentlength/><d:getlastmodified/></d:prop>"
        "</d:propfind>";
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, prop);
    CURLcode res = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);
    out.http_status = http_code;
    if (res != CURLE_OK) {
      out.error = curl_to_error_code(res);
      out.message = curl_easy_strerror(res);
      return out;
    }
    if (http_code < 200 || http_code >= 300) {
      out.error = http_status_to_error_code(http_code);
      out.message = "PROPFIND HTTP " + std::to_string(http_code);
      return out;
    }
    auto items = parse_propfind_xml(body);
    std::string base = remote_dir;
    while (!base.empty() && base.front() == '/') base.erase(base.begin());
    while (!base.empty() && base.back() == '/') base.pop_back();
    for (const auto& it : items) {
      if (it.href == base) continue;  // skip self
      DirEntry e;
      e.name = basename_of(it.href);
      if (e.name.empty()) continue;
      e.is_dir = it.is_collection;
      e.size = it.content_length;
      e.mtime = it.last_modified;
      out.entries.push_back(e);
    }
    out.success = true;
    return out;
  }

  bool walk_remote(const std::string& remote_dir, std::map<std::string, RemoteEntry>* out) {
    ListResult lr = propfind(remote_dir);
    if (!lr.success) return false;
    for (const auto& e : lr.entries) {
      if (e.name == ".quicftp") continue;
      std::string rel = join_remote(remote_dir, e.name);
      while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
      if (path_under_quicftp(rel)) continue;
      RemoteEntry re;
      re.path = rel;
      re.is_dir = e.is_dir;
      re.size = e.size;
      re.mtime = e.mtime;
      if (!e.is_dir) re.checksum = read_sum_sidecar(rel);
      (*out)[rel] = re;
      if (e.is_dir) {
        if (!walk_remote(rel, out)) return false;
      }
    }
    return true;
  }

  bool walk_local(const std::string& local_dir, const std::string& prefix,
                  std::map<std::string, RemoteEntry>* out, std::string* err) {
    std::error_code ec;
    if (!fs::exists(local_dir, ec)) {
      if (err) *err = "Local path not found: " + local_dir;
      return false;
    }
    for (auto it = fs::recursive_directory_iterator(local_dir, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      const auto& p = it->path();
      auto rel = fs::relative(p, local_dir, ec);
      if (ec) continue;
      std::string r = join_remote(prefix, rel.generic_string());
      while (!r.empty() && r.front() == '/') r.erase(r.begin());
      if (path_under_quicftp(r)) continue;
      if (it->is_symlink()) {
        auto target = fs::weakly_canonical(p, ec);
        auto root = fs::weakly_canonical(local_dir, ec);
        if (ec || target.string().rfind(root.string(), 0) != 0) continue;
      }
      RemoteEntry re;
      re.path = r;
      if (it->is_directory()) {
        re.is_dir = true;
      } else if (it->is_regular_file()) {
        re.size = static_cast<size_t>(it->file_size());
        struct stat st {};
        if (stat(p.c_str(), &st) == 0) re.mtime = static_cast<int64_t>(st.st_mtime);
        re.checksum = sha256_file(p.string());
      } else {
        continue;
      }
      (*out)[r] = re;
    }
    return true;
  }
};

Client::Client() : impl_(std::make_unique<Impl>()) {}
Client::~Client() = default;

bool Client::connect(const std::string& server_url) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  std::string url = server_url;
  if (!url.empty() && url.back() == '/') url.pop_back();
  if (url.find("://") == std::string::npos) url = "https://" + url;
  impl_->server_url_ = url;
  return true;
}

bool Client::authenticate(const std::string& cert_path, const std::string& key_path) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  if (!fs::exists(cert_path)) {
    std::cerr << "Certificate not found: " << cert_path << std::endl;
    return false;
  }
  impl_->cert_path_ = cert_path;
  impl_->key_path_ = key_path;
  return true;
}

void Client::set_verbose(bool verbose) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->verbose_ = verbose;
}
void Client::set_progress_callback(ProgressCallback callback) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->progress_callback_ = std::move(callback);
}
void Client::set_ca_cert(const std::string& ca_path) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->ca_cert_path_ = ca_path;
  if (!ca_path.empty()) impl_->insecure_ = false;
}
void Client::set_insecure(bool insecure) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->insecure_ = insecure;
}
void Client::set_bandwidth_limit(size_t upload_bps, size_t download_bps) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->upload_bps_ = upload_bps;
  impl_->download_bps_ = download_bps;
}
void Client::set_resume(bool enabled) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->resume_ = enabled;
}
void Client::set_chunk_size(size_t bytes) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  if (bytes > 0) impl_->chunk_size_ = bytes;
}
void Client::set_transfers(size_t n) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  if (n > 0) impl_->transfers_ = n;
}
void Client::set_retries(int n) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  if (n > 0) impl_->retries_ = n;
}
void Client::set_verify_checksum(bool enabled) {
  std::lock_guard<std::mutex> lock(impl_->mutex_);
  impl_->verify_checksum_ = enabled;
}
void Client::cancel() { impl_->cancel_.store(true); }

TransferResult Client::upload(const std::string& local_path, const std::string& remote_path) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected. Call connect() first.");
  impl_->cancel_.store(false);
  std::string remote = remote_path.empty() ? basename_of(local_path) : remote_path;
  return impl_->with_retries([&]() {
    std::error_code ec;
    auto sz = fs::file_size(local_path, ec);
    if (ec) return TransferResult::fail(ErrorCode::FileOpenError, ec.message());
    if (sz > impl_->chunk_size_) return impl_->upload_chunked(local_path, remote);
    return impl_->upload_simple(local_path, remote);
  });
}

TransferResult Client::download(const std::string& remote_path, const std::string& local_path) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected. Call connect() first.");
  impl_->cancel_.store(false);

  return impl_->with_retries([&]() {
    fs::path dest(local_path);
    if (dest.has_parent_path()) {
      std::error_code ec;
      fs::create_directories(dest.parent_path(), ec);
      if (ec)
        return TransferResult::fail(ErrorCode::FileOpenError,
                                    "Cannot create directory: " + ec.message());
    }
    fs::path tmp = dest;
    tmp += ".quicftp.partial";

    size_t resume_off = 0;
    std::ios::openmode mode = std::ios::binary | std::ios::trunc;
    if (impl_->resume_ && fs::exists(tmp)) {
      resume_off = static_cast<size_t>(fs::file_size(tmp));
      mode = std::ios::binary | std::ios::app;
    } else if (impl_->resume_ && fs::exists(dest)) {
      // Resume into existing dest via temp copy? Spec: partial file — use .partial
    }

    std::string range;
    if (resume_off > 0) range = "Range: bytes=" + std::to_string(resume_off) + "-";

    std::ofstream out(tmp, mode);
    if (!out)
      return TransferResult::fail(ErrorCode::FileOpenError,
                                  "Could not open local file for writing: " + tmp.string());

    long http = 0;
    auto result = impl_->http_get_to_stream(impl_->files_url(remote_path), out, range, resume_off,
                                            remote_path, &http);
    out.close();

    if (http == 416) {
      long cl = impl_->http_head_length(impl_->files_url(remote_path));
      if (cl >= 0 && static_cast<size_t>(cl) == resume_off) {
        // already complete in partial
        result = TransferResult::ok(resume_off);
        result.http_status = 416;
      } else {
        fs::remove(tmp);
        return TransferResult::fail(ErrorCode::DownloadFailed, "HTTP 416", 416);
      }
    } else if (http == 200 && resume_off > 0) {
      // Server ignored Range — restart
      out.open(tmp, std::ios::binary | std::ios::trunc);
      if (!out) {
        fs::remove(tmp);
        return TransferResult::fail(ErrorCode::FileOpenError, "Cannot rewrite partial");
      }
      result = impl_->http_get_to_stream(impl_->files_url(remote_path), out, "", 0, remote_path,
                                         &http);
      out.close();
      if (!result.success) {
        fs::remove(tmp);
        return result;
      }
    } else if (!result.success) {
      fs::remove(tmp);
      return result;
    }

    if (impl_->verify_checksum_) {
      std::string expect = impl_->read_sum_sidecar(remote_path);
      if (!expect.empty()) {
        std::string got = sha256_file(tmp.string());
        if (got != expect) {
          fs::remove(tmp);
          return TransferResult::fail(ErrorCode::ChecksumMismatch,
                                      "Checksum mismatch for " + remote_path);
        }
      }
    }

    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
      fs::remove(dest, ec);
      fs::rename(tmp, dest, ec);
      if (ec) {
        fs::remove(tmp);
        return TransferResult::fail(ErrorCode::FileOpenError, "Rename failed: " + ec.message());
      }
    }
    return result;
  });
}

BatchTransferResult Client::upload_batch(
    const std::vector<std::pair<std::string, std::string>>& files) {
  BatchTransferResult batch;
  if (files.empty()) {
    batch.all_success = true;
    return batch;
  }
  for (const auto& [local, remote] : files) {
    auto r = upload(local, remote.empty() ? basename_of(local) : remote);
    batch.results.push_back({local, r});
    if (r.success) batch.succeeded_count++;
    else batch.failed_count++;
  }
  batch.all_success = batch.failed_count == 0;
  return batch;
}

BatchTransferResult Client::download_batch(
    const std::vector<std::pair<std::string, std::string>>& files) {
  BatchTransferResult batch;
  if (files.empty()) {
    batch.all_success = true;
    return batch;
  }
  for (const auto& [remote, local] : files) {
    auto r = download(remote, local.empty() ? remote : local);
    batch.results.push_back({remote, r});
    if (r.success) batch.succeeded_count++;
    else batch.failed_count++;
  }
  batch.all_success = batch.failed_count == 0;
  return batch;
}

bool Client::upload_file(const std::string& local_path, const std::string& remote_path) {
  auto result = upload(local_path, remote_path);
  if (!result.success) std::cerr << "Upload failed: " << result.message << std::endl;
  return result.success;
}
bool Client::download_file(const std::string& remote_path, const std::string& local_path) {
  auto result = download(remote_path, local_path);
  if (!result.success) std::cerr << "Download failed: " << result.message << std::endl;
  return result.success;
}
bool Client::upload_files(const std::vector<std::pair<std::string, std::string>>& files) {
  return upload_batch(files).all_success;
}
bool Client::download_files(const std::vector<std::pair<std::string, std::string>>& files) {
  return download_batch(files).all_success;
}

ListResult Client::list(const std::string& remote_dir) {
  ListResult out;
  if (impl_->server_url_.empty()) {
    out.error = ErrorCode::NotConnected;
    out.message = "Not connected";
    return out;
  }
  for (int attempt = 0; attempt < impl_->retries_; ++attempt) {
    out = impl_->propfind(remote_dir);
    if (out.success) return out;
    if (!is_transient_failure(out.error, out.http_status)) return out;
    if (attempt + 1 >= impl_->retries_) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(retry_backoff_ms(attempt)));
  }
  return out;
}

TransferResult Client::mkdir(const std::string& remote_dir) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected");
  return impl_->with_retries([&]() {
    impl_->ensure_remote_parents(remote_dir + "/x");
    return impl_->http_mkcol(impl_->files_url(remote_dir));
  });
}

TransferResult Client::remove(const std::string& remote_path) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected");
  return impl_->with_retries([&]() { return impl_->http_delete(impl_->files_url(remote_path)); });
}

TransferResult Client::move(const std::string& from, const std::string& to) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected");
  return impl_->with_retries([&]() {
    impl_->ensure_remote_parents(to);
    return impl_->http_move(impl_->files_url(from), impl_->files_url(to));
  });
}

TransferResult Client::abort_upload(const std::string& upload_id) {
  if (impl_->server_url_.empty())
    return TransferResult::fail(ErrorCode::NotConnected, "Not connected");
  if (upload_id.empty() || upload_id.find("..") != std::string::npos ||
      upload_id.find('/') != std::string::npos) {
    return TransferResult::fail(ErrorCode::InvalidArgument, "Invalid upload id");
  }
  return impl_->http_delete(impl_->files_url(".quicftp/uploads/" + upload_id));
}

SyncResult Client::sync_push(const std::string& local_dir, const std::string& remote_dir,
                             bool dry_run, bool do_delete, bool checksum, bool checksum_strict) {
  SyncResult sr;
  if (impl_->server_url_.empty()) {
    sr.error = ErrorCode::NotConnected;
    sr.message = "Not connected";
    return sr;
  }
  std::map<std::string, RemoteEntry> src, dst;
  std::string err;
  std::string prefix = remote_dir;
  while (!prefix.empty() && prefix.front() == '/') prefix.erase(prefix.begin());
  while (!prefix.empty() && prefix.back() == '/') prefix.pop_back();

  if (!impl_->walk_local(local_dir, prefix, &src, &err)) {
    sr.error = ErrorCode::FileOpenError;
    sr.message = err;
    return sr;
  }
  // Ensure remote root exists in dest map for comparison; walk may 404 on empty
  {
    ListResult root = impl_->propfind(prefix);
    if (root.success || root.http_status == 404) {
      if (!impl_->walk_remote(prefix, &dst) && root.http_status != 404) {
        // empty remote is ok
      }
    }
  }
  // If remote dir missing, dest stays empty
  if (!prefix.empty()) {
    ListResult check = impl_->propfind(prefix);
    if (!check.success && check.http_status != 404) {
      sr.error = check.error;
      sr.message = check.message;
      return sr;
    }
    if (check.success) {
      dst.clear();
      if (!impl_->walk_remote(prefix, &dst)) {
        sr.error = ErrorCode::ServerError;
        sr.message = "Failed to walk remote";
        return sr;
      }
    }
  } else {
    dst.clear();
    impl_->walk_remote("", &dst);
  }

  SyncOptions opts;
  opts.use_checksum = checksum;
  opts.checksum_strict = checksum_strict;
  opts.do_delete = do_delete;
  std::vector<std::string> warnings;
  auto plan = plan_sync(src, dst, opts, &warnings);
  for (const auto& w : warnings) {
    if (checksum_strict) {
      sr.error = ErrorCode::ChecksumMismatch;
      sr.message = w;
      return sr;
    }
    if (impl_->verbose_) std::cerr << "Warning: " << w << std::endl;
  }

  // Order: mkdirs first, then copies, then deletes
  std::vector<SyncItem> mkdirs, copies, deletes;
  for (const auto& it : plan) {
    if (it.action == SyncAction::Mkdir) mkdirs.push_back(it);
    else if (it.action == SyncAction::Copy) copies.push_back(it);
    else if (it.action == SyncAction::Delete) deletes.push_back(it);
    else sr.skipped++;
  }
  auto emit = [&](const SyncItem& it, const char* verb) {
    sr.planned.push_back(std::string(verb) + " " + it.relative_path + " (" + it.reason + ")");
  };

  for (const auto& it : mkdirs) {
    emit(it, "mkdir");
    if (dry_run) continue;
    auto r = mkdir(it.relative_path);
    if (!r.success) {
      sr.error = r.error;
      sr.message = r.message;
      return sr;
    }
  }
  for (const auto& it : copies) {
    emit(it, "upload");
    if (dry_run) continue;
    // Map remote path back to local
    std::string local_rel = it.relative_path;
    if (!prefix.empty() && local_rel.rfind(prefix, 0) == 0) {
      local_rel = local_rel.substr(prefix.size());
      while (!local_rel.empty() && local_rel.front() == '/') local_rel.erase(local_rel.begin());
    }
    fs::path local_file = fs::path(local_dir) / local_rel;
    auto r = upload(local_file.string(), it.relative_path);
    if (!r.success) {
      sr.error = r.error;
      sr.message = r.message;
      return sr;
    }
    sr.copied++;
  }
  for (const auto& it : deletes) {
    emit(it, "delete");
    if (dry_run) continue;
    auto r = remove(it.relative_path);
    if (!r.success) {
      sr.error = r.error;
      sr.message = r.message;
      return sr;
    }
    sr.deleted++;
  }
  sr.success = true;
  return sr;
}

SyncResult Client::sync_pull(const std::string& remote_dir, const std::string& local_dir,
                             bool dry_run, bool do_delete, bool checksum, bool checksum_strict) {
  SyncResult sr;
  if (impl_->server_url_.empty()) {
    sr.error = ErrorCode::NotConnected;
    sr.message = "Not connected";
    return sr;
  }
  std::map<std::string, RemoteEntry> src, dst;
  std::string prefix = remote_dir;
  while (!prefix.empty() && prefix.front() == '/') prefix.erase(prefix.begin());
  while (!prefix.empty() && prefix.back() == '/') prefix.pop_back();

  if (!impl_->walk_remote(prefix, &src)) {
    // Try empty
    ListResult check = impl_->propfind(prefix);
    if (!check.success && check.http_status != 404) {
      sr.error = check.error;
      sr.message = check.message;
      return sr;
    }
  }
  std::string err;
  if (fs::exists(local_dir)) {
    if (!impl_->walk_local(local_dir, prefix, &dst, &err)) {
      sr.error = ErrorCode::FileOpenError;
      sr.message = err;
      return sr;
    }
  }

  SyncOptions opts;
  opts.use_checksum = checksum;
  opts.checksum_strict = checksum_strict;
  opts.do_delete = do_delete;
  std::vector<std::string> warnings;
  auto plan = plan_sync(src, dst, opts, &warnings);
  for (const auto& w : warnings) {
    if (checksum_strict) {
      sr.error = ErrorCode::ChecksumMismatch;
      sr.message = w;
      return sr;
    }
    if (impl_->verbose_) std::cerr << "Warning: " << w << std::endl;
  }

  for (const auto& it : plan) {
    if (it.action == SyncAction::Skip) {
      sr.skipped++;
      continue;
    }
    if (it.action == SyncAction::Mkdir) {
      sr.planned.push_back("mkdir " + it.relative_path);
      if (dry_run) continue;
      std::string local_rel = it.relative_path;
      if (!prefix.empty() && local_rel.rfind(prefix, 0) == 0) {
        local_rel = local_rel.substr(prefix.size());
        while (!local_rel.empty() && local_rel.front() == '/') local_rel.erase(local_rel.begin());
      }
      fs::create_directories(fs::path(local_dir) / local_rel);
      continue;
    }
    if (it.action == SyncAction::Copy) {
      sr.planned.push_back("download " + it.relative_path);
      if (dry_run) continue;
      std::string local_rel = it.relative_path;
      if (!prefix.empty() && local_rel.rfind(prefix, 0) == 0) {
        local_rel = local_rel.substr(prefix.size());
        while (!local_rel.empty() && local_rel.front() == '/') local_rel.erase(local_rel.begin());
      }
      fs::path local_file = fs::path(local_dir) / local_rel;
      fs::create_directories(local_file.parent_path());
      auto r = download(it.relative_path, local_file.string());
      if (!r.success) {
        sr.error = r.error;
        sr.message = r.message;
        return sr;
      }
      sr.copied++;
      continue;
    }
    if (it.action == SyncAction::Delete) {
      sr.planned.push_back("delete " + it.relative_path);
      if (dry_run) continue;
      std::string local_rel = it.relative_path;
      if (!prefix.empty() && local_rel.rfind(prefix, 0) == 0) {
        local_rel = local_rel.substr(prefix.size());
        while (!local_rel.empty() && local_rel.front() == '/') local_rel.erase(local_rel.begin());
      }
      fs::remove_all(fs::path(local_dir) / local_rel);
      sr.deleted++;
    }
  }
  sr.success = true;
  return sr;
}

}  // namespace quicftp
