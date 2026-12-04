/**
 * @file tests/unit/test_video_rate_control.cpp
 * @brief Bitrate and VBV boundaries before handing values to video encoders.
 */
#include <gtest/gtest.h>

#include "src/video_rate_control.h"

namespace rate = video::rate_control;

TEST(VideoRateControl, PreservesOrdinarySingleFrameBufferAndRounding) {
  EXPECT_EQ(rate::bits_per_second(20'000), 20'000'000);
  EXPECT_EQ(rate::vbv_buffer_bits<int>(20'000'000, 60), 333'333);
  EXPECT_EQ(rate::vbv_buffer_bits<int>(20'000'000, 60, 100), 666'666);
}

TEST(VideoRateControl, ScalesFfmpegVbvWhenIntermediateProductExceedsSignedInt) {
  EXPECT_EQ(rate::vbv_buffer_bits<int>(rate::bits_per_second(1'717'483), 60, 100), 57'249'432);
}

TEST(VideoRateControl, KeepsThreeGigabitRateAndWideNativeNvencVbv) {
  using nvenc_field_t = std::uint32_t;
  const auto bitrate = rate::clamp<nvenc_field_t>(rate::bits_per_second(3'000'000));
  EXPECT_EQ(bitrate, 3'000'000'000u);
  EXPECT_EQ(rate::vbv_buffer_bits<nvenc_field_t>(bitrate, 60, 400), 250'000'000u);
}

TEST(VideoRateControl, SaturatesEachEncoderField) {
  using nvenc_field_t = std::uint32_t;
  constexpr auto nvenc_max = std::numeric_limits<nvenc_field_t>::max();
  EXPECT_EQ(rate::clamp<nvenc_field_t>(rate::bits_per_second(5'000'000)), nvenc_max);
  EXPECT_EQ(rate::vbv_buffer_bits<nvenc_field_t>(nvenc_max, 1, 400), nvenc_max);
  EXPECT_EQ(rate::vbv_buffer_bits<int>(rate::bits_per_second(3'000'000), 1, 400), std::numeric_limits<int>::max());
}

TEST(VideoRateControl, BoundsRtspBitrateByTheSessionField) {
  EXPECT_EQ(rate::clamp<int>(3'000'000), 3'000'000);
  EXPECT_EQ(rate::clamp<int>(-1), 0);
  EXPECT_EQ(rate::clamp<int>(4LL * std::numeric_limits<int>::max()), std::numeric_limits<int>::max());
}
