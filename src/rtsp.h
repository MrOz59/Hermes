/**
 * @file src/rtsp.h
 * @brief Declarations for RTSP streaming.
 */
#pragma once

// standard includes
#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// local includes
#include "crypto.h"
#include "thread_safe.h"
#include "uuid.h"


// Resolve circular dependencies
namespace stream {
  struct session_t;
  namespace session {
    struct video_traffic_t;
  }
}

namespace input {
  class gamepad_state_file_t;
}

namespace rtsp_stream {
  constexpr auto RTSP_SETUP_PORT = 21;

  struct launch_session_t {
    uint32_t id;
    // Serialize the final RTSP handoff against an HTTPS cancellation. A
    // socket may retain this object after the pending event is removed.
    std::mutex lifecycle_mutex;
    std::atomic_bool cancelled {false};

    crypto::aes_t gcm_key;
    crypto::aes_t iv;

    std::string av_ping_payload;
    uint32_t control_connect_data;

    std::string device_name;
    std::string unique_id;
    crypto::PERM perm;
    std::shared_ptr<const crypto::named_cert_t> paired_client;

    bool input_only;
    bool host_audio;
    bool enable_mic {};  ///< The client set up a microphone stream.
    int width;
    int height;
    int fps;
    int gcmap;
    std::shared_ptr<input::gamepad_state_file_t> gamepad_state;
    int surround_info;
    std::string surround_params;
    bool enable_hdr;
    bool dolby_vision_game {false};  ///< The host app opts into Dolby Vision Game signaling.
    bool game_hdr_mapping {false};
    bool enable_sops;
    bool virtual_display;
    /// The client's own virtual-display choice, when it stated one (Hestia's
    /// session/prepare). Launch arguments cannot say "off": 0 means unset.
    std::optional<bool> client_virtual_display;
    /// The resolution scale the client asked for, when it sent one
    /// (launch argument scaleFactor, or Hestia's session/prepare).
    std::optional<int> client_scale_factor;
    /// Set once the launch has decided virtual_display under the app's rules,
    /// so execute() uses that decision instead of re-deriving it.
    bool virtual_display_decided = false;
    std::string launch_error_message;
    // Experimental Linux Hermes-KMS multi-output state. The display is owned
    // by the streaming session rather than by the process/app lifetime.
    bool session_scoped_virtual_display = false;
    // True only while the launch/RTSP handshake still owns cleanup. This is
    // cleared when ownership moves to stream::session_t.
    bool session_virtual_display_cleanup_pending = false;
    std::string display_name;
    // Experimental Linux session isolation. One Hermes process may own many
    // independent compositor/app runtimes, one for each Moonlight session.
    bool isolated_session = false;
    uint32_t isolated_runtime_owner_id = 0;
    std::string isolated_session_profile;
    std::string isolated_runtime_id;
    std::string isolated_seat_id;
    std::string drm_device_path;
    std::string wayland_display;
    /// Private Wayland endpoint for KWin input, including a DRM-captured desktop.
    std::string kwin_input_socket;
    std::string kwin_wayland_socket;
    std::string kwin_pipewire_socket;
    uint32_t scale_factor;
    std::string launch_mode;

    std::optional<crypto::cipher::gcm_t> rtsp_cipher;
    std::string rtsp_url_scheme;
    uint32_t rtsp_iv_counter;

    std::list<crypto::command_entry_t> client_do_cmds;
    std::list<crypto::command_entry_t> client_undo_cmds;

    uuid_util::uuid_t display_guid{};
  };

  /**
   * Publish a launch for the RTSP handshake.
   * @return false when another handshake is already pending.
   */
  bool launch_session_raise(std::shared_ptr<launch_session_t> launch_session);

  /**
   * @brief Clear state for the specified launch session.
   * @param launch_session_id The ID of the session to clear.
   */
  void launch_session_clear(uint32_t launch_session_id);

  /**
   * Cancel a pending RTSP launch for one paired client without touching any
   * other client's handshake.
   */
  bool cancel_pending_launch(const std::string_view &uuid);

  /**
   * @brief Get the number of active sessions.
   * @return Count of active sessions.
   */
  int session_count();

  int shared_session_count();

  /**
   * @brief Get a short identifier for why the most recent session ended.
   * @return e.g. "client_quit", "client_lost", "server_stopped", "unknown".
   */
  std::string_view last_termination_reason();

  std::shared_ptr<stream::session_t>
  find_session(const std::string_view& uuid);

  std::optional<bool> session_is_isolated(const std::string_view &uuid);

  std::list<std::string>
  get_all_session_uuids();

  std::vector<stream::session::video_traffic_t> session_video_traffic();

  /** Terminates only the session associated with a paired client. */
  bool terminate_session(const std::string_view &uuid);

  /** Terminates only shared-host streaming sessions. */
  void terminate_shared_sessions();

  /**
   * @brief Terminates all running streaming sessions.
   */
  void terminate_sessions();

  /**
   * @brief Runs the RTSP server loop.
   */
  void start();

  /**
   * @brief The `surround-params` value the RTSP DESCRIBE reply advertises for an audio layout.
   *
   * Channel count, stream count, coupled-stream count, then the channel
   * mapping, with the normal-quality 5.1 and 7.1 mappings rotated to undo the
   * rotation Moonlight applies to them.
   * @param config An `audio::stream_config_e` value.
   */
  std::string surround_params(int config);
}  // namespace rtsp_stream
