#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>

#include "quicftp_ops.h"

using namespace quicftp;

TEST(Sha256Test, KnownVector) {
  // SHA256("") 
  EXPECT_EQ(sha256_hex("", 0),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const char* abc = "abc";
  EXPECT_EQ(sha256_hex(abc, 3),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Sha256Test, FileHash) {
  const char* path = "test_ops_hash.tmp";
  {
    std::ofstream out(path, std::ios::binary);
    out << "abc";
  }
  EXPECT_EQ(sha256_file(path),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  std::remove(path);
}

TEST(RetryTest, TransientCodes) {
  EXPECT_TRUE(is_transient_failure(ErrorCode::ConnectionFailed, 0));
  EXPECT_TRUE(is_transient_failure(ErrorCode::Timeout, 0));
  EXPECT_TRUE(is_transient_failure(ErrorCode::SSLError, 0));
  EXPECT_TRUE(is_transient_failure(ErrorCode::Ok, 503));
  EXPECT_TRUE(is_transient_failure(ErrorCode::Unknown, 429));
  EXPECT_FALSE(is_transient_failure(ErrorCode::FileNotFound, 404));
  EXPECT_FALSE(is_transient_failure(ErrorCode::InvalidArgument, 400));
}

TEST(RetryTest, Backoff) {
  EXPECT_EQ(retry_backoff_ms(0), 200);
  EXPECT_EQ(retry_backoff_ms(1), 400);
  EXPECT_EQ(retry_backoff_ms(2), 800);
  EXPECT_EQ(retry_backoff_ms(10), 10000);
}

TEST(ConfigTest, ParseRemotes) {
  const char* path = "test_ops_cfg.json";
  {
    std::ofstream out(path);
    out << R"({
      "remotes": {
        "lab": {
          "url": "https://example:443",
          "insecure": true,
          "transfers": 2,
          "chunk_size": 1024,
          "retries": 3
        }
      }
    })";
  }
  auto cfg = load_config_file(path);
  ASSERT_TRUE(cfg.has_value());
  ASSERT_EQ(cfg->remotes.count("lab"), 1u);
  EXPECT_EQ(cfg->remotes["lab"].url, "https://example:443");
  EXPECT_TRUE(cfg->remotes["lab"].insecure);
  EXPECT_TRUE(cfg->remotes["lab"].insecure_set);
  EXPECT_EQ(cfg->remotes["lab"].transfers, 2u);
  EXPECT_EQ(cfg->remotes["lab"].chunk_size, 1024u);
  EXPECT_EQ(cfg->remotes["lab"].retries, 3);
  std::remove(path);
}

TEST(ManifestTest, RoundTrip) {
  UploadManifest m;
  m.id = "abc";
  m.destination = "dir/file.bin";
  m.total_size = 10;
  m.chunk_size = 4;
  m.overall_sha256 = "deadbeef";
  m.chunk_sha256 = {"aa", "bb"};
  auto json = manifest_to_json(m);
  auto back = manifest_from_json(json);
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(back->id, "abc");
  EXPECT_EQ(back->destination, "dir/file.bin");
  EXPECT_EQ(back->chunk_sha256.size(), 2u);
  EXPECT_EQ(back->chunk_sha256[1], "bb");
}

TEST(ManifestTest, SafeDestination) {
  EXPECT_TRUE(safe_destination_path("a/b.txt"));
  EXPECT_FALSE(safe_destination_path("/abs"));
  EXPECT_FALSE(safe_destination_path("a/../b"));
  EXPECT_FALSE(safe_destination_path(".quicftp/x"));
}

TEST(SyncPlanTest, CopyMissingAndSkipMatch) {
  std::map<std::string, RemoteEntry> src, dst;
  src["a.txt"] = {"a.txt", false, 3, 100, ""};
  src["b.txt"] = {"b.txt", false, 5, 200, ""};
  dst["a.txt"] = {"a.txt", false, 3, 100, ""};
  SyncOptions opts;
  auto plan = plan_sync(src, dst, opts);
  bool saw_skip = false, saw_copy = false;
  for (const auto& it : plan) {
    if (it.relative_path == "a.txt" && it.action == SyncAction::Skip) saw_skip = true;
    if (it.relative_path == "b.txt" && it.action == SyncAction::Copy) saw_copy = true;
  }
  EXPECT_TRUE(saw_skip);
  EXPECT_TRUE(saw_copy);
}

TEST(SyncPlanTest, ChecksumMatch) {
  std::map<std::string, RemoteEntry> src, dst;
  src["a.txt"] = {"a.txt", false, 3, 1, "abc"};
  dst["a.txt"] = {"a.txt", false, 9, 9, "abc"};
  SyncOptions opts;
  opts.use_checksum = true;
  auto plan = plan_sync(src, dst, opts);
  ASSERT_EQ(plan.size(), 1u);
  EXPECT_EQ(plan[0].action, SyncAction::Skip);
}

TEST(SyncPlanTest, DeleteRequiresFlag) {
  std::map<std::string, RemoteEntry> src, dst;
  src["a.txt"] = {"a.txt", false, 1, 1, ""};
  dst["a.txt"] = {"a.txt", false, 1, 1, ""};
  dst["gone.txt"] = {"gone.txt", false, 1, 1, ""};
  SyncOptions opts;
  auto no_del = plan_sync(src, dst, opts);
  for (const auto& it : no_del) EXPECT_NE(it.action, SyncAction::Delete);
  opts.do_delete = true;
  auto with_del = plan_sync(src, dst, opts);
  bool saw = false;
  for (const auto& it : with_del)
    if (it.relative_path == "gone.txt" && it.action == SyncAction::Delete) saw = true;
  EXPECT_TRUE(saw);
}

TEST(SyncPlanTest, IgnoresQuicftp) {
  std::map<std::string, RemoteEntry> src, dst;
  src[".quicftp/sums/a"] = {".quicftp/sums/a", false, 1, 1, ""};
  src["ok.txt"] = {"ok.txt", false, 1, 1, ""};
  auto plan = plan_sync(src, dst, {});
  for (const auto& it : plan) EXPECT_FALSE(path_under_quicftp(it.relative_path));
}

TEST(PropfindTest, ParsesBasicResponse) {
  const char* xml =
      "<?xml version=\"1.0\"?>"
      "<d:multistatus xmlns:d=\"DAV:\">"
      "<d:response><d:href>/files/</d:href>"
      "<d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop></d:propstat>"
      "</d:response>"
      "<d:response><d:href>/files/hello.txt</d:href>"
      "<d:propstat><d:prop>"
      "<d:resourcetype/>"
      "<d:getcontentlength>12</d:getcontentlength>"
      "<d:getlastmodified>Mon, 01 Jan 2024 00:00:00 GMT</d:getlastmodified>"
      "</d:prop></d:propstat></d:response>"
      "</d:multistatus>";
  auto items = parse_propfind_xml(xml);
  ASSERT_GE(items.size(), 1u);
  bool found = false;
  for (const auto& it : items) {
    if (it.href == "hello.txt") {
      found = true;
      EXPECT_FALSE(it.is_collection);
      EXPECT_EQ(it.content_length, 12u);
    }
  }
  EXPECT_TRUE(found);
}

TEST(PathSuggestTest, RanksTyposFirst) {
  std::vector<std::string> cands = {"/archive/2026", "/archive", "/incoming", "/exports"};
  auto s = rank_path_suggestions("/archvie/2026", cands, 3);
  ASSERT_FALSE(s.empty());
  EXPECT_EQ(s.front(), "/archive/2026");
}

TEST(PathSuggestTest, EmptyTypedYieldsNothing) {
  EXPECT_TRUE(rank_path_suggestions("", {"a", "b"}, 3).empty());
}
