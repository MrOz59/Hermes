/**
 * @file src/hevc_hdr10plus.cpp
 * @brief In-band HDR10+ metadata for a single HEVC access unit.
 */
#include "hevc_hdr10plus.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

extern "C" {
#include <libavutil/hdr_dynamic_metadata.h>
}

#include "annexb.h"

namespace video::hdr10plus {
  namespace {
    using bytes_t = std::vector<std::uint8_t>;
    using view_t = std::span<const std::uint8_t>;

    // ITU-T T.35 country, provider, provider-oriented code, and ST 2094-40 application ID.
    constexpr std::array<std::uint8_t, 6> identifier {0xb5, 0x00, 0x3c, 0x00, 0x01, 4};
    constexpr std::uint8_t registered_user_data = 4;
    constexpr std::uint8_t prefix_sei = 39;
    constexpr std::uint8_t suffix_sei = 40;

    bool is_hdr10plus(view_t payload) {
      return payload.size() >= identifier.size() &&
             std::ranges::equal(payload.first(identifier.size()), identifier);
    }

    bool is_profile_a(view_t t35) {
      if (!is_hdr10plus(t35) || t35.size() <= identifier.size() ||
          t35.size() > identifier.size() + AV_HDR_PLUS_MAX_PAYLOAD_SIZE) {
        return false;
      }
      const auto body = t35.subspan(identifier.size());
      AVDynamicHDRPlus metadata {};
      return av_dynamic_hdr_plus_from_t35(&metadata, body.data(), body.size()) >= 0 &&
             metadata.application_version == 1 && metadata.num_windows == 1 &&
             metadata.targeted_system_display_maximum_luminance.num == 0 &&
             !metadata.targeted_system_display_actual_peak_luminance_flag &&
             !metadata.mastering_display_actual_peak_luminance_flag &&
             !metadata.params[0].tone_mapping_flag &&
             !metadata.params[0].color_saturation_mapping_flag;
    }

    std::optional<std::uint64_t> read_leb128(view_t &data) {
      std::uint64_t value = 0;
      for (unsigned shift = 0; shift < 56 && !data.empty(); shift += 7) {
        const auto byte = data.front();
        data = data.subspan(1);
        value |= std::uint64_t(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
          return value;
        }
      }
      return std::nullopt;
    }

    void write_leb128(bytes_t &data, std::size_t value) {
      while (value >= 128) {
        data.push_back(static_cast<std::uint8_t>((value & 0x7f) | 0x80));
        value >>= 7;
      }
      data.push_back(static_cast<std::uint8_t>(value));
    }

    /// Read the SEI payload type or length, discarding the bytes it used.
    std::optional<std::size_t> read_sei_value(view_t &messages) {
      std::size_t value = 0;
      while (!messages.empty()) {
        const auto byte = messages.front();
        messages = messages.subspan(1);
        if (value > std::numeric_limits<std::size_t>::max() - byte) {
          return std::nullopt;
        }
        value += byte;
        if (byte != 0xff) {
          return value;
        }
      }
      return std::nullopt;
    }

    bool sei_allows_insertion(view_t body) {
      bytes_t rbsp;
      rbsp.reserve(body.size());
      unsigned zeros = 0;
      for (std::size_t i = 0; i < body.size(); ++i) {
        const auto byte = body[i];
        if (zeros == 2 && byte <= 3) {
          if (byte != 3 || i + 1 == body.size() || body[i + 1] > 3) {
            return false;
          }
          zeros = 0;
          continue;
        }
        rbsp.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
      }
      if (rbsp.empty() || rbsp.back() != 0x80) {
        return false;
      }

      // SEI messages end on a byte boundary, followed by rbsp_trailing_bits.
      view_t messages {rbsp.data(), rbsp.size() - 1};
      while (!messages.empty()) {
        const auto type = read_sei_value(messages);
        const auto size = read_sei_value(messages);
        if (!type || !size || *size > messages.size() ||
            (*type == registered_user_data && is_hdr10plus(messages.first(*size)))) {
          return false;
        }
        messages = messages.subspan(*size);
      }
      return true;
    }

    void write_sei_value(bytes_t &output, std::size_t value) {
      output.insert(output.end(), value / 255, 0xff);
      output.push_back(static_cast<std::uint8_t>(value % 255));
    }

