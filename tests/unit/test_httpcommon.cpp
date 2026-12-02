/**
 * @file tests/unit/test_httpcommon.cpp
 * @brief Test src/httpcommon.*.
 */
// test imports
#include "../helpers/posix_fixture.h"
#include "../tests_common.h"

// standard imports
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <thread>

// lib imports
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local imports
#include <src/httpcommon.h>

struct UrlEscapeTest: testing::TestWithParam<std::tuple<std::string, std::string>> {};

TEST_P(UrlEscapeTest, Run) {
  const auto &[input, expected] = GetParam();
  ASSERT_EQ(http::url_escape(input), expected);
}

INSTANTIATE_TEST_SUITE_P(
  UrlEscapeTests,
  UrlEscapeTest,
  testing::Values(
    std::make_tuple("igdb_0123456789", "igdb_0123456789"),
    std::make_tuple("../../../", "..%2F..%2F..%2F"),
    std::make_tuple("..*\\", "..%2A%5C")
  )
);

struct UrlGetHostTest: testing::TestWithParam<std::tuple<std::string, std::string>> {};

TEST_P(UrlGetHostTest, Run) {
  const auto &[input, expected] = GetParam();
  ASSERT_EQ(http::url_get_host(input), expected);
}

INSTANTIATE_TEST_SUITE_P(
  UrlGetHostTests,
  UrlGetHostTest,
  testing::Values(
    std::make_tuple("https://images.igdb.com/example.txt", "images.igdb.com"),
    std::make_tuple("http://localhost:8080", "localhost"),
    std::make_tuple("nonsense!!}{::", "")
  )
);

struct DownloadFileTest: testing::TestWithParam<std::tuple<std::string_view, bool>> {};

TEST_P(DownloadFileTest, PublishesOnlyCompleteResponses) {
  const auto &[reply, succeeds] = GetParam();
  fixture::temporary_directory directory {"hermes-download-test"};
  const auto cover = directory.path / "cover.png";

  SimpleWeb::Server<SimpleWeb::HTTP> server;
  server.config.address = "127.0.0.1";
  server.config.port = 0;
  server.config.thread_pool_size = 0;
  server.resource["^/cover$"]["GET"] = [reply](auto response, auto) {
    *response << reply;
    response->close_connection_after_response = true;
  };
  server.resource["^/image$"]["GET"] = [](auto response, auto) {
    response->write("replacement");
  };
  unsigned short port = 0;
  server.start([&port](unsigned short bound_port) {
    port = bound_port;
  });
  server.io_service->poll_one();
  ASSERT_NE(port, 0);
  std::jthread serve([&server]() {
    server.io_service->run();
  });
  auto stop = util::fail_guard([&server]() {
    server.stop();
  });

  const auto url = "http://127.0.0.1:" + std::to_string(port) + "/cover";
  EXPECT_EQ(http::download_file(url, cover.string()), succeeds);
  EXPECT_EQ(std::filesystem::exists(cover), succeeds);
  EXPECT_EQ(std::filesystem::is_empty(directory.path), !succeeds);

  std::ofstream {cover, std::ios::binary} << "original";
  EXPECT_EQ(http::download_file(url, cover.string()), succeeds);
  std::ifstream in {cover, std::ios::binary};
  const std::string contents {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
  EXPECT_EQ(contents, succeeds ? "replacement" : "original");
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator {directory.path}, std::filesystem::directory_iterator {}), 1);
}

INSTANTIATE_TEST_SUITE_P(
  DownloadFileTests,
  DownloadFileTest,
  testing::Values(
    std::make_tuple("HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nreplacement", true),
    std::make_tuple("HTTP/1.1 302 Found\r\nLocation: /image\r\nContent-Length: 8\r\n\r\nredirect", false),
    std::make_tuple("HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\n\r\nmissing", false),
    std::make_tuple("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 0-6/11\r\nContent-Length: 7\r\n\r\npartial", false),
    std::make_tuple("HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\npartial", false),
    std::make_tuple("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", false)
  )
);

// --- credentials ------------------------------------------------------------
// Setting credentials is the documented way out of a lost or broken Web UI
// password, so it has to work even when the state file it writes into is the
// thing that is broken.
struct UserCredsTest: testing::Test {
  void SetUp() override {
    dir = std::filesystem::temp_directory_path() / "hermes-user-creds-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    file = (dir / "hermes_state.json").string();
  }

  void TearDown() override {
    std::filesystem::remove_all(dir);
  }

  void write(const std::string &contents) const {
    std::ofstream out(file);
    out << contents;
  }

  std::string read(const std::string &path) const {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
  }

  std::filesystem::path dir;
  std::string file;
};

TEST_F(UserCredsTest, WritesCredentialsWhenNoStateFileExists) {
  ASSERT_EQ(http::save_user_creds(file, "ozzy", "hunter2"), 0);
  ASSERT_TRUE(http::user_creds_exist(file));

  const auto tree = nlohmann::json::parse(read(file));
  EXPECT_EQ(tree["username"], "ozzy");
  // The password is stored as a salted hash, never in the clear.
  EXPECT_NE(tree["password"], "hunter2");
  EXPECT_EQ(tree["salt"].get<std::string>().size(), 16u);
}

TEST_F(UserCredsTest, KeepsPairedClientsWhenChangingCredentials) {
  write(R"({"root":{"uniqueid":"abc","named_devices":["a-paired-client"]}})");
  ASSERT_EQ(http::save_user_creds(file, "ozzy", "hunter2"), 0);

  const auto tree = nlohmann::json::parse(read(file));
  EXPECT_EQ(tree["root"]["named_devices"][0], "a-paired-client");
  EXPECT_EQ(tree["username"], "ozzy");
}

TEST_F(UserCredsTest, RecoversWhenTheStateFileIsUnreadable) {
  // What a hand-edited state file typically looks like: no longer valid JSON.
  write(R"({"username": "ozzy", "password": my-new-password})");

  // The whole point: this must not fail just because the file is broken.
  ASSERT_EQ(http::save_user_creds(file, "ozzy", "hunter2"), 0);
  ASSERT_TRUE(http::user_creds_exist(file));
  EXPECT_EQ(http::reload_user_creds(file), 0);

  // The unreadable file is preserved, not destroyed — it is the user's only
  // route back to whatever paired clients it held.
  EXPECT_TRUE(std::filesystem::exists(file + ".unreadable"));
  EXPECT_NE(read(file + ".unreadable").find("my-new-password"), std::string::npos);
}
