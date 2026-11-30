/**
 * @file src/input.h
 * @brief Declarations for gamepad, keyboard, and mouse input handling.
 */
#pragma once

// standard includes
#include <cstdint>
#include <functional>
#include <span>

// local includes
#include "platform/common.h"
#include "thread_safe.h"
#include "crypto.h"

namespace input {
  struct input_t;
  class gamepad_state_file_t;

  void print(void *input);
  void reset(std::shared_ptr<input_t> &input);
  void passthrough(std::shared_ptr<input_t> &input, std::vector<std::uint8_t> &&input_data, const crypto::PERM& permission);

  [[nodiscard]] std::unique_ptr<platf::deinit_t> init();

  bool probe_gamepads();

  /**
   * @param session_tag Seat of an isolated session; empty for the host's.
   * @param launch_gamepads Gamepads to plug in now (the client's gcmap).
   * @param wayland_socket Private KWin desktop to drive instead; empty for none.
   * @param client_id The paired client's id, which its virtual gamepads are identified by.
   * @param gamepad_state Optional snapshot owned by the app's initiating stream.
   */
  std::shared_ptr<input_t> alloc(
    safe::mail_t mail,
    const std::string &session_tag = {},
    int launch_gamepads = 0,
    const std::string &wayland_socket = {},
    const std::string &client_id = {},
    std::shared_ptr<gamepad_state_file_t> gamepad_state = {}
  );

  /**
   * @brief Check an input packet's sizes before it is read as a structure.
   *
   * The header's size field and every fixed-size packet's structure must fit
   * in the bytes received, and the size must be the structure's own; text
   * packets may carry at most UTF8_TEXT_EVENT_MAX_COUNT bytes.
   * @param packet The packet as received, starting with its header.
   * @return Whether the packet can be queued.
   */
  bool is_valid_packet(std::span<const std::uint8_t> packet);

#ifdef HERMES_TESTS
  /**
   * @brief Construct a stream with injected devices and no delayed mouse movement.
   * @param mail Stream mailbox.
   * @param platform Owning platform input handle (a fake runtime in unit tests).
   * @param client Owning per-client input context from that handle.
   * @return Independent stream input state for exercising protocol and reset paths.
   */
  std::shared_ptr<input_t> alloc_for_testing(
    safe::mail_t mail,
    std::shared_ptr<platf::input_t> platform,
    std::unique_ptr<platf::client_input_t> client
  );
#endif

  /**
   * @brief The rectangle a touchscreen or a pen is addressed in.
   *
   * @param output_width Width of the streamed output.
   * @param output_height Height of the streamed output.
   * @param offset_x Horizontal offset of that output within the desktop.
   * @param offset_y Vertical offset of that output within the desktop.
   * @param env_width Width of the whole desktop.
   * @param env_height Height of the whole desktop.
   * @param binds_to_output Whether the session maps such a device onto one
   *        output, which makes its coordinates relative to that output.
   */
  platf::touch_port_t direct_device_port(
    int output_width,
    int output_height,
    int offset_x,
    int offset_y,
    int env_width,
    int env_height,
    bool binds_to_output
  );

  struct touch_port_t: public platf::touch_port_t {
    int env_width, env_height;

    /**
     * The rectangle a touchscreen or a pen is addressed in. A compositor that
     * binds such a device to one output measures it against that output
     * alone; elsewhere the device spans the desktop, and the streamed
     * output's place in it is part of the coordinate.
     */
    platf::touch_port_t device_port;

    // Offset x and y coordinates of the client
    float client_offsetX, client_offsetY;

    float scalar_inv;

    explicit operator bool() const {
      return width != 0 && height != 0 && env_width != 0 && env_height != 0;
    }
  };

  /**
   * @brief Scale the ellipse axes according to the provided size.
   * @param val The major and minor axis pair.
   * @param rotation The rotation value from the touch/pen event.
   * @param scalar The scalar cartesian coordinate pair.
   * @return The major and minor axis pair.
   */
  std::pair<float, float> scale_client_contact_area(const std::pair<float, float> &val, uint16_t rotation, const std::pair<float, float> &scalar);
}  // namespace input