    void write_prefix_sei(bytes_t &output, view_t metadata, std::uint8_t temporal_id_plus_one) {
      bytes_t rbsp {registered_user_data};
      write_sei_value(rbsp, metadata.size());
      rbsp.insert(rbsp.end(), metadata.begin(), metadata.end());
      rbsp.push_back(0x80);

      output.insert(output.end(), {0, 0, 0, 1, prefix_sei << 1, temporal_id_plus_one});
      unsigned zeros = 0;
      for (const auto byte : rbsp) {
        if (zeros == 2 && byte <= 3) {
          output.push_back(3);
          zeros = 0;
        }
        output.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
      }
    }
  }  // namespace

  bytes_t make_profile_a(const pq_statistics_t &stats, std::uint64_t pixel_count) {
    constexpr int luminance_units = 100'000;  // 10,000 nits in units of 0.1 nit.
    constexpr std::array<std::uint8_t, 9> percentiles {1, 5, 10, 25, 50, 75, 90, 95, 99};
    static const auto luminance = [] {
      std::array<double, pq_levels> table {};
      constexpr double m1 = 2610.0 / 16384.0;
      constexpr double m2 = 2523.0 / 32.0;
      constexpr double c1 = 3424.0 / 4096.0;
      constexpr double c2 = 2413.0 / 128.0;
      constexpr double c3 = 2392.0 / 128.0;
      for (std::size_t i = 0; i < table.size(); ++i) {
        const auto n = std::pow(double(i) / (pq_levels - 1), 1 / m2);
        table[i] = std::pow(std::max(n - c1, 0.0) / (c2 - c3 * n), 1 / m1) * luminance_units;
      }
      return table;
    }();

    const auto &counts = stats.maxrgb_counts;
    if (!pixel_count || pixel_count > std::numeric_limits<std::uint32_t>::max() ||
        std::accumulate(counts.begin(), counts.end(), std::uint64_t {}) != pixel_count ||
        std::ranges::any_of(stats.component_peaks, [](auto v) { return v >= pq_levels; })) {
      return {};
    }
    const auto peak = *std::ranges::max_element(stats.component_peaks);
    if (!counts[peak] || std::ranges::any_of(std::span(counts).subspan(peak + 1), [](auto n) { return n != 0; })) {
      return {};
    }

    AVDynamicHDRPlus metadata {};
    metadata.application_version = 1;
    metadata.num_windows = 1;
    metadata.targeted_system_display_maximum_luminance = {0, 1};
    auto &window = metadata.params[0];
    auto quantize = [](double value) -> AVRational { return {static_cast<int>(std::lround(value)), luminance_units}; };
    for (std::size_t c = 0; c < stats.component_peaks.size(); ++c) {
      window.maxscl[c] = quantize(luminance[stats.component_peaks[c]]);
    }
    window.fraction_bright_pixels = {0, 1};
    window.num_distribution_maxrgb_percentiles = percentiles.size();
    double sum = 0;
    std::uint64_t cumulative = 0;
    std::size_t percentile = 0;
    for (std::size_t i = 0; i < counts.size(); ++i) {
      sum += counts[i] * luminance[i];
      cumulative += counts[i];
      while (percentile < percentiles.size() && cumulative * 100 >= pixel_count * percentiles[percentile]) {
        const auto p = percentiles[percentile];
        // Profile A reserves these entries. The others are luminance measurements.
        const auto value = p == 5 ? 0 : p == 10 ? 255 : luminance[i];
        window.distribution_maxrgb[percentile++] = {p, quantize(value)};
      }
    }
    window.average_maxrgb = quantize(sum / double(pixel_count));

    std::array<std::uint8_t, AV_HDR_PLUS_MAX_PAYLOAD_SIZE> body {};
    auto *data = body.data();
    auto size = body.size();
    if (av_dynamic_hdr_plus_to_t35(&metadata, &data, &size) < 0) {
      return {};
    }
    bytes_t payload(identifier.begin(), identifier.end());
    payload.insert(payload.end(), body.begin(), body.begin() + size);
    return payload;
  }

