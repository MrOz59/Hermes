/**
 * @file tests/unit/test_hevc_hdr10plus.cpp
 * @brief Construct and verify one in-band HDR10+ prefix per HEVC picture.
 */
#include <algorithm>
#include <array>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/hdr_dynamic_metadata.h>
}

#include "src/hevc_hdr10plus.h"

namespace {
  using bytes_t = std::vector<std::uint8_t>;
  using video::hdr10plus::insert_hevc;

  bytes_t profile_a_payload() {
    AVDynamicHDRPlus metadata {};
    metadata.application_version = 1;
    metadata.num_windows = 1;
    metadata.targeted_system_display_maximum_luminance = {0, 1};
    auto &window = metadata.params[0];
    std::ranges::fill(window.maxscl, AVRational {12'000, 100'000});
    window.average_maxrgb = {2000, 100'000};
    window.fraction_bright_pixels = {0, 1};
    constexpr std::array<std::uint8_t, 9> percentages {1, 5, 10, 25, 50, 75, 90, 95, 99};
    constexpr std::array<int, 9> values {5, 0, 255, 750, 1'500, 2'500, 4'000, 6'000, 10'000};
    window.num_distribution_maxrgb_percentiles = percentages.size();
    for (std::size_t i = 0; i < percentages.size(); ++i) {
      window.distribution_maxrgb[i] = {percentages[i], {values[i], 100'000}};
    }

    std::array<std::uint8_t, AV_HDR_PLUS_MAX_PAYLOAD_SIZE> body {};
    auto *data = body.data();
    auto size = body.size();
    if (av_dynamic_hdr_plus_to_t35(&metadata, &data, &size) < 0) {
      ADD_FAILURE() << "FFmpeg could not serialize the HDR10+ test payload";
      return {};
    }
    bytes_t result {0xb5, 0x00, 0x3c, 0x00, 0x01, 0x04};
    result.insert(result.end(), body.begin(), body.begin() + size);
    return result;
  }

  bytes_t join(std::initializer_list<bytes_t> chunks) {
    bytes_t output;
    for (const auto &chunk : chunks) {
      output.insert(output.end(), chunk.begin(), chunk.end());
    }
    return output;
  }

  const bytes_t aud {0, 0, 0, 1, 35 << 1, 1, 0x10};
  const bytes_t vps {0, 0, 0, 1, 32 << 1, 1, 0x40};
  const bytes_t first_slice {0, 0, 0, 1, 19 << 1, 1, 0x80};
  const bytes_t later_slice {0, 0, 1, 19 << 1, 1, 0x40};
  // An unrelated registered message with an escaped 00 00 01 in its payload.
  const bytes_t other_sei {0, 0, 1, 39 << 1, 1, 4, 4, 0x26, 0, 0, 3, 1, 0x80};
}  // namespace

TEST(HevcHdr10Plus, PreservesExistingUnitsAndInsertsBeforeTheFirstSlice) {
  const auto prefix = join({aud, vps, other_sei});
  const auto picture = join({first_slice, later_slice});
  const auto result = insert_hevc(join({prefix, picture}), profile_a_payload());
  ASSERT_TRUE(result);
  const bytes_t prefix_sei_header {0, 0, 0, 1, 39 << 1, 1, 4};
  ASSERT_GE(result->size(), prefix.size() + prefix_sei_header.size() + picture.size());
  EXPECT_TRUE(std::ranges::equal(std::span(*result).first(prefix.size()), prefix));
  EXPECT_TRUE(std::ranges::equal(std::span(*result).subspan(prefix.size(), prefix_sei_header.size()), prefix_sei_header));
  EXPECT_TRUE(std::ranges::equal(std::span(*result).last(picture.size()), picture));
}

TEST(HevcHdr10Plus, LeavesExistingHdr10PlusInThePicture) {
  const auto payload = profile_a_payload();
  const auto result = insert_hevc(first_slice, payload);
  ASSERT_TRUE(result);
  EXPECT_FALSE(insert_hevc(*result, payload));
}

TEST(HevcHdr10Plus, UsesThePicturesTemporalLayerAndPreservesThreeByteStartCodes) {
  const bytes_t delta_slice {0, 0, 1, 1 << 1, 3, 0x80};
  const auto result = insert_hevc(delta_slice, profile_a_payload());
  ASSERT_TRUE(result);
  const bytes_t prefix_sei_header {0, 0, 0, 1, 39 << 1, 3};
  ASSERT_GE(result->size(), prefix_sei_header.size() + delta_slice.size());
  EXPECT_TRUE(std::ranges::equal(std::span(*result).first(prefix_sei_header.size()), prefix_sei_header));
  EXPECT_TRUE(std::ranges::equal(std::span(*result).last(delta_slice.size()), delta_slice));
}

TEST(HevcHdr10Plus, RejectsIncompleteOrMultiplePictures) {
  const auto payload = profile_a_payload();
  EXPECT_FALSE(insert_hevc(later_slice, payload));
  EXPECT_FALSE(insert_hevc(vps, payload));
  EXPECT_FALSE(insert_hevc(join({first_slice, first_slice}), payload));
  EXPECT_FALSE(insert_hevc(join({first_slice, aud}), payload));
  EXPECT_FALSE(insert_hevc(join({bytes_t {42}, first_slice}), payload));
  EXPECT_FALSE(insert_hevc(bytes_t {0, 0, 1, 19 << 1, 0, 0x80}, payload));
}

TEST(HevcHdr10Plus, RejectsInvalidMetadataAndMalformedExistingSei) {
  auto payload = profile_a_payload();
  ASSERT_GT(payload.size(), 7);
  EXPECT_FALSE(insert_hevc(first_slice, std::span(payload).first(7)));
  auto version_zero = payload;
  version_zero[6] = 0;  // FFmpeg's writer always emits version 1.
  EXPECT_FALSE(insert_hevc(first_slice, version_zero));
  const bytes_t malformed_sei {0, 0, 1, 39 << 1, 1, 4, 0xff, 1, 0x80};
  EXPECT_FALSE(insert_hevc(join({malformed_sei, first_slice}), payload));
  payload[0] = 0x26;  // A different registered provider.
  EXPECT_FALSE(insert_hevc(first_slice, payload));
}

TEST(HevcHdr10Plus, SerializesLinearLightStatisticsFromPqCodes) {
  video::hdr10plus::pq_statistics_t stats;
  stats.maxrgb_counts[0] = 50;
  stats.maxrgb_counts[512] = 25;
  stats.maxrgb_counts[1023] = 25;
  stats.component_peaks = {1023, 512, 0};
  const auto payload = video::hdr10plus::make_profile_a(stats, 100);
  ASSERT_GT(payload.size(), 7);
  AVDynamicHDRPlus decoded {};
  ASSERT_EQ(av_dynamic_hdr_plus_from_t35(&decoded, payload.data() + 6, payload.size() - 6), 0);
  const auto &window = decoded.params[0];
  EXPECT_EQ(window.maxscl[0].num, 100'000);
  EXPECT_EQ(window.maxscl[1].num, 927);
  EXPECT_EQ(window.maxscl[2].num, 0);
  EXPECT_EQ(window.average_maxrgb.num, 25'232);
  ASSERT_EQ(window.num_distribution_maxrgb_percentiles, 9);
  EXPECT_EQ(window.distribution_maxrgb[1].percentile.num, 0);
  EXPECT_EQ(window.distribution_maxrgb[2].percentile.num, 255);
  EXPECT_EQ(window.distribution_maxrgb[5].percentile.num, 927);
  EXPECT_EQ(window.distribution_maxrgb[6].percentile.num, 100'000);
  EXPECT_TRUE(insert_hevc(first_slice, payload));

  EXPECT_TRUE(video::hdr10plus::make_profile_a(stats, 99).empty());
  stats.component_peaks[0] = 0;
  EXPECT_TRUE(video::hdr10plus::make_profile_a(stats, 100).empty());
}

TEST(Av1Hdr10Plus, PlacesRegisteredMetadataAfterSequenceAndBeforeFrame) {
  const auto t35 = profile_a_payload();
  ASSERT_FALSE(t35.empty());
  const std::vector<std::uint8_t> av1 {0x12, 0, 0x0a, 1, 0x80, 0x32, 1, 0x80};
  const auto result = video::hdr10plus::insert_av1(av1, t35);
  ASSERT_TRUE(result);
  ASSERT_LT(t35.size() + 2, 128);
  std::vector<std::uint8_t> expected {0x12, 0, 0x0a, 1, 0x80, 0x2a,
                                   static_cast<std::uint8_t>(t35.size() + 2), 4};
  expected.insert(expected.end(), t35.begin(), t35.end());
  expected.insert(expected.end(), {0x80, 0x32, 1, 0x80});
  EXPECT_EQ(*result, expected);
  EXPECT_FALSE(video::hdr10plus::insert_av1(*result, t35));
}

TEST(Av1Hdr10Plus, LeavesIncompleteLayeredOrMultiplePicturesAlone) {
  const auto t35 = profile_a_payload();
  ASSERT_FALSE(t35.empty());
  for (const auto &packet : std::vector<bytes_t> {
         {0x12, 0, 0x0a, 1, 0x80},
         {0x32, 4, 0x80},
         {0x32, 0x80},
         {0x30, 1, 0x80},
         {0x36, 0x20, 1, 0x80},
         {0x32, 1, 0x80, 0x32, 1, 0x80}
       }) {
    EXPECT_FALSE(video::hdr10plus::insert_av1(packet, t35));
  }
}
