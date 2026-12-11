/**
 * @file src/platform/linux/service_lifecycle.h
 * @brief Recognize our installed user service without trusting inherited environment variables.
 */
#pragma once
#include <string_view>

namespace platf {
  /**
   * The name of our user service when this /proc/self/cgroup entry is one:
   * hermes.service, or sunshine.service where a package still ships that name.
   * Empty for anything else.
   */
  inline std::string_view hermes_user_service_unit(std::string_view entry) {
    // Accept unified and legacy systemd cgroup entries. A terminal can inherit
    // INVOCATION_ID from another unit, so that environment variable is not proof.
    const auto first = entry.find(':');
    const auto second = first == std::string_view::npos ? first : entry.find(':', first + 1);
    if (second == std::string_view::npos) {
      return {};
    }
    const auto path = entry.substr(second + 1);
    if (path.find("/user@") == std::string_view::npos) {
      return {};
    }
    for (const std::string_view unit : {std::string_view {"hermes.service"}, std::string_view {"sunshine.service"}}) {
      if (path.size() > unit.size() && path.ends_with(unit) && path[path.size() - unit.size() - 1] == '/') {
        return unit;
      }
    }
    return {};
  }

  inline bool is_hermes_user_service_cgroup(std::string_view entry) {
    return !hermes_user_service_unit(entry).empty();
  }
}  // namespace platf
