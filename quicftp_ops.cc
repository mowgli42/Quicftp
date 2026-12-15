#include "quicftp_ops.h"

#include <openssl/evp.h>
#include <time.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace quicftp {
namespace {

std::string to_hex(const unsigned char* dig, unsigned len) {
  static const char* k = "0123456789abcdef";
  std::string out;
  out.resize(len * 2);
  for (unsigned i = 0; i < len; ++i) {
    out[i * 2] = k[dig[i] >> 4];
    out[i * 2 + 1] = k[dig[i] & 0xf];
  }
  return out;
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

// Extract "key": "value" or "key": true/false/number from a flat JSON object body.
std::string json_string_field(const std::string& obj, const std::string& key) {
  std::string pat = "\"" + key + "\"";
  auto pos = obj.find(pat);
  if (pos == std::string::npos) return {};
  pos = obj.find(':', pos + pat.size());
  if (pos == std::string::npos) return {};
  ++pos;
  while (pos < obj.size() && std::isspace(static_cast<unsigned char>(obj[pos]))) ++pos;
  if (pos >= obj.size() || obj[pos] != '"') return {};
  ++pos;
  std::string out;
  while (pos < obj.size() && obj[pos] != '"') {
    if (obj[pos] == '\\' && pos + 1 < obj.size()) {
      out.push_back(obj[pos + 1]);
      pos += 2;
    } else {
      out.push_back(obj[pos++]);
    }
  }
  return out;
}

bool json_bool_field(const std::string& obj, const std::string& key, bool* found = nullptr) {
  std::string pat = "\"" + key + "\"";
  auto pos = obj.find(pat);
  if (pos == std::string::npos) {
    if (found) *found = false;
    return false;
  }
  pos = obj.find(':', pos + pat.size());
  if (pos == std::string::npos) {
    if (found) *found = false;
    return false;
  }
  ++pos;
  while (pos < obj.size() && std::isspace(static_cast<unsigned char>(obj[pos]))) ++pos;
  if (found) *found = true;
  if (obj.compare(pos, 4, "true") == 0) return true;
  if (obj.compare(pos, 5, "false") == 0) return false;
  if (found) *found = false;
  return false;
}

size_t json_size_field(const std::string& obj, const std::string& key, size_t def) {
  std::string pat = "\"" + key + "\"";
  auto pos = obj.find(pat);
  if (pos == std::string::npos) return def;
  pos = obj.find(':', pos + pat.size());
  if (pos == std::string::npos) return def;
  ++pos;
  while (pos < obj.size() && std::isspace(static_cast<unsigned char>(obj[pos]))) ++pos;
  if (pos >= obj.size() || !std::isdigit(static_cast<unsigned char>(obj[pos]))) return def;
  return static_cast<size_t>(std::strtoull(obj.c_str() + pos, nullptr, 10));
}

int json_int_field(const std::string& obj, const std::string& key, int def) {
  return static_cast<int>(json_size_field(obj, key, static_cast<size_t>(def)));
}

std::string url_decode(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size()) {
      char hex[3] = {in[i + 1], in[i + 2], 0};
      out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
      i += 2;
    } else if (in[i] == '+') {
      out.push_back(' ');
    } else {
      out.push_back(in[i]);
    }
  }
  return out;
}

int64_t parse_http_date(const std::string& s) {
  // Prefer RFC1123 via strptime if available; else 0.
  std::tm tm{};
  const char* r = strptime(s.c_str(), "%a, %d %b %Y %H:%M:%S", &tm);
  if (!r) return 0;
  return static_cast<int64_t>(timegm(&tm));
}

}  // namespace

std::string sha256_hex(const void* data, size_t len) {
  unsigned char dig[EVP_MAX_MD_SIZE];
  unsigned dig_len = 0;
  if (!EVP_Digest(data, len, dig, &dig_len, EVP_sha256(), nullptr)) return {};
  return to_hex(dig, dig_len);
}

std::string sha256_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  if (!ctx) return {};
  if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1) {
    EVP_MD_CTX_free(ctx);
    return {};
  }
  char buf[1 << 16];
  while (in) {
    in.read(buf, sizeof(buf));
    std::streamsize n = in.gcount();
    if (n > 0 && EVP_DigestUpdate(ctx, buf, static_cast<size_t>(n)) != 1) {
      EVP_MD_CTX_free(ctx);
      return {};
    }
  }
  unsigned char dig[EVP_MAX_MD_SIZE];
  unsigned dig_len = 0;
  if (EVP_DigestFinal_ex(ctx, dig, &dig_len) != 1) {
    EVP_MD_CTX_free(ctx);
    return {};
  }
  EVP_MD_CTX_free(ctx);
  return to_hex(dig, dig_len);
}

