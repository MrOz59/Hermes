/**
 * @file src/annexb.h
 * @brief Shared Annex B framing helpers.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace video::annexb {
  /// Offset of the next 00 00 01 start code at or after `from`, or `size`.
  inline std::size_t find_start_code(const std::uint8_t *data, std::size_t from, std::size_t size) {
    while (size >= 3 && from <= size - 3) {
      const auto *one = static_cast<const std::uint8_t *>(std::memchr(data + from + 2, 0x01, size - from - 2));
      if (!one) {
        break;
      }
      const auto at = static_cast<std::size_t>(one - data);
      if (data[at - 1] == 0 && data[at - 2] == 0) {
        return at - 2;
      }
      from = at - 1;
    }
    return size;
  }
}  // namespace video::annexb
