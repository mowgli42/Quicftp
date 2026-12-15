#include "qfc_interactive.h"

#include "quicftp_client.h"
#include "quicftp_ops.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace quicftp {
namespace {

namespace fs = std::filesystem;

struct ProgressState {
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

ProgressState g_progress;

void progress_callback(const std::string& file, size_t transferred, size_t total) {
  using clock = std::chrono::steady_clock;
  auto now = clock::now();
  double secs = std::chrono::duration<double>(now - g_progress.start).count();
  if (secs < 0.01) secs = 0.01;
  double rate = static_cast<double>(transferred) / secs;
  std::cerr << "\r  " << file << ": " << transferred;
  if (total > 0) {
    int pct = static_cast<int>((transferred * 100) / total);
    std::cerr << "/" << total << " (" << pct << "%)";
    if (rate > 0 && transferred < total) {
      double eta = static_cast<double>(total - transferred) / rate;
      std::cerr << " " << static_cast<long>(rate) << " B/s ETA " << static_cast<long>(eta) << "s";
    } else {
      std::cerr << " " << static_cast<long>(rate) << " B/s";
    }
  }
  std::cerr << std::flush;
  if (total > 0 && transferred >= total) std::cerr << std::endl;
}

bool stdin_ok() { return static_cast<bool>(std::cin); }

std::string trim(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  return s.substr(i);
}

std::string prompt_line(const std::string& label, const std::string& def) {
  std::cerr << label;
  if (!def.empty()) std::cerr << " [" << def << "]";
  std::cerr << ": " << std::flush;
  std::string line;
  if (!std::getline(std::cin, line)) return std::string();
  line = trim(line);
  if (line.empty()) return def;
  return line;
}

std::string join_remote(const std::string& dest, const std::string& name) {
  if (dest.empty() || dest == ".") return name;
  if (dest == "/") return name;
  if (dest.back() == '/') return dest + name;
  return dest + "/" + name;
}

std::vector<std::string> list_local_files(const fs::path& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return out;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    if (ec) break;
    if (e.is_regular_file()) out.push_back(e.path().filename().string());
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<std::string> list_local_dirs(const fs::path& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return out;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    if (ec) break;
    if (e.is_directory()) out.push_back(e.path().filename().string());
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string resolve_local_path(std::string typed, const std::vector<std::string>& numbered) {
  if (typed.empty()) return typed;
  // Number pick from displayed list
  bool digits = !typed.empty();
  for (char c : typed) {
    if (c < '0' || c > '9') {
      digits = false;
      break;
    }
  }
  if (digits) {
    size_t n = static_cast<size_t>(std::stoul(typed));
    if (n >= 1 && n <= numbered.size()) return numbered[n - 1];
  }
  return typed;
}

std::string recover_path(const std::string& typed, const std::vector<std::string>& candidates,
                         const std::string& kind) {
  auto suggestions = rank_path_suggestions(typed, candidates, 3);
  std::cerr << "! " << kind << " not found: " << typed << "\n";
  if (suggestions.empty()) {
    std::string again = prompt_line("  Type another path (empty cancels)", "");
    return again;
  }
  std::cerr << "  Did you mean?\n";
  for (size_t i = 0; i < suggestions.size(); ++i)
    std::cerr << "    " << (i + 1) << ") " << suggestions[i] << "\n";
  std::cerr << "    " << (suggestions.size() + 1) << ") type a different path\n";
  std::cerr << "    " << (suggestions.size() + 2) << ") cancel\n";
  std::string choice =
      prompt_line("  Enter choice", "1");
  if (choice.empty() && !stdin_ok()) return "";
  if (choice == std::to_string(suggestions.size() + 2) || choice == "c" || choice == "q")
    return "";
  if (choice == std::to_string(suggestions.size() + 1) || choice == "t")
    return prompt_line("  Path", "");
  bool digits = !choice.empty();
  for (char c : choice) {
    if (c < '0' || c > '9') {
      digits = false;
      break;
    }
  }
  if (digits) {
    size_t n = static_cast<size_t>(std::stoul(choice));
    if (n >= 1 && n <= suggestions.size()) return suggestions[n - 1];
  }
  return choice;
}

std::string prompt_local_folder(std::string& last_local) {
  fs::path cwd = fs::current_path();
  std::string def = last_local.empty() ? "." : last_local;
  std::vector<std::string> numbered;
  std::cerr << "  Nearby folders\n";
  auto dirs = list_local_dirs(cwd);
  size_t shown = 0;
  for (const auto& d : dirs) {
    if (shown >= 8) break;
    numbered.push_back(d);
    std::cerr << "    " << numbered.size() << ") ./" << d << "\n";
    ++shown;
  }
  numbered.push_back(".");
  std::cerr << "    " << numbered.size() << ") . (cwd)\n";

  for (;;) {
    std::string raw = prompt_line("Local folder", def);
    if (raw.empty() && !stdin_ok()) return "";
    std::string path = resolve_local_path(raw, numbered);
    std::error_code ec;
    fs::path p = fs::absolute(path, ec);
    if (!ec && fs::is_directory(p, ec)) {
      last_local = p.string();
      auto files = list_local_files(p);
      std::cerr << "  Local: " << p.string() << "  (" << files.size() << " files)\n";
      return p.string();
    }
    std::vector<std::string> cands = numbered;
    for (const auto& d : dirs) cands.push_back(d);
    std::string fixed = recover_path(path, cands, "Local folder");
    if (fixed.empty()) return "";
    def = fixed;
  }
}

std::string prompt_destination(Client& client, std::string& last_dest) {
  std::string def = last_dest.empty() ? "/" : last_dest;
  std::vector<std::string> numbered;
  std::vector<std::string> names;
  auto lr = client.list("");
  std::cerr << "  Remote\n";
  if (lr.success) {
    size_t shown = 0;
    for (const auto& e : lr.entries) {
      if (!e.is_dir) continue;
      if (shown >= 10) break;
      std::string path = e.name;
      numbered.push_back(path);
      names.push_back(path);
      std::cerr << "    " << numbered.size() << ") " << path << "/\n";
      ++shown;
    }
  }
  numbered.push_back("/");
  names.push_back("/");
  std::cerr << "    " << numbered.size() << ") / (root)\n";

  for (;;) {
    std::string raw = prompt_line("Destination folder", def);
    if (raw.empty() && !stdin_ok()) return "";
    std::string path = resolve_local_path(raw, numbered);
    if (path == "/" || path.empty()) {
      last_dest = "/";
      std::cerr << "  Destination: /\n";
      return "/";
    }
    // Strip trailing slash for list check
    std::string check = path;
    while (check.size() > 1 && check.back() == '/') check.pop_back();
    auto parent = check;
    auto slash = parent.find_last_of('/');
    std::string parent_dir = (slash == std::string::npos) ? "" : parent.substr(0, slash);
    std::string leaf = (slash == std::string::npos) ? parent : parent.substr(slash + 1);
    auto pl = client.list(parent_dir);
    bool found = false;
    std::vector<std::string> cands = names;
    if (pl.success) {
      for (const auto& e : pl.entries) {
        cands.push_back(join_remote(parent_dir, e.name));
        if (e.name == leaf && e.is_dir) found = true;
      }
    }
    if (found || check == "/") {
      last_dest = check;
      std::cerr << "  Destination: " << check << "\n";
      return check;
    }
    std::string fixed = recover_path(check, cands, "Destination");
    if (!fixed.empty()) {
      def = fixed;
      continue;
    }
    std::string mk = prompt_line("Create this folder on remote? [y/N]", "N");
    if (mk == "y" || mk == "Y") {
      auto r = client.mkdir(check);
      if (r.success) {
        last_dest = check;
        std::cerr << "  Created " << check << "\n";
        return check;
      }
      std::cerr << "  Error: " << r.message << " [" << error_code_str(r.error) << "]\n";
    }
    return "";
  }
}

int prompt_scope(int& last_scope) {
  std::cerr << "What should we transfer?\n";
  std::cerr << "  1) All files in local folder → destination\n";
  std::cerr << "  2) Sync (one-way push or pull)\n";
  std::cerr << "  3) Individual file(s)\n";
  std::string def = std::to_string(last_scope >= 1 && last_scope <= 3 ? last_scope : 1);
  std::string raw = prompt_line("Enter choice", def);
  if (raw.empty() && !stdin_ok()) return 0;
  if (raw == "1" || raw == "2" || raw == "3") {
    last_scope = std::stoi(raw);
    return last_scope;
  }
  last_scope = 1;
  return 1;
}

std::vector<std::string> prompt_individual_files(const fs::path& local) {
  auto files = list_local_files(local);
  if (files.empty()) {
    std::cerr << "  No files in " << local << "\n";
    return {};
  }
  std::cerr << "Pick file(s)\n";
  for (size_t i = 0; i < files.size(); ++i)
    std::cerr << "  " << (i + 1) << ") " << files[i] << "\n";
  std::string raw = prompt_line("Enter numbers (comma-separated)", "1");
  if (raw.empty() && !stdin_ok()) return {};
  std::vector<std::string> picked;
  std::stringstream ss(raw);
  std::string tok;
  while (std::getline(ss, tok, ',')) {
    tok = trim(tok);
    if (tok.empty()) continue;
    bool digits = true;
    for (char c : tok) {
      if (c < '0' || c > '9') {
        digits = false;
        break;
      }
    }
    if (digits) {
      size_t n = static_cast<size_t>(std::stoul(tok));
      if (n >= 1 && n <= files.size()) picked.push_back(files[n - 1]);
    } else {
      // literal name with recovery
      bool ok = false;
      for (const auto& f : files) {
        if (f == tok) {
          picked.push_back(f);
          ok = true;
          break;
        }
      }
      if (!ok) {
        auto fixed = recover_path(tok, files, "File");
        if (!fixed.empty()) picked.push_back(fixed);
      }
    }
  }
  return picked;
}

bool confirm_plan(const std::string& remote, const std::string& local, const std::string& dest,
                  const std::string& mode, size_t file_count) {
  std::cerr << "\nPlan\n";
  std::cerr << "  Remote       " << remote << "\n";
  std::cerr << "  Mode         " << mode << "\n";
  std::cerr << "  Local        " << local << "\n";
  std::cerr << "  Destination  " << dest << "\n";
  if (file_count > 0) std::cerr << "  Files        " << file_count << "\n";
  std::cerr << "  [y] run   [q] skip this transfer\n";
  std::string ans = prompt_line("Proceed", "y");
  if (ans.empty() && !stdin_ok()) return false;
  if (ans == "q" || ans == "Q") return false;
  return ans.empty() || ans == "y" || ans == "Y" || ans == "yes";
}

int run_upload_files(Client& client, const fs::path& local, const std::string& dest,
                     const std::vector<std::string>& names) {
  if (names.empty()) {
    std::cerr << "  Nothing to upload.\n";
    return 1;
  }
  std::vector<std::pair<std::string, std::string>> pairs;
  for (const auto& n : names) {
    fs::path lp = local / n;
    pairs.push_back({lp.string(), join_remote(dest == "/" ? "" : dest, n)});
  }
  g_progress.start = std::chrono::steady_clock::now();
  auto batch = client.upload_batch(pairs);
  for (const auto& [path, result] : batch.results) {
    if (result.success)
      std::cout << "Uploaded " << path << " (" << result.bytes_transferred << " bytes)\n";
    else {
      std::cerr << "Error [" << path << "]: " << result.message;
      if (result.http_status > 0) std::cerr << " (HTTP " << result.http_status << ")";
      std::cerr << " [" << error_code_str(result.error) << "]\n";
    }
  }
  std::cout << batch.succeeded_count << "/" << batch.results.size()
            << " files uploaded successfully\n";
  return batch.all_success ? 0 : 1;
}

}  // namespace

int run_interactive() {
  std::cerr << "qfc (QuicFiletransferClient) 0.3.0  ·  interactive\n";
  std::cerr << "Enter accepts [defaults].  q quits a prompt when offered.\n\n";

  auto cfg = load_config("");
  std::string server_def = "localhost:443";
  std::vector<std::string> remote_names;
  if (cfg && !cfg->remotes.empty()) {
    std::cerr << "Remotes\n";
    size_t i = 0;
    for (const auto& [name, rc] : cfg->remotes) {
      ++i;
      remote_names.push_back(name);
      std::cerr << "  " << i << ") " << name;
      if (!rc.url.empty()) std::cerr << "  " << rc.url;
      std::cerr << "\n";
    }
    server_def = remote_names.front();
  }

  std::string server_raw = prompt_line("Remote", server_def);
  if (server_raw.empty() && !stdin_ok()) return 1;

  // Number → remote name
  if (!remote_names.empty()) {
    bool digits = !server_raw.empty();
    for (char c : server_raw) {
      if (c < '0' || c > '9') {
        digits = false;
        break;
      }
    }
    if (digits) {
      size_t n = static_cast<size_t>(std::stoul(server_raw));
      if (n >= 1 && n <= remote_names.size()) server_raw = remote_names[n - 1];
    }
  }

  RemoteConfig remote;
  std::string server = server_raw;
  if (cfg && cfg->remotes.count(server_raw)) {
    remote = cfg->remotes[server_raw];
    if (!remote.url.empty()) server = remote.url;
  }

  Client client;
  client.set_resume(true);
  if (remote.chunk_size) client.set_chunk_size(remote.chunk_size);
  if (remote.transfers) client.set_transfers(remote.transfers);
  if (remote.retries) client.set_retries(remote.retries);
  if (!remote.ca_cert.empty())
    client.set_ca_cert(remote.ca_cert);
  else if (remote.insecure_set)
    client.set_insecure(remote.insecure);
  else
    client.set_insecure(true);

  g_progress.start = std::chrono::steady_clock::now();
  client.set_progress_callback(progress_callback);

  if (!client.connect(server)) {
    std::cerr << "Error: Connection setup failed\n";
    return 1;
  }
  if (!remote.cert.empty() && !client.authenticate(remote.cert, remote.key)) {
    std::cerr << "Error: Authentication setup failed\n";
    return 1;
  }
  std::cerr << "Connected to " << server << "\n\n";

  std::string last_local;
  std::string last_dest;
  int last_scope = 1;
  int last_exit = 0;

  for (;;) {
    std::string local = prompt_local_folder(last_local);
    if (local.empty()) {
      std::cerr << "Cancelled.\n";
      break;
    }

    std::string dest = prompt_destination(client, last_dest);
    if (dest.empty()) {
      std::cerr << "Cancelled.\n";
    } else {
      int scope = prompt_scope(last_scope);
      if (scope == 0) break;

      if (scope == 1) {
        auto files = list_local_files(local);
        if (confirm_plan(server, local, dest, "upload all files", files.size())) {
          last_exit = run_upload_files(client, local, dest, files);
        }
      } else if (scope == 2) {
        std::cerr << "Sync direction\n";
        std::cerr << "  1) push  local → remote\n";
        std::cerr << "  2) pull  remote → local\n";
        std::string dir = prompt_line("Enter choice", "1");
        bool dry = false;
        std::string dry_ans = prompt_line("Dry-run only? [y/N]", "N");
        dry = (dry_ans == "y" || dry_ans == "Y");
        std::string mode = (dir == "2") ? "sync pull" : "sync push";
        std::string remote_dir = (dest == "/") ? "" : dest;
        if (confirm_plan(server, local, dest, mode, 0)) {
          SyncResult r;
          if (dir == "2")
            r = client.sync_pull(remote_dir, local, dry, false, false, false);
          else
            r = client.sync_push(local, remote_dir, dry, false, false, false);
          for (const auto& line : r.planned) std::cout << line << "\n";
          if (!r.success) {
            std::cerr << "Error: " << r.message << " [" << error_code_str(r.error) << "]\n";
            last_exit = 1;
          } else if (!dry) {
            std::cout << "Sync: copied=" << r.copied << " deleted=" << r.deleted
                      << " skipped=" << r.skipped << "\n";
            last_exit = 0;
          }
        }
      } else {
        auto picked = prompt_individual_files(local);
        if (picked.empty()) {
          std::cerr << "No files selected.\n";
        } else if (confirm_plan(server, local, dest, "upload selected files", picked.size())) {
          last_exit = run_upload_files(client, local, dest, picked);
        }
      }
    }

    std::cerr << "\n";
    std::cerr << "  [a] another transfer   [q] quit\n";
    std::string next = prompt_line("Enter choice", "a");
    if (next.empty() && !stdin_ok()) break;
    if (next == "q" || next == "Q" || next == "quit") break;
    std::cerr << "\n";
  }

  return last_exit;
}

}  // namespace quicftp