bool is_transient_failure(ErrorCode code, long http_status) {
  if (code == ErrorCode::ConnectionFailed || code == ErrorCode::Timeout ||
      code == ErrorCode::SSLError) {
    return true;
  }
  if (http_status == 408 || http_status == 429 || http_status == 500 ||
      http_status == 502 || http_status == 503 || http_status == 504) {
    return true;
  }
  return false;
}

int retry_backoff_ms(int failure_index) {
  // 200, 400, 800, ... capped at 10000. Jitter is applied by caller if desired.
  int ms = 200;
  for (int i = 0; i < failure_index; ++i) {
    if (ms >= 10000) return 10000;
    ms *= 2;
  }
  return std::min(ms, 10000);
}

bool path_under_quicftp(const std::string& relative_path) {
  std::string p = relative_path;
  while (!p.empty() && p.front() == '/') p.erase(p.begin());
  return p == ".quicftp" || p.rfind(".quicftp/", 0) == 0;
}

bool safe_destination_path(const std::string& dest) {
  if (dest.empty() || dest[0] == '/' || dest.find("..") != std::string::npos) return false;
  if (path_under_quicftp(dest)) return false;
  return true;
}

std::string default_config_path() {
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  if (xdg && *xdg) return std::string(xdg) + "/quicftp/config.json";
  const char* home = std::getenv("HOME");
  if (home && *home) return std::string(home) + "/.config/quicftp/config.json";
  return "quicftp.json";
}

std::optional<AppConfig> load_config_file(const std::string& path) {
  std::ifstream in(path);
  if (!in) return std::nullopt;
  std::stringstream ss;
  ss << in.rdbuf();
  std::string text = ss.str();
  AppConfig cfg;

  // Find "remotes" object
  auto remotes_pos = text.find("\"remotes\"");
  if (remotes_pos == std::string::npos) return cfg;
  auto brace = text.find('{', remotes_pos);
  if (brace == std::string::npos) return cfg;

  // Walk top-level remotes keys: "name": { ... }
  size_t i = brace + 1;
  while (i < text.size()) {
    while (i < text.size() && (std::isspace(static_cast<unsigned char>(text[i])) || text[i] == ',')) ++i;
    if (i >= text.size() || text[i] == '}') break;
    if (text[i] != '"') break;
    ++i;
    size_t name_end = text.find('"', i);
    if (name_end == std::string::npos) break;
    std::string name = text.substr(i, name_end - i);
    i = name_end + 1;
    auto obj_start = text.find('{', i);
    if (obj_start == std::string::npos) break;
    int depth = 0;
    size_t obj_end = obj_start;
    for (; obj_end < text.size(); ++obj_end) {
      if (text[obj_end] == '{') ++depth;
      else if (text[obj_end] == '}') {
        --depth;
        if (depth == 0) break;
      }
    }
    if (depth != 0) break;
    std::string obj = text.substr(obj_start, obj_end - obj_start + 1);
    RemoteConfig rc;
    rc.url = json_string_field(obj, "url");
    rc.ca_cert = json_string_field(obj, "ca_cert");
    rc.cert = json_string_field(obj, "cert");
    rc.key = json_string_field(obj, "key");
    bool found = false;
    rc.insecure = json_bool_field(obj, "insecure", &found);
    rc.insecure_set = found;
    rc.transfers = json_size_field(obj, "transfers", rc.transfers);
    rc.chunk_size = json_size_field(obj, "chunk_size", rc.chunk_size);
    rc.retries = json_int_field(obj, "retries", rc.retries);
    cfg.remotes[name] = rc;
    i = obj_end + 1;
  }
  return cfg;
}

std::optional<AppConfig> load_config(const std::string& explicit_path) {
  if (!explicit_path.empty()) return load_config_file(explicit_path);
  if (std::filesystem::exists("quicftp.json")) return load_config_file("quicftp.json");
  std::string def = default_config_path();
  if (std::filesystem::exists(def)) return load_config_file(def);
  return AppConfig{};
}

