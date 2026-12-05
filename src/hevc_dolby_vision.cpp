/**
 * @file src/hevc_dolby_vision.cpp
 * @brief Serialize a single-layer Dolby Vision Profile 8.1 RPU.
 */
#include "hevc_dolby_vision.h"

#include <algorithm>
#include <cmath>

#include "annexb.h"

namespace video::dolby_vision {
  namespace {
    using view_t = std::span<const std::uint8_t>;
    using bytes_t = std::vector<std::uint8_t>;

    // Unescaped Profile 8.1 RBSPs generated with dovi_tool 2.3.4. The CM v4.0
    // extension declares BT.2020 and Level 11 Game content (2) with D65. The
    // two headers differ in scene_refresh_flag (ue(v)) and alignment.
    // The final five bytes are CRC-32/MPEG-2 followed by rbsp_trailing_bits.
    constexpr std::array<std::uint8_t, 151> refresh_rpu {
      0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01,
      0xff, 0xc0, 0x0f, 0xff, 0xd0, 0x00, 0x00, 0x08, 0x00, 0x00, 0x06, 0x80, 0x00,
      0x00, 0x40, 0x00, 0x00, 0x34, 0x00, 0x00, 0x02, 0x00, 0x00, 0x01, 0xa2, 0x56,
      0x60, 0x00, 0x03, 0x5e, 0xa2, 0x56, 0x6f, 0x9f, 0xce, 0xb1, 0xc2, 0x56, 0x64,
      0x4c, 0xa0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80,
      0x00, 0x00, 0x01, 0xc3, 0x62, 0x24, 0x30, 0x18, 0x60, 0xa5, 0xe3, 0x08, 0xe0,
      0x51, 0x40, 0x00, 0x00, 0x1a, 0x63, 0xe5, 0xaf, 0xff, 0xf0, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x06, 0x02, 0x00, 0xf8, 0x0e, 0x15, 0x10, 0x30, 0x08,
      0x00, 0xcb, 0x02, 0xee, 0x00, 0x80, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x01, 0x20, 0xc0, 0x7d, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x05, 0x30, 0x1c,
      0x00, 0x40, 0x04, 0x00, 0x02, 0x09, 0x02, 0x28, 0x58, 0x10, 0x00, 0x00, 0x03,
      0xfe, 0x00, 0x02, 0x70, 0xc4, 0xe9, 0x74, 0x80,
    };
    constexpr std::array<std::uint8_t, 151> continuation_rpu {
      0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01,
      0xff, 0xc0, 0x0f, 0xff, 0xd0, 0x00, 0x00, 0x08, 0x00, 0x00, 0x06, 0x80, 0x00,
      0x00, 0x40, 0x00, 0x00, 0x34, 0x00, 0x00, 0x02, 0x00, 0x00, 0x01, 0xc9, 0x59,
      0x80, 0x00, 0x0d, 0x7a, 0x89, 0x59, 0xbe, 0x7f, 0x3a, 0xc7, 0x09, 0x59, 0x91,
      0x32, 0x80, 0x00, 0x00, 0x40, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00,
      0x00, 0x00, 0x07, 0x0d, 0x88, 0x90, 0xc0, 0x61, 0x82, 0x97, 0x8c, 0x23, 0x81,
      0x45, 0x00, 0x00, 0x00, 0x69, 0x8f, 0x96, 0xbf, 0xff, 0xc0, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x18, 0x08, 0x03, 0xe0, 0x38, 0x54, 0x40, 0x30, 0x08,
      0x00, 0xcb, 0x02, 0xee, 0x00, 0x80, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x01, 0x20, 0xc0, 0x7d, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x05, 0x30, 0x1c,
      0x00, 0x40, 0x04, 0x00, 0x02, 0x09, 0x02, 0x28, 0x58, 0x10, 0x00, 0x00, 0x03,
      0xfe, 0x00, 0x02, 0x96, 0xe5, 0xff, 0xae, 0x80,
    };

    template<typename Bytes>
    void write_bits(Bytes &data, std::size_t offset, unsigned count, std::uint32_t value) {
      for (unsigned i = 0; i < count; ++i) {
        const auto bit = offset + i;
        const auto mask = static_cast<std::uint8_t>(1u << (7 - bit % 8));
        auto &byte = data[bit / 8];
        byte = static_cast<std::uint8_t>((byte & ~mask) | (((value >> (count - 1 - i)) & 1u) ? mask : 0));
      }
    }

    std::uint32_t crc32_mpeg2(view_t bytes) {
      std::uint32_t crc = 0xffffffff;
      for (const auto byte : bytes) {
        crc ^= static_cast<std::uint32_t>(byte) << 24;
        for (unsigned i = 0; i < 8; ++i) {
          crc = (crc << 1) ^ (crc & 0x80000000u ? 0x04c11db7u : 0);
        }
      }
      return crc;
    }

    std::uint16_t nits_to_pq(double nits) {
      constexpr auto m1 = 2610.0 / 16384;
      constexpr auto m2 = 2523.0 / 32;
      constexpr auto c1 = 3424.0 / 4096;
      constexpr auto c2 = 2413.0 / 128;
      constexpr auto c3 = 2392.0 / 128;
      const auto x = std::pow(std::clamp(nits, 0.0, 10000.0) / 10000, m1);
      return static_cast<std::uint16_t>(std::lround(4095 * std::pow((c1 + c2 * x) / (1 + c3 * x), m2)));
    }

