/**
 * @file src/input_gamepad_state.cpp
 * @brief Atomic gamepad snapshots for Linux launch helpers.
 */
#include "input_gamepad_state.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <limits>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace input {
  namespace {
    constexpr unsigned slot_count = std::numeric_limits<std::uint16_t>::digits;

    std::uint16_t normalize_mask(int mask) {
      return mask >= 0 && mask <= std::numeric_limits<std::uint16_t>::max() ? static_cast<std::uint16_t>(mask) : 0;
    }

    bool write_snapshot(int fd, std::string_view content) {
      while (!content.empty()) {
        const auto count = ::write(fd, content.data(), content.size());
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          return false;
        }
        content.remove_prefix(count);
      }
      return true;
    }
  }  // namespace

  gamepad_state_file_t::gamepad_state_file_t(int announced_mask):
      announced_ {normalize_mask(announced_mask)},
      pending_ {announced_} {
  }

  std::shared_ptr<gamepad_state_file_t> gamepad_state_file_t::create(int announced_mask) noexcept {
    const auto *runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) {
      return {};
    }
    try {
      return create(announced_mask, std::filesystem::path {runtime});
    } catch (...) {
      return {};
    }
  }

  std::shared_ptr<gamepad_state_file_t> gamepad_state_file_t::create(int announced_mask, const std::filesystem::path &runtime_directory) noexcept {
    struct stat info {};
    if (!runtime_directory.is_absolute() || ::lstat(runtime_directory.c_str(), &info) != 0 ||
        !S_ISDIR(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 0777) != 0700) {
      return {};
    }

    try {
      auto result = std::shared_ptr<gamepad_state_file_t> {new gamepad_state_file_t {announced_mask}};
      auto directory = (runtime_directory / "hermes-input-XXXXXX").string();
      if (!::mkdtemp(directory.data())) {
        return {};
      }
      try {
        result->directory_ = directory;
        result->path_ = result->directory_ / "gamepads.json";
        result->next_path_ = result->directory_ / "gamepads.next";
      } catch (...) {
        ::rmdir(directory.c_str());
        return {};
      }
      return result->publish() ? result : nullptr;
    } catch (...) {
      return {};
    }
  }

  gamepad_state_file_t::~gamepad_state_file_t() {
    if (!directory_.empty()) {
      ::unlink(next_path_.c_str());
      ::unlink(path_.c_str());
      ::rmdir(directory_.c_str());
    }
  }

  const std::filesystem::path &gamepad_state_file_t::path() const {
    return path_;
  }

  void gamepad_state_file_t::attach(unsigned slot) noexcept {
    if (slot < slot_count) {
      const auto bit = std::uint16_t {1} << slot;
      std::lock_guard lock {mutex_};
      pending_ &= ~bit;
      attached_ |= bit;
      publish();
    }
  }

  void gamepad_state_file_t::remove(unsigned slot) noexcept {
    if (slot < slot_count) {
      const auto bit = std::uint16_t {1} << slot;
      std::lock_guard lock {mutex_};
      pending_ &= ~bit;
      attached_ &= ~bit;
      publish();
    }
  }

  void gamepad_state_file_t::clear() noexcept {
    std::lock_guard lock {mutex_};
    announced_ = 0;
    pending_ = 0;
    attached_ = 0;
    publish();
  }

  bool gamepad_state_file_t::publish() const noexcept {
    try {
      auto json = "{\"version\":1,\"announced_mask\":" + std::to_string(announced_) + ",\"controllers\":[";
      bool first = true;
      for (unsigned slot = 0; slot < slot_count; ++slot) {
        const auto bit = std::uint16_t {1} << slot;
        if (!((pending_ | attached_) & bit)) {
          continue;
        }
        if (!first) {
          json += ',';
        }
        first = false;
        json += "{\"client_index\":" + std::to_string(slot) + ",\"state\":\"" +
                ((attached_ & bit) ? "attached" : "pending") + "\"}";
      }
      json += "]}\n";

      const auto fd = ::open(next_path_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (fd >= 0) {
        const bool written = write_snapshot(fd, json);
        const bool closed = ::close(fd) == 0;
        if (written && closed && ::rename(next_path_.c_str(), path_.c_str()) == 0) {
          return true;
        }
        ::unlink(next_path_.c_str());
      }
    } catch (...) {
      // Diagnostics must never disrupt input or streaming.
    }
    // A reader should fall back if the current snapshot could not be published.
    ::unlink(path_.c_str());
    return false;
  }
}  // namespace input
