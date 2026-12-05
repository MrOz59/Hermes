/**
 * @file src/hevc_dolby_vision.h
 * @brief Dolby Vision Profile 8.1 metadata for an HDR10-compatible HEVC picture.
 */
#pragma once

#include "hevc_hdr10plus.h"

namespace video::dolby_vision {
  struct scene_t {
    std::uint16_t min_pq;
    std::uint16_t max_pq;
    std::uint16_t avg_pq;
  };

  struct mastering_t {
    std::uint16_t max_nits {1000};
    std::uint16_t min_nits_times_10000 {1};
    std::uint16_t max_cll {};
    std::uint16_t max_fall {};

    std::uint16_t source_min_pq() const;
    std::uint16_t source_max_pq() const;
  };

  /// Derive the Profile 8.1 Level 1 values from full-range PQ maxRGB.
  std::optional<scene_t> summarize(const hdr10plus::pq_statistics_t &stats, std::uint64_t pixels);

  /// Add one single-layer RPU to a complete Annex B access unit.
  std::optional<std::vector<std::uint8_t>> insert_hevc(
    std::span<const std::uint8_t> unit,
    scene_t scene,
    const mastering_t &mastering,
    bool scene_refresh
  );
}  // namespace video::dolby_vision