    void append_rpu(bytes_t &out, unsigned temporal_id_plus_one, scene_t scene, const mastering_t &mastering, bool refresh) {
      auto rbsp = refresh ? refresh_rpu : continuation_rpu;
      // Source range comes from mastering data. Level 1 describes the picture
      // and Level 6 carries the base layer mastering display and light levels.
      write_bits(rbsp, refresh ? 775 : 773, 12, mastering.source_min_pq());
      write_bits(rbsp, refresh ? 787 : 785, 12, mastering.source_max_pq());
      write_bits(rbsp, 829, 12, scene.min_pq);
      write_bits(rbsp, 841, 12, scene.max_pq);
      write_bits(rbsp, 853, 12, scene.avg_pq);
      write_bits(rbsp, 955, 16, mastering.max_nits);
      write_bits(rbsp, 971, 16, mastering.min_nits_times_10000);
      write_bits(rbsp, 987, 16, mastering.max_cll);
      write_bits(rbsp, 1003, 16, mastering.max_fall);
      write_bits(rbsp, (rbsp.size() - 5) * 8, 32, crc32_mpeg2(view_t(rbsp).subspan(1, rbsp.size() - 6)));

      out.insert(out.end(), {0, 0, 0, 1, 62 << 1, static_cast<std::uint8_t>(temporal_id_plus_one)});
      unsigned zeros = 0;
      for (const auto byte : rbsp) {
        if (zeros == 2 && byte <= 3) {
          out.push_back(3);
          zeros = 0;
        }
        out.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
      }
    }
  }  // namespace

  std::uint16_t mastering_t::source_min_pq() const {
    return nits_to_pq(min_nits_times_10000 / 10000.0);
  }

  std::uint16_t mastering_t::source_max_pq() const {
    return nits_to_pq(max_nits);
  }

  std::optional<scene_t> summarize(const hdr10plus::pq_statistics_t &stats, std::uint64_t pixels) {
    if (!pixels || pixels > UINT32_MAX) {
      return std::nullopt;
    }
    const auto p1 = (pixels + 99) / 100;
    const auto p99 = (pixels * 99 + 99) / 100;
    std::uint64_t total = 0;
    std::uint64_t weighted = 0;
    int low = -1;
    int high = -1;
    for (unsigned i = 0; i < stats.maxrgb_counts.size(); ++i) {
      const auto count = stats.maxrgb_counts[i];
      total += count;
      weighted += std::uint64_t {count} * i;
      if (low < 0 && total >= p1) {
        low = static_cast<int>(i);
      }
      if (high < 0 && total >= p99) {
        high = static_cast<int>(i);
      }
    }
    if (total != pixels) {
      return std::nullopt;
    }
    const auto min_pq = std::min((low * 4095 + 511) / 1023, 12);
    const auto max_pq = std::max((high * 4095 + 511) / 1023, 2081);
    const auto mean = static_cast<int>(std::lround(4095.0 * weighted / (1023 * pixels)));
    const auto avg_pq = std::clamp(mean, 819, max_pq - 1);
    return scene_t {static_cast<std::uint16_t>(min_pq), static_cast<std::uint16_t>(max_pq), static_cast<std::uint16_t>(avg_pq)};
  }

  std::optional<bytes_t> insert_hevc(view_t unit, scene_t scene, const mastering_t &mastering, bool scene_refresh) {
    std::size_t at = annexb::find_start_code(unit.data(), 0, unit.size());
    if (at == unit.size() || std::ranges::any_of(unit.first(at), [](auto b) { return b != 0; })) {
      return std::nullopt;
    }
    unsigned temporal_id_plus_one = 0;
    auto insertion = unit.size();
    for (; at < unit.size();) {
      const auto nal = at + 3;
      const auto next = annexb::find_start_code(unit.data(), nal, unit.size());
      if (next - nal < 2 || (unit[nal] & 0x81) || (unit[nal + 1] & 0xf8) || !(unit[nal + 1] & 7)) {
        return std::nullopt;
      }
      const auto type = (unit[nal] >> 1) & 63;
      if (type == 62) {
        return std::nullopt;
      }
      if (type <= 31) {
        if (next - nal < 3 || at >= insertion) {
          return std::nullopt;
        }
        const bool first_slice = unit[nal + 2] & 0x80;
        if (first_slice == (temporal_id_plus_one != 0) ||
            (!first_slice && (unit[nal + 1] & 7) != temporal_id_plus_one)) {
          return std::nullopt;
        }
        temporal_id_plus_one = unit[nal + 1] & 7;
      } else if (type == 36 || type == 37) {
        // Insert ahead of an end marker, including its leading zero if present.
        insertion = std::min(insertion, at != 0 && unit[at - 1] == 0 ? at - 1 : at);
      }
      at = next;
    }
    if (!temporal_id_plus_one) {
      return std::nullopt;
    }

    bytes_t out;
    out.reserve(unit.size() + 160);
    out.insert(out.end(), unit.begin(), unit.begin() + insertion);
    append_rpu(out, temporal_id_plus_one, scene, mastering, scene_refresh);
    out.insert(out.end(), unit.begin() + insertion, unit.end());
    return out;
  }
}  // namespace video::dolby_vision