std::vector<SyncItem> plan_sync(const std::map<std::string, RemoteEntry>& source,
                                const std::map<std::string, RemoteEntry>& dest,
                                const SyncOptions& opts,
                                std::vector<std::string>* warnings) {
  std::vector<SyncItem> plan;

  auto consider_src = [&](const RemoteEntry& s) {
    if (path_under_quicftp(s.path)) return;
    auto it = dest.find(s.path);
    if (s.is_dir) {
      if (it == dest.end() || !it->second.is_dir) {
        plan.push_back({SyncAction::Mkdir, s.path, "missing directory"});
      }
      return;
    }
    if (it == dest.end() || it->second.is_dir) {
      plan.push_back({SyncAction::Copy, s.path, "missing on destination"});
      return;
    }
    const RemoteEntry& d = it->second;
    if (opts.use_checksum || opts.checksum_strict) {
      if (!s.checksum.empty() && !d.checksum.empty()) {
        if (s.checksum == d.checksum) {
          plan.push_back({SyncAction::Skip, s.path, "checksum match"});
          return;
        }
        plan.push_back({SyncAction::Copy, s.path, "checksum differs"});
        return;
      }
      if (opts.checksum_strict) {
        plan.push_back({SyncAction::Copy, s.path, "checksum missing (strict)"});
        // Strict: caller fails the path; we still emit Copy so sync can surface the error.
        if (warnings) warnings->push_back(s.path + ": missing checksum (strict)");
        return;
      }
      if (warnings) warnings->push_back(s.path + ": missing checksum, falling back to size+mtime");
    }
    if (s.size != d.size || (s.mtime != 0 && d.mtime != 0 && s.mtime != d.mtime)) {
      plan.push_back({SyncAction::Copy, s.path, "size or mtime differs"});
    } else if (s.mtime == 0 || d.mtime == 0) {
      if (s.size != d.size) {
        plan.push_back({SyncAction::Copy, s.path, "size differs"});
      } else {
        plan.push_back({SyncAction::Skip, s.path, "size match (mtime unknown)"});
      }
    } else {
      plan.push_back({SyncAction::Skip, s.path, "size+mtime match"});
    }
  };

  for (const auto& [_, s] : source) consider_src(s);

  if (opts.do_delete) {
    for (const auto& [path, d] : dest) {
      if (path_under_quicftp(path)) continue;
      if (source.find(path) == source.end()) {
        plan.push_back({SyncAction::Delete, path, "not in source"});
      }
    }
  }
  return plan;
}

std::string manifest_to_json(const UploadManifest& m) {
  std::ostringstream o;
  o << "{\"id\":\"" << m.id << "\",\"destination\":\"" << m.destination
    << "\",\"total_size\":" << m.total_size << ",\"chunk_size\":" << m.chunk_size
    << ",\"overall_sha256\":\"" << m.overall_sha256 << "\",\"chunk_sha256\":[";
  for (size_t i = 0; i < m.chunk_sha256.size(); ++i) {
    if (i) o << ',';
    o << '"' << m.chunk_sha256[i] << '"';
  }
  o << "]}";
  return o.str();
}

std::optional<UploadManifest> manifest_from_json(const std::string& json) {
  UploadManifest m;
  m.id = json_string_field(json, "id");
  m.destination = json_string_field(json, "destination");
  m.overall_sha256 = json_string_field(json, "overall_sha256");
  m.total_size = json_size_field(json, "total_size", 0);
  m.chunk_size = json_size_field(json, "chunk_size", 0);
  auto arr = json.find("\"chunk_sha256\"");
  if (arr != std::string::npos) {
    auto lb = json.find('[', arr);
    auto rb = json.find(']', lb);
    if (lb != std::string::npos && rb != std::string::npos) {
      size_t p = lb + 1;
      while (p < rb) {
        auto q1 = json.find('"', p);
        if (q1 == std::string::npos || q1 >= rb) break;
        auto q2 = json.find('"', q1 + 1);
        if (q2 == std::string::npos || q2 >= rb) break;
        m.chunk_sha256.push_back(json.substr(q1 + 1, q2 - q1 - 1));
        p = q2 + 1;
      }
    }
  }
  if (m.destination.empty() || m.chunk_size == 0) return std::nullopt;
  return m;
}

