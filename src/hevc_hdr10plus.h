/**
 * @file src/hevc_hdr10plus.h
 * @brief In-band HDR10+ metadata for HEVC and AV1.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace video::hdr10plus {
  constexpr std::size_t pq_levels = 1024;

  /** Full-range, 10-bit RGB statistics for the active PQ picture. */
  struct pq_statistics_t {
    std::array<std::uint32_t, pq_levels> maxrgb_counts {};
    std::array<std::uint32_t, 3> component_peaks {};
  };

  /** Serialize frame statistics as a full registered HDR10+ Profile A payload. */
  std::vector<std::uint8_t> make_profile_a(const pq_statistics_t &stats, std::uint64_t pixel_count);

  /**
   * Insert a version-1, single-window HDR10+ Profile A payload before the
   * first slice of a single-layer, Annex B HEVC access unit. `t35` contains
   * the full registered T.35 payload, starting with the country code.
   *
   * The caller must supply a PQ base picture and its matching metadata.
   * Empty result means the caller should keep the original access unit.
   * Existing HDR10+ messages, malformed framing and incomplete pictures
   * are all reasons to leave the original bytes alone.
   */
  std::optional<std::vector<std::uint8_t>> insert_hevc(
    std::span<const std::uint8_t> access_unit,
    std::span<const std::uint8_t> t35
  );
  /** Insert Profile A metadata before the picture in a low-overhead AV1 packet. */
  std::optional<std::vector<std::uint8_t>> insert_av1(
    std::span<const std::uint8_t> access_unit,
    std::span<const std::uint8_t> t35
  );
}  // namespace video::hdr10plus
