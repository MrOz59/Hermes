/**
 * @file tests/unit/test_hevc_dolby_vision.cpp
 * @brief Profile 8.1 access unit framing and PQ picture statistics.
 */
#include <algorithm>

#include <gtest/gtest.h>

#include "src/hevc_dolby_vision.h"

namespace dv = video::dolby_vision;

TEST(HevcDolbyVision, KeepsTheBaseLayerAndAddsOneRpuBeforeEndMarkers) {
  const std::vector<std::uint8_t> unit {
    0, 0, 0, 1, 64, 1, 0x80,  // VPS
    0, 0, 1, 38, 1, 0x80,  // IDR
    0, 0, 0, 1, 72, 1, 0x80  // end of sequence
  };
  const auto result = dv::insert_hevc(unit, {1, 2400, 1500}, {}, true);
  ASSERT_TRUE(result);
  const std::array<std::uint8_t, 7> header {0, 0, 0, 1, 124, 1, 0x19};
  ASSERT_GT(result->size(), unit.size() + header.size());
  EXPECT_TRUE(std::equal(unit.begin(), unit.begin() + 13, result->begin()));
  EXPECT_TRUE(std::equal(header.begin(), header.end(), result->begin() + 13));
  EXPECT_TRUE(std::equal(unit.end() - 7, unit.end(), result->end() - 7));
  EXPECT_FALSE(dv::insert_hevc(*result, {1, 2400, 1500}, {}, true));
}

TEST(HevcDolbyVision, RejectsParameterSetsWithoutAPicture) {
  constexpr std::array<std::uint8_t, 7> vps {0, 0, 0, 1, 64, 1, 0x80};
  EXPECT_FALSE(dv::insert_hevc(vps, {1, 2400, 1500}, {}, false));
}

TEST(HevcDolbyVision, BoundsLevelOnePqFromTheFullHistogram) {
  video::hdr10plus::pq_statistics_t stats {};
  stats.maxrgb_counts[0] = 99;
  stats.maxrgb_counts[800] = 1;
  const auto dark = dv::summarize(stats, 100);
  ASSERT_TRUE(dark);
  EXPECT_EQ(dark->min_pq, 0);
  EXPECT_EQ(dark->max_pq, 2081);
  EXPECT_EQ(dark->avg_pq, 819);
  EXPECT_FALSE(dv::summarize(stats, 101));
}

TEST(HevcDolbyVision, SignalsGameContentInRefreshAndContinuationRpus) {
  constexpr std::array<std::uint8_t, 7> picture {0, 0, 0, 1, 38, 1, 0x80};
  // CM v4.0 Level 11 block from the reference RPU, including HEVC byte escaping.
  constexpr std::array<std::uint8_t, 8> game_block {0x28, 0x58, 0x10, 0, 0, 3, 3, 0xfe};
  for (const bool refresh : {false, true}) {
    const auto result = dv::insert_hevc(picture, {2, 2500, 1600}, {}, refresh);
    ASSERT_TRUE(result);
    EXPECT_NE(std::search(result->begin(), result->end(), game_block.begin(), game_block.end()), result->end());
  }
}
