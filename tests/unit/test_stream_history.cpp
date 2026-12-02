/**
 * @file tests/unit/test_stream_history.cpp
 * @brief The dashboard history survives a restart and keeps totals when old entries are trimmed.
 */
#include <cstdlib>
#include <filesystem>
#include <future>
#include <string>

#include <gtest/gtest.h>

#include "src/stream_history.h"

namespace {
  class StreamHistory: public testing::Test {
  protected:
    void SetUp() override {
      auto pattern = (std::filesystem::temp_directory_path() / "hermes-stream-history-XXXXXX").string();
      const auto *created = ::mkdtemp(pattern.data());
      ASSERT_NE(created, nullptr);
      directory = created;
    }

    void TearDown() override {
      if (!directory.empty()) {
        std::error_code error;
        std::filesystem::remove_all(directory, error);
      }
    }

    std::filesystem::path directory;
  };

  TEST_F(StreamHistory, ReloadsTheLatestStreamsAndFullTotalsForEachDevice) {
    const auto file = directory / "streams.json";
    {
      stream::stream_history_t history {file};
      const auto record = [&history](std::int64_t from, std::int64_t to) {
        for (auto index = from; index < to; ++index) {
          if (!history.record("deck", {index * 1000, (index + 1) * 1000, 1})) {
            return false;
          }
        }
        return true;
      };
      auto early = std::async(std::launch::async, record, 0, 8);
      auto late = std::async(std::launch::async, record, 8, 14);
      ASSERT_TRUE(early.get());
      ASSERT_TRUE(late.get());
      ASSERT_TRUE(history.record("tv", {16000, 20000, 4}));
    }

    stream::stream_history_t history {file};
    const auto deck = history.find("deck");
    const auto tv = history.find("tv");
    ASSERT_TRUE(deck);
    ASSERT_TRUE(tv);
    EXPECT_EQ(deck->total_seconds, 14);
    ASSERT_EQ(deck->recent.size(), stream::stream_history_t::recent_limit);
    EXPECT_EQ(deck->recent.front().ended_at_ms, 14000);
    EXPECT_EQ(deck->recent.back().ended_at_ms, 5000);
    EXPECT_EQ(tv->total_seconds, 4);
    EXPECT_FALSE(history.find("unseen"));
  }
}  // namespace
