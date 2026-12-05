/**
 * @file src/video_rate_control.h
 * @brief Bitrate and video buffering arithmetic shared by the encoders.
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace video::rate_control {
  /// Store a non-negative rate or buffer size in a protocol or encoder field.
  template<typename Field>
  constexpr Field clamp(std::int64_t value) {
    static_assert(std::numeric_limits<Field>::is_integer && std::numeric_limits<Field>::digits <= 32);
    constexpr std::int64_t maximum = std::numeric_limits<Field>::max();
    return static_cast<Field>(std::clamp(value, std::int64_t {0}, maximum));
  }

  constexpr std::int64_t bits_per_second(int kilobits_per_second) {
    return std::int64_t {kilobits_per_second} * 1'000;
  }

  /// One frame of bits plus the configured VBV increase, bounded by the encoder field.
  template<typename Field>
  constexpr Field vbv_buffer_bits(std::int64_t bitrate, int framerate, int percentage_increase = 0) {
    // Cap the base frame first. If it already exceeds the field, any positive
    // increase would saturate there anyway. The 32-bit base also keeps the
    // intermediate product within int64_t.
    const std::int64_t frame = clamp<Field>(bitrate / std::max(framerate, 1));
    return clamp<Field>(frame + frame * std::max(percentage_increase, 0) / 100);
  }
}  // namespace video::rate_control
