/**
 * @file tests/unit/test_app_asset.cpp
 * @brief Test reading app images for the `/appasset` response.
 */
#include "../tests_environment.h"

// standard includes
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

// local includes
#include <src/nvhttp.h>

namespace {
  namespace fs = std::filesystem;
  using SimpleWeb::StatusCode;

  /// PNG signature followed by binary bytes, including a NUL.
  constexpr std::string_view png {"\x89PNG\r\n\x1a\n\0image", 14};

  /**
   * @brief Give each test its own directory under the suite's artifact directory.
   */
  struct AppAssetTest: testing::Test {
    void SetUp() override {
      directory = SunshineEnvironment::artifact_directory / "appasset" / testing::UnitTest::GetInstance()->current_test_info()->name();
      fs::create_directories(directory);
    }

    void TearDown() override {
      std::error_code ec;
      fs::remove_all(directory, ec);
      EXPECT_FALSE(ec) << ec.message();
    }

    fs::path write_image(std::string_view name, std::string_view bytes) const {
      auto path = directory / name;
      std::ofstream {path, std::ios::binary} << bytes;
      return path;
    }

    fs::path directory;
  };

  TEST_F(AppAssetTest, ReturnsTheWholeImage) {
    const auto asset = nvhttp::read_app_asset(write_image("cover.png", png).string());
    EXPECT_EQ(asset.status, StatusCode::success_ok);
    EXPECT_EQ(asset.image, png);
  }

  TEST_F(AppAssetTest, ReturnsAnEmptyImageAsIs) {
    const auto asset = nvhttp::read_app_asset(write_image("empty.png", {}).string());
    EXPECT_EQ(asset.status, StatusCode::success_ok);
    EXPECT_TRUE(asset.image.empty());
  }

  TEST_F(AppAssetTest, MissingImageIsNotFound) {
    const auto asset = nvhttp::read_app_asset((directory / "missing.png").string());
    EXPECT_EQ(asset.status, StatusCode::client_error_not_found);
    EXPECT_TRUE(asset.image.empty());
  }

  TEST_F(AppAssetTest, DirectoryIsAServerError) {
    const auto path = directory / "folder.png";
    ASSERT_TRUE(fs::create_directory(path));
    const auto asset = nvhttp::read_app_asset(path.string());
    EXPECT_EQ(asset.status, StatusCode::server_error_internal_server_error);
    EXPECT_TRUE(asset.image.empty());
  }

  TEST_F(AppAssetTest, UnreadableImageIsAServerError) {
    const auto path = write_image("locked.png", png);
    fs::permissions(path, fs::perms::none);
    if (std::ifstream {path, std::ios::binary}) {
      GTEST_SKIP() << "This process can read files with no permissions";
    }
    const auto asset = nvhttp::read_app_asset(path.string());
    EXPECT_EQ(asset.status, StatusCode::server_error_internal_server_error);
    EXPECT_TRUE(asset.image.empty());
  }

#ifndef _WIN32
  TEST_F(AppAssetTest, SymlinkLoopIsAServerError) {
    const auto path = directory / "loop.png";
    fs::create_symlink(path.filename(), path);
    const auto asset = nvhttp::read_app_asset(path.string());
    EXPECT_EQ(asset.status, StatusCode::server_error_internal_server_error);
    EXPECT_TRUE(asset.image.empty());
  }
#endif
}  // namespace
