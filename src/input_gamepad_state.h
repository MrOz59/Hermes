/**
 * @file src/input_gamepad_state.h
 * @brief Session-local snapshot of announced and attached virtual gamepads.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>

namespace input {
  class gamepad_state_file_t {
  public:
    // Returns no snapshot if a private runtime directory cannot be opened.
    static std::shared_ptr<gamepad_state_file_t> create(int announced_mask) noexcept;
    static std::shared_ptr<gamepad_state_file_t> create(int announced_mask, const std::filesystem::path &runtime_directory) noexcept;

    ~gamepad_state_file_t();

    const std::filesystem::path &path() const;

    void attach(unsigned slot) noexcept;
    void remove(unsigned slot) noexcept;
    void clear() noexcept;

  private:
    explicit gamepad_state_file_t(int announced_mask);

    bool publish() const noexcept;

    std::filesystem::path directory_;
    std::filesystem::path path_;
    std::filesystem::path next_path_;
    std::mutex mutex_;
    std::uint16_t announced_;
    std::uint16_t pending_;
    std::uint16_t attached_ {};
  };
}  // namespace input
