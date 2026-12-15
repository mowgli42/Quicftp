#include "quicftp_client.h"
#include "quicftp_ops.h"
#include "qfc_interactive.h"

#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

static void print_usage(const char* program) {
  std::cerr
      << "Usage: " << program
      << " [options] <server> <command> [args...]\n"
      << "       " << program << "                  Interactive mode (no args)\n"
      << "\n"
      << "qfc (QuicFiletransferClient) — also installed as quicftpclient.\n"
      << "\n"
      << "Commands:\n"
      << "  upload <file...>              Upload files\n"
      << "  download <file...>            Download files\n"
      << "  ls [dir]                      List remote directory\n"
      << "  mkdir <dir>                   Create remote directory\n"
      << "  rm <path>                     Delete remote path\n"
      << "  mv <from> <to>                Move/rename remote path\n"
      << "  sync push <local> [remote]    One-way sync local → remote\n"
      << "  sync pull <remote> [local]    One-way sync remote → local\n"
      << "  abort <upload-id>             Abort chunked upload\n\n"
      << "Options:\n"
      << "  --help                 Show this help\n"
      << "  --version              Show version\n"
      << "  --interactive          Guided prompts (same as no args)\n"
      << "  --verbose              Verbose output\n"
      << "  --insecure             Disable TLS verification\n"
      << "  --ca-cert <path>       CA certificate\n"
      << "  --cert <path>          Client certificate\n"
      << "  --key <path>           Client private key\n"
      << "  --progress             Show transfer progress (rate + ETA)\n"
      << "  --resume / --no-resume Resume downloads (default: on)\n"
      << "  --checksum             Sync compare via SHA-256 sidecars\n"
      << "  --checksum-strict      Fail sync if a checksum is missing\n"
      << "  --dry-run              Print sync plan only\n"
      << "  --delete               Allow sync to delete extras on destination\n"
      << "  --chunk-size <bytes>   Chunked upload threshold/size (default 16MiB)\n"
      << "  --transfers <n>        Max parallel part uploads (default 4)\n"
      << "  --retries <n>          Attempts including first (default 5)\n"
      << "  --config <path>        Config file with named remotes\n"
      << "  --bwlimit <bytes/s>    Cap upload and download rate\n";
}

static void print_version() {
  std::cout << "qfc (QuicFiletransferClient) 0.3.0\n";
}

struct ProgressState {
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  size_t last_bytes = 0;
};

static ProgressState g_progress;

static void progress_callback(const std::string& file, size_t transferred, size_t total) {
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
  g_progress.last_bytes = transferred;
}