std::vector<PropfindItem> parse_propfind_xml(const std::string& xml,
                                            const std::string& files_prefix) {
  std::vector<PropfindItem> items;
  size_t pos = 0;
  while (true) {
    auto rs = xml.find("response", pos);
    if (rs == std::string::npos) break;
    // Find enclosing <...response>
    auto start = xml.rfind('<', rs);
    if (start == std::string::npos) {
      pos = rs + 8;
      continue;
    }
    auto gt = xml.find('>', start);
    if (gt == std::string::npos) break;
    auto end_tag = xml.find("response>", gt);
    if (end_tag == std::string::npos) break;
    auto end = end_tag + 9;
    std::string block = xml.substr(start, end - start);

    PropfindItem item;
    // href
    auto href_pos = block.find("href");
    if (href_pos != std::string::npos) {
      auto hgt = block.find('>', href_pos);
      auto hclose = block.find("href>", hgt);
      if (hgt != std::string::npos && hclose != std::string::npos) {
        auto lt = block.rfind('<', hclose);
        std::string href = trim(block.substr(hgt + 1, lt - (hgt + 1)));
        href = url_decode(href);
        // Strip files prefix
        std::string path = href;
        if (path.rfind(files_prefix, 0) == 0) path = path.substr(files_prefix.size());
        while (!path.empty() && path.front() == '/') path.erase(path.begin());
        while (!path.empty() && path.back() == '/') path.pop_back();
        item.href = path;
      }
    }
    item.is_collection = block.find("collection") != std::string::npos &&
                         block.find("resourcetype") != std::string::npos;
    // getcontentlength
    auto cl = block.find("getcontentlength");
    if (cl != std::string::npos) {
      auto cgt = block.find('>', cl);
      auto cclose = block.find("getcontentlength>", cgt);
      if (cgt != std::string::npos && cclose != std::string::npos) {
        auto lt = block.rfind('<', cclose);
        std::string num = trim(block.substr(cgt + 1, lt - (cgt + 1)));
        item.content_length = static_cast<size_t>(std::strtoull(num.c_str(), nullptr, 10));
      }
    }
    auto lm = block.find("getlastmodified");
    if (lm != std::string::npos) {
      auto lgt = block.find('>', lm);
      auto lclose = block.find("getlastmodified>", lgt);
      if (lgt != std::string::npos && lclose != std::string::npos) {
        auto lt = block.rfind('<', lclose);
        std::string date = trim(block.substr(lgt + 1, lt - (lgt + 1)));
        item.last_modified = parse_http_date(date);
      }
    }
    if (!item.href.empty() || item.is_collection) items.push_back(item);
    pos = end;
  }
  return items;
}

namespace {

size_t edit_distance(const std::string& a, const std::string& b) {
  const size_t n = a.size(), m = b.size();
  std::vector<size_t> prev(m + 1), cur(m + 1);
  for (size_t j = 0; j <= m; ++j) prev[j] = j;
  for (size_t i = 1; i <= n; ++i) {
    cur[0] = i;
    for (size_t j = 1; j <= m; ++j) {
      size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
      cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
    }
    prev.swap(cur);
  }
  return prev[m];
}

std::string basename_of(const std::string& path) {
  auto pos = path.find_last_of('/');
  if (pos == std::string::npos) return path;
  if (pos + 1 >= path.size()) return path;
  return path.substr(pos + 1);
}

}  // namespace

std::vector<std::string> rank_path_suggestions(const std::string& typed,
                                              const std::vector<std::string>& candidates,
                                              size_t limit) {
  if (typed.empty() || candidates.empty() || limit == 0) return {};
  struct Scored {
    size_t dist;
    std::string path;
  };
  std::vector<Scored> scored;
  scored.reserve(candidates.size());
  const std::string typed_base = basename_of(typed);
  for (const auto& c : candidates) {
    if (c == typed) continue;
    size_t d = std::min(edit_distance(typed, c), edit_distance(typed_base, basename_of(c)));
    // Ignore wild mismatches (more than half the longer string, min 3).
    size_t longer = std::max(typed.size(), c.size());
    size_t max_d = std::max<size_t>(3, longer / 2);
    if (d > max_d) continue;
    scored.push_back({d, c});
  }
  std::sort(scored.begin(), scored.end(), [](const Scored& x, const Scored& y) {
    if (x.dist != y.dist) return x.dist < y.dist;
    return x.path < y.path;
  });
  std::vector<std::string> out;
  for (const auto& s : scored) {
    out.push_back(s.path);
    if (out.size() >= limit) break;
  }
  return out;
}

}  // namespace quicftp
