/**
 * @file src/device_name.h
 * @brief Distinct names for paired devices in the saved state.
 *
 * Pure logic, so it can be tested without a state file.
 */
#pragma once

// standard includes
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_set>

namespace nvhttp {

  /**
   * @brief The name without a trailing " (N)" that de-duplication appends.
   *
   * Only a parenthesised number at the very end counts, so names a person
   * chose, such as "Steam Deck (OLED)", come back unchanged.
   */
  inline std::string_view without_duplicate_suffix(std::string_view name) {
    if (name.size() < 4 || name.back() != ')') {
      return name;
    }
    const auto open = name.rfind(" (");
    if (open == std::string_view::npos) {
      return name;
    }
    const auto digits = name.substr(open + 2, name.size() - open - 3);
    if (digits.empty()) {
      return name;
    }
    for (const char c : digits) {
      if (!std::isdigit(static_cast<unsigned char>(c))) {
        return name;
      }
    }
    return name.substr(0, open);
  }

  /**
   * @brief Hands out device names that are distinct within one save.
   *
   * A name is kept as it is unless an earlier device already has it. A repeat
   * gets the lowest free " (N)" suffix, replacing one it already had, so
   * "Pixel", "Pixel" is saved as "Pixel", "Pixel (2)" and that loads and saves
   * again unchanged.
   */
  class device_name_deduplicator {
  public:
    std::string unique(const std::string &name) {
      if (used.insert(name).second) {
        return name;
      }
      const std::string base {without_duplicate_suffix(name)};
      for (int n = 2;; ++n) {
        auto candidate = base + " (" + std::to_string(n) + ")";
        if (used.insert(candidate).second) {
          return candidate;
        }
      }
    }

  private:
    std::unordered_set<std::string> used;
  };

}  // namespace nvhttp