  std::optional<bytes_t> insert_hevc(view_t access_unit, view_t t35) {
    if (!is_profile_a(t35)) {
      return std::nullopt;
    }

    const auto size = access_unit.size();
    auto code = annexb::find_start_code(access_unit.data(), 0, size);
    if (code == size || std::ranges::any_of(access_unit.first(code), [](auto byte) { return byte != 0; })) {
      return std::nullopt;
    }

    std::optional<std::size_t> insertion;
    std::uint8_t temporal_id_plus_one = 0;
    while (code < size) {
      const auto start = code + 3;
      const auto next = annexb::find_start_code(access_unit.data(), start, size);
      auto end = next;
      while (end > start && access_unit[end - 1] == 0) {
        --end;
      }
      const auto nal = access_unit.subspan(start, end - start);
      if (nal.size() < 3 || (nal[0] & 0x81) != 0 || (nal[1] & 0xf8) != 0 || (nal[1] & 7) == 0) {
        return std::nullopt;  // Require a valid single-layer NAL header and a payload.
      }

      const auto type = nal[0] >> 1;
      if (type <= 31) {
        if ((nal[2] & 0x80) != 0) {
          if (insertion) {
            return std::nullopt;  // A second first slice belongs to another picture.
          }
          // Keep a four-byte start code intact if this slice has one.
          insertion = code > 0 && access_unit[code - 1] == 0 ? code - 1 : code;
          temporal_id_plus_one = nal[1] & 7;
        } else if (!insertion || (nal[1] & 7) != temporal_id_plus_one) {
          return std::nullopt;
        }
      } else if (insertion && ((type >= 32 && type <= 35) || type == prefix_sei)) {
        return std::nullopt;  // A prefix for another picture.
      } else if ((type == prefix_sei || type == suffix_sei) && !sei_allows_insertion(nal.subspan(2))) {
        return std::nullopt;
      }
      code = next;
    }

    if (!insertion) {
      return std::nullopt;
    }
    const auto prefix = access_unit.first(*insertion);
    const auto suffix = access_unit.subspan(*insertion);
    bytes_t result;
    result.reserve(size + t35.size() + 16);
    result.insert(result.end(), prefix.begin(), prefix.end());
    write_prefix_sei(result, t35, temporal_id_plus_one);
    result.insert(result.end(), suffix.begin(), suffix.end());
    return result;
  }

  std::optional<bytes_t> insert_av1(view_t access_unit, view_t t35) {
    if (!is_profile_a(t35)) {
      return std::nullopt;
    }

    constexpr std::uint8_t obu_sequence_header = 1;
    constexpr std::uint8_t obu_temporal_delimiter = 2;
    constexpr std::uint8_t obu_frame_header = 3;
    constexpr std::uint8_t obu_metadata = 5;
    constexpr std::uint8_t obu_frame = 6;
    constexpr std::uint8_t metadata_itut_t35 = 4;

    auto remaining = access_unit;
    std::optional<std::size_t> insertion;
    while (!remaining.empty()) {
      const auto offset = access_unit.size() - remaining.size();
      const auto header = remaining.front();
      remaining = remaining.subspan(1);
      if ((header & 0x83) != 0x02) {
        return std::nullopt;  // Low-overhead OBUs carry a size field.
      }
      if (header & 0x04) {
        if (remaining.empty() || remaining.front() != 0) {
          return std::nullopt;  // Only the base temporal and spatial layer.
        }
        remaining = remaining.subspan(1);
      }

      const auto size = read_leb128(remaining);
      if (!size || *size > remaining.size()) {
        return std::nullopt;
      }
      auto payload = remaining.first(static_cast<std::size_t>(*size));
      remaining = remaining.subspan(payload.size());
      const auto type = (header >> 3) & 0xf;
      if (type == obu_frame_header || type == obu_frame) {
        if (insertion || payload.empty()) {
          return std::nullopt;
        }
        insertion = offset;
      } else if (insertion && (type == obu_sequence_header || type == obu_temporal_delimiter)) {
        return std::nullopt;
      } else if (type == obu_metadata) {
        const auto metadata_type = read_leb128(payload);
        if (!metadata_type || (*metadata_type == metadata_itut_t35 && is_hdr10plus(payload))) {
          return std::nullopt;
        }
      }
    }

    if (!insertion) {
      return std::nullopt;
    }
    bytes_t result;
    const auto prefix = access_unit.first(*insertion);
    const auto suffix = access_unit.subspan(*insertion);
    result.reserve(access_unit.size() + t35.size() + 12);
    result.insert(result.end(), prefix.begin(), prefix.end());
    // AOMedia HDR10+ AV1 Metadata Handling Specification, sections 2.1 and 2.2.2.
    result.push_back((obu_metadata << 3) | 0x02);
    write_leb128(result, 1 + t35.size() + 1);
    result.push_back(metadata_itut_t35);
    result.insert(result.end(), t35.begin(), t35.end());
    result.push_back(0x80);  // AV1 trailing_bits.
    result.insert(result.end(), suffix.begin(), suffix.end());
    return result;
  }
}  // namespace video::hdr10plus