int main(int argc, char* argv[]) {
  if (argc <= 1) return quicftp::run_interactive();

  std::string server, mode;
  std::vector<std::string> args;
  std::string cert_path, key_path, ca_cert_path, config_path;
  bool verbose = false, insecure = false, insecure_set = false, show_progress = false;
  bool resume = true, checksum = false, checksum_strict = false, dry_run = false, do_delete = false;
  size_t chunk_size = 0, transfers = 0, bwlimit = 0;
  int retries = 0;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    auto need = [&](const char* name) -> std::string {
      if (i + 1 >= argc) {
        std::cerr << "Missing value for " << name << "\n";
        std::exit(1);
      }
      return argv[++i];
    };
    if (arg == "--help" || arg == "-h") {
      print_usage(argv[0]);
      return 0;
    } else if (arg == "--version") {
      print_version();
      return 0;
    } else if (arg == "--interactive") {
      return quicftp::run_interactive();
    } else if (arg == "--verbose" || arg == "-v") {
      verbose = true;
    } else if (arg == "--insecure" || arg == "-k") {
      insecure = true;
      insecure_set = true;
    } else if (arg == "--progress") {
      show_progress = true;
    } else if (arg == "--resume") {
      resume = true;
    } else if (arg == "--no-resume") {
      resume = false;
    } else if (arg == "--checksum") {
      checksum = true;
    } else if (arg == "--checksum-strict") {
      checksum_strict = true;
      checksum = true;
    } else if (arg == "--dry-run") {
      dry_run = true;
    } else if (arg == "--delete") {
      do_delete = true;
    } else if (arg == "--ca-cert") {
      ca_cert_path = need("--ca-cert");
    } else if (arg == "--cert") {
      cert_path = need("--cert");
    } else if (arg == "--key") {
      key_path = need("--key");
    } else if (arg == "--config") {
      config_path = need("--config");
    } else if (arg == "--chunk-size") {
      chunk_size = static_cast<size_t>(std::stoull(need("--chunk-size")));
    } else if (arg == "--transfers") {
      transfers = static_cast<size_t>(std::stoull(need("--transfers")));
    } else if (arg == "--retries") {
      retries = std::stoi(need("--retries"));
    } else if (arg == "--bwlimit") {
      bwlimit = static_cast<size_t>(std::stoull(need("--bwlimit")));
    } else if (arg[0] == '-') {
      std::cerr << "Unknown option: " << arg << "\n";
      print_usage(argv[0]);
      return 1;
    } else if (server.empty()) {
      server = arg;
    } else if (mode.empty()) {
      mode = arg;
    } else {
      args.push_back(arg);
    }
  }

  if (server.empty() || mode.empty()) {
    print_usage(argv[0]);
    return 1;
  }

  // sync is two tokens: sync push|pull
  if (mode == "sync") {
    if (args.empty() || (args[0] != "push" && args[0] != "pull")) {
      std::cerr << "Usage: sync push|pull ...\n";
      return 1;
    }
    mode = "sync-" + args[0];
    args.erase(args.begin());
  }

  auto cfg = quicftp::load_config(config_path);
  quicftp::RemoteConfig remote;
  if (cfg && cfg->remotes.count(server)) {
    remote = cfg->remotes[server];
    server = remote.url.empty() ? server : remote.url;
  }

  quicftp::Client client;
  client.set_verbose(verbose);
  client.set_resume(resume);
  if (chunk_size) client.set_chunk_size(chunk_size);
  else if (remote.chunk_size) client.set_chunk_size(remote.chunk_size);
  if (transfers) client.set_transfers(transfers);
  else if (remote.transfers) client.set_transfers(remote.transfers);
  if (retries) client.set_retries(retries);
  else if (remote.retries) client.set_retries(remote.retries);
  if (bwlimit) client.set_bandwidth_limit(bwlimit, bwlimit);

  if (!ca_cert_path.empty())
    client.set_ca_cert(ca_cert_path);
  else if (!remote.ca_cert.empty())
    client.set_ca_cert(remote.ca_cert);
  else if (insecure_set)
    client.set_insecure(insecure);
  else if (remote.insecure_set)
    client.set_insecure(remote.insecure);
  else
    client.set_insecure(true);

  if (show_progress) {
    g_progress.start = std::chrono::steady_clock::now();
    client.set_progress_callback(progress_callback);
  }

  if (!client.connect(server)) {
    std::cerr << "Error: Connection setup failed\n";
    return 1;
  }

  std::string use_cert = cert_path.empty() ? remote.cert : cert_path;
  std::string use_key = key_path.empty() ? remote.key : key_path;
  if (!use_cert.empty() && !client.authenticate(use_cert, use_key)) {
    std::cerr << "Error: Authentication setup failed\n";
    return 1;
  }

  auto print_err = [](const quicftp::TransferResult& r) {
    std::cerr << "Error: " << r.message;
    if (r.http_status > 0) std::cerr << " (HTTP " << r.http_status << ")";
    std::cerr << " [" << quicftp::error_code_str(r.error) << "]\n";
  };

  int exit_code = 0;

  if (mode == "upload") {
    if (args.empty()) {
      print_usage(argv[0]);
      return 1;
    }
    if (args.size() == 1) {
      auto result = client.upload(args[0], args[0]);
      if (result.success)
        std::cout << "Uploaded " << args[0] << " (" << result.bytes_transferred << " bytes)\n";
      else {
        print_err(result);
        exit_code = 1;
      }
    } else {
      std::vector<std::pair<std::string, std::string>> pairs;
      for (const auto& f : args) pairs.push_back({f, f});
      auto batch = client.upload_batch(pairs);
      for (const auto& [path, result] : batch.results) {
        if (result.success)
          std::cout << "Uploaded " << path << " (" << result.bytes_transferred << " bytes)\n";
        else
          std::cerr << "Error [" << path << "]: " << result.message << "\n";
      }
      std::cout << batch.succeeded_count << "/" << batch.results.size()
                << " files uploaded successfully\n";
      if (!batch.all_success) exit_code = 1;
    }
  } else if (mode == "download") {
    if (args.empty()) {
      print_usage(argv[0]);
      return 1;
    }
    if (args.size() == 1) {
      auto result = client.download(args[0], args[0]);
      if (result.success)
        std::cout << "Downloaded " << args[0] << " (" << result.bytes_transferred << " bytes)\n";
      else {
        print_err(result);
        exit_code = 1;
      }
    } else {
      std::vector<std::pair<std::string, std::string>> pairs;
      for (const auto& f : args) pairs.push_back({f, f});
      auto batch = client.download_batch(pairs);
      for (const auto& [path, result] : batch.results) {
        if (result.success)
          std::cout << "Downloaded " << path << " (" << result.bytes_transferred << " bytes)\n";
        else
          std::cerr << "Error [" << path << "]: " << result.message << "\n";
      }
      std::cout << batch.succeeded_count << "/" << batch.results.size()
                << " files downloaded successfully\n";
      if (!batch.all_success) exit_code = 1;
    }
  } else if (mode == "ls") {
    std::string dir = args.empty() ? "" : args[0];
    auto lr = client.list(dir);
    if (!lr.success) {
      std::cerr << "Error: " << lr.message << "\n";
      return 1;
    }
    for (const auto& e : lr.entries) {
      std::cout << (e.is_dir ? "d " : "f ") << e.size << " " << e.name << "\n";
    }
  } else if (mode == "mkdir") {
    if (args.size() != 1) {
      print_usage(argv[0]);
      return 1;
    }
    auto r = client.mkdir(args[0]);
    if (r.success)
      std::cout << "Created " << args[0] << "\n";
    else {
      print_err(r);
      exit_code = 1;
    }
  } else if (mode == "rm") {
    if (args.size() != 1) {
      print_usage(argv[0]);
      return 1;
    }
    auto r = client.remove(args[0]);
    if (r.success)
      std::cout << "Deleted " << args[0] << "\n";
    else {
      print_err(r);
      exit_code = 1;
    }
  } else if (mode == "mv") {
    if (args.size() != 2) {
      print_usage(argv[0]);
      return 1;
    }
    auto r = client.move(args[0], args[1]);
    if (r.success)
      std::cout << "Moved " << args[0] << " -> " << args[1] << "\n";
    else {
      print_err(r);
      exit_code = 1;
    }
  } else if (mode == "abort") {
    if (args.size() != 1) {
      print_usage(argv[0]);
      return 1;
    }
    auto r = client.abort_upload(args[0]);
    if (r.success)
      std::cout << "Aborted " << args[0] << "\n";
    else {
      print_err(r);
      exit_code = 1;
    }
  } else if (mode == "sync-push") {
    if (args.empty()) {
      print_usage(argv[0]);
      return 1;
    }
    std::string local = args[0];
    std::string remote_dir = args.size() > 1 ? args[1] : "";
    auto r = client.sync_push(local, remote_dir, dry_run, do_delete, checksum, checksum_strict);
    for (const auto& line : r.planned) std::cout << line << "\n";
    if (!r.success) {
      std::cerr << "Error: " << r.message << "\n";
      exit_code = 1;
    } else if (!dry_run) {
      std::cout << "Sync push: copied=" << r.copied << " deleted=" << r.deleted
                << " skipped=" << r.skipped << "\n";
    }
  } else if (mode == "sync-pull") {
    if (args.empty()) {
      print_usage(argv[0]);
      return 1;
    }
    std::string remote_dir = args[0];
    std::string local = args.size() > 1 ? args[1] : ".";
    auto r = client.sync_pull(remote_dir, local, dry_run, do_delete, checksum, checksum_strict);
    for (const auto& line : r.planned) std::cout << line << "\n";
    if (!r.success) {
      std::cerr << "Error: " << r.message << "\n";
      exit_code = 1;
    } else if (!dry_run) {
      std::cout << "Sync pull: copied=" << r.copied << " deleted=" << r.deleted
                << " skipped=" << r.skipped << "\n";
    }
  } else {
    std::cerr << "Error: Unknown command '" << mode << "'\n";
    print_usage(argv[0]);
    return 1;
  }

  return exit_code;
}
