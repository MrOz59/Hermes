/**
 * @file src/stream_history.h
 * @brief Completed video streams for each paired device.
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace stream {
  struct completed_stream_t {
    std::int64_t connected_at_ms;
    std::int64_t ended_at_ms;
    std::uint64_t duration_seconds;
  };

  NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(completed_stream_t, connected_at_ms, ended_at_ms, duration_seconds)

  struct client_stream_history_t {
    std::uint64_t total_seconds {};
    std::vector<completed_stream_t> recent;
  };

  NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(client_stream_history_t, total_seconds, recent)

  class stream_history_t {
  public:
    static constexpr std::size_t recent_limit = 10;

    // An empty path keeps the history in memory, as in fresh-state mode.
    explicit stream_history_t(std::filesystem::path path):
        path {std::move(path)} {
      if (this->path.empty()) {
        return;
      }
      std::ifstream input {this->path};
      if (!input) {
        return;
      }
      const auto saved = nlohmann::json::parse(input, nullptr, false);
      if (saved.is_object()) {
        for (const auto &[id, value] : saved.items()) {
          try {
            auto entry = value.get<client_stream_history_t>();
            if (entry.recent.size() > recent_limit) {
              entry.recent.resize(recent_limit);
            }
            clients.emplace(id, std::move(entry));
          } catch (const nlohmann::json::exception &) {
            // A malformed device entry must not hide other clients' history.
          }
        }
      }
    }

    std::optional<client_stream_history_t> find(const std::string &id) const {
      std::lock_guard lock {mutex};
      const auto entry = clients.find(id);
      if (entry == clients.end()) {
        return std::nullopt;
      }
      return entry->second;
    }

    bool record(const std::string &id, const completed_stream_t &session) {
      std::lock_guard lock {mutex};
      auto &entry = clients[id];
      entry.total_seconds += session.duration_seconds;
      const auto position = std::ranges::lower_bound(entry.recent, session.ended_at_ms, std::greater {}, &completed_stream_t::ended_at_ms);
      entry.recent.insert(position, session);
      if (entry.recent.size() > recent_limit) {
        entry.recent.pop_back();
      }

      if (path.empty()) {
        return true;
      }
      auto temporary = path;
      temporary += ".tmp";
      std::ofstream output {temporary, std::ios::binary | std::ios::trunc};
      output << nlohmann::json(clients).dump();
      output.close();
      if (!output) {
        return false;
      }
      std::error_code error;
      std::filesystem::rename(temporary, path, error);
      return !error;
    }

  private:
    const std::filesystem::path path;
    mutable std::mutex mutex;
    std::unordered_map<std::string, client_stream_history_t> clients;
  };
}  // namespace stream
