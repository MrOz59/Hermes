/**
 * @file src/config.h
 * @brief Declarations for the configuration of Sunshine.
 */
#pragma once

// standard includes
#include <bitset>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// local includes
#include "nvenc/nvenc_config.h"

namespace config {
  // track modified config options
  inline std::unordered_map<std::string, std::string> modified_config_settings;

  struct video_t {
    bool headless_mode;
    bool limit_framerate;
    bool double_refreshrate;
    // ffmpeg params
    int qp;  // higher == more compression and less quality

    int hevc_mode;
    int av1_mode;
    bool hevc_dolby_vision;  // Experimental Profile 8.1 with Hermes-KMS and VAAPI.
    bool hevc_hdr10plus;  // HDR10+ with Linux Hermes-KMS and VAAPI. Retain the saved config key.

    int min_threads;  // Minimum number of threads/slices for CPU encoding
    int default_scale_factor;  // Host-side default resolution scale factor in percent; 100 = unchanged.

    struct {
      std::string sw_preset;
      std::string sw_tune;
      std::optional<int> svtav1_preset;
    } sw;

    nvenc::nvenc_config nv;

    struct {
      int preset;
      int multipass;
      int h264_coder;
      int aq;
      int vbv_percentage_increase;
    } nv_legacy;

    struct {
      bool strict_rc_buffer;
      int quality;  // ffmpeg VAAPI quality option, -1 = leave codec default.
      bool intra_refresh;  // rolling intra refresh, so a lost frame heals without a key frame
    } vaapi;

    std::string capture;
    std::string encoder;
    std::string adapter_name;
    std::string output_name;
    std::string virtual_display_backend;
    bool hermes_kms_multi_output;
    bool hermes_kms_isolated_sessions;
    std::string gamescope_backend;
    std::string hermes_kms_session_compositor;
    bool hermes_kms_detached_drm;
    std::string hermes_kms_detached_drm_preload;
    std::string hermes_kms_detached_drm_launcher;
    bool hermes_kms_plasma_gpu_pairing;  // Plasma's own KWin through hermes-kms-kwin --session
    std::string isolation_method;

    struct dd_t {
      struct workarounds_t {
        std::chrono::milliseconds hdr_toggle_delay;  ///< Specify whether to apply HDR high-contrast color workaround and what delay to use.
      };

      enum class config_option_e {
        disabled,  ///< Disable the configuration for the device.
        verify_only,  ///< @seealso{display_device::SingleDisplayConfiguration::DevicePreparation}
        ensure_active,  ///< @seealso{display_device::SingleDisplayConfiguration::DevicePreparation}
        ensure_primary,  ///< @seealso{display_device::SingleDisplayConfiguration::DevicePreparation}
        ensure_only_display  ///< @seealso{display_device::SingleDisplayConfiguration::DevicePreparation}
      };

      enum class resolution_option_e {
        disabled,  ///< Do not change resolution.
        automatic,  ///< Change resolution and use the one received from Moonlight.
        manual  ///< Change resolution and use the manually provided one.
      };

      enum class refresh_rate_option_e {
        disabled,  ///< Do not change refresh rate.
        automatic,  ///< Change refresh rate and use the one received from Moonlight.
        manual  ///< Change refresh rate and use the manually provided one.
      };

      enum class hdr_option_e {
        disabled,  ///< Do not change HDR settings.
        automatic  ///< Change HDR settings and use the state requested by Moonlight.
      };

      struct mode_remapping_entry_t {
        std::string requested_resolution;
        std::string requested_fps;
        std::string final_resolution;
        std::string final_refresh_rate;
      };

      struct mode_remapping_t {
        std::vector<mode_remapping_entry_t> mixed;  ///< To be used when `resolution_option` and `refresh_rate_option` is set to `automatic`.
        std::vector<mode_remapping_entry_t> resolution_only;  ///< To be use when only `resolution_option` is set to `automatic`.
        std::vector<mode_remapping_entry_t> refresh_rate_only;  ///< To be use when only `refresh_rate_option` is set to `automatic`.
      };

      config_option_e configuration_option;
      resolution_option_e resolution_option;
      std::string manual_resolution;  ///< Manual resolution in case `resolution_option == resolution_option_e::manual`.
      refresh_rate_option_e refresh_rate_option;
      std::string manual_refresh_rate;  ///< Manual refresh rate in case `refresh_rate_option == refresh_rate_option_e::manual`.
      hdr_option_e hdr_option;
      std::chrono::milliseconds config_revert_delay;  ///< Time to wait until settings are reverted (after stream ends/app exists).
      bool config_revert_on_disconnect;  ///< Specify whether to revert display configuration on client disconnect.
      mode_remapping_t mode_remapping;
      workarounds_t wa;
    } dd;

    int max_bitrate;  // Maximum bitrate, sets ceiling in kbps for bitrate requested from client
    double minimum_fps_target;  ///< Lowest framerate that will be used when streaming. Range 0-1000, 0 = half of client's requested framerate.

    std::string fallback_mode;
    bool isolated_virtual_display_option;
    bool ignore_encoder_probe_failure;
    bool pyrowave;
  };

  struct audio_t {
    std::string sink;
    bool stream;
    bool stream_mic;
    bool keep_default;
    bool auto_capture;
  };

  constexpr int ENCRYPTION_MODE_NEVER = 0;  // Never use video encryption, even if the client supports it
  constexpr int ENCRYPTION_MODE_OPPORTUNISTIC = 1;  // Use video encryption if available, but stream without it if not supported
  constexpr int ENCRYPTION_MODE_MANDATORY = 2;  // Always use video encryption and refuse clients that can't encrypt

  struct stream_t {
    std::chrono::milliseconds ping_timeout;

    std::string file_apps;

    int fec_percentage;

    // Size FEC parity from the client's own loss reports instead of the fixed
    // percentage above, never exceeding adaptive_fec_max_percentage.
    bool adaptive_fec;
    int adaptive_fec_max_percentage;

    // Video encryption settings for LAN and WAN streams
    int lan_encryption_mode;
    int wan_encryption_mode;
  };

  struct nvhttp_t {
    // Could be any of the following values:
    // pc|lan|wan
    std::string origin_web_ui_allowed;

    std::string pkey;
    std::string cert;

    std::string sunshine_name;

    std::string file_state;

    std::string external_ip;
  };

  struct input_t {
    std::unordered_map<int, int> keybindings;

    std::chrono::milliseconds back_button_timeout;
    std::chrono::milliseconds key_repeat_delay;
    std::chrono::duration<double> key_repeat_period;

    std::string gamepad;
    std::string linux_gamepad_backend;
    bool ds4_back_as_touchpad_click;
    bool motion_as_ds4;
    bool touchpad_as_ds4;
    bool virtualhid_randomize_mac;

    bool keyboard;
    bool mouse;
    bool controller;


    bool high_resolution_scrolling;
    bool native_pen_touch;
    bool isolated_ignore_mouse_wiggle;
    bool isolated_hide_hid_gamepads;
    bool virtualhid_stable_mac;

    bool enable_input_only_mode;
    bool forward_rumble;
  };

  namespace flag {
    enum flag_e : std::size_t {
      PIN_STDIN = 0,  ///< Read PIN from stdin instead of http
      FRESH_STATE,  ///< Do not load or save state
      FORCE_VIDEO_HEADER_REPLACE,  ///< force replacing headers inside video data
      UPNP,  ///< Try Universal Plug 'n Play
      CONST_PIN,  ///< Use "universal" pin
      FLAG_SIZE  ///< Number of flags
    };
  }  // namespace flag

  struct prep_cmd_t {
    prep_cmd_t(std::string &&do_cmd, std::string &&undo_cmd, bool &&elevated):
        do_cmd(std::move(do_cmd)),
        undo_cmd(std::move(undo_cmd)),
        elevated(std::move(elevated)) {
    }

    explicit prep_cmd_t(std::string &&do_cmd, bool &&elevated):
        do_cmd(std::move(do_cmd)),
        elevated(std::move(elevated)) {
    }

    std::string do_cmd;
    std::string undo_cmd;
    bool elevated;
  };

  struct server_cmd_t {
    server_cmd_t(std::string &&cmd_name, std::string &&cmd_val, bool &&elevated):
        cmd_name(std::move(cmd_name)),
        cmd_val(std::move(cmd_val)),
        elevated(std::move(elevated)) {
    }
    std::string cmd_name;
    std::string cmd_val;
    bool elevated;
  };

  struct sunshine_t {
    bool hide_tray_controls;
    bool enable_pairing;
    bool enable_discovery;
    bool envvar_compatibility_mode;
    /// Appliance mode: run as a dedicated streaming appliance (auto-login into a
    /// headless/Gamescope session that boots straight into streaming). This is
    /// dormant scaffolding — the flag is parsed and readiness is reported via
    /// diagnostics, but no boot/login orchestration is performed yet. Off by
    /// default; enabling it currently has no runtime effect.
    bool appliance_mode;
    std::string locale;
    int min_log_level;
    std::bitset<flag::FLAG_SIZE> flags;
    std::string credentials_file;

    std::string username;
    std::string password;
    std::string salt;

    std::string config_file;

    struct cmd_t {
      std::string name;
      int argc;
      char **argv;
    } cmd;

    std::uint16_t port;
    std::string address_family;

    std::string log_file;
    bool notify_pre_releases;
    /// Show maintainer announcements (known issues, advisories) on the Web UI
    /// home page. Like notify_pre_releases this is consumed by the Web UI, not
    /// the host: turning it off stops the browser from fetching the feed.
    bool announcements;
    bool legacy_ordering;
    bool system_tray;
    /// Restart Hermes whenever it ends, unless it was stopped on purpose
    /// (`systemctl --user stop`, or Quit from the tray or the web UI).
    bool keep_running;
    std::vector<prep_cmd_t> prep_cmds;
    std::vector<prep_cmd_t> state_cmds;
    std::vector<server_cmd_t> server_cmds;

    /// Inhibit screen locking while a client is connected. Linux only: the
    /// inhibition is held through org.freedesktop.ScreenSaver on the D-Bus
    /// session bus.
    bool inhibit_screen_lock;
    /// Independent systemd-logind inhibitors held while at least one stream is active.
    bool inhibit_sleep_idle;
    bool inhibit_shutdown;
  };

  extern video_t video;
  extern audio_t audio;
  extern stream_t stream;
  extern nvhttp_t nvhttp;
  extern input_t input;
  extern sunshine_t sunshine;

  int parse(int argc, char *argv[]);
  std::unordered_map<std::string, std::string> parse_config(const std::string_view &file_content);

  /**
   * @brief Keys the Web UI's config response carries but that are never
   *        configuration: server-computed status, platform and version fields.
   *
   * They end up in a real hermes.conf, because saveConfig() persists whatever
   * the Web UI posts and the config page posts the whole response back. Two
   * places have to know about them and used to disagree: the parser, which
   * would otherwise report each as an unrecognized option, and the config
   * response, where a parsed value - always a string - replaced the structured
   * field of the same name and left the home page calling an array method on
   * "[]". One list, so the two cannot drift apart again.
   */
  const std::set<std::string> &server_computed_keys();
  /**
   * @brief Write the user's choice for starting Plasma's KWin through the
   * Hermes-KMS GPU pairing to the file hermes-kms-kwin --session reads
   * (~/.config/hermes-kms/kwin-session). Linux only; does nothing when the
   * Hermes-KMS launcher is not installed and the file does not exist yet.
   */
  void sync_plasma_gpu_pairing(bool enabled);
  /**
   * The value in the switch file hermes-kms-kwin --session reads at the next
   * Plasma login: true only for "enabled". Empty when there is no such file.
   */
  std::optional<bool> plasma_gpu_pairing_switch();
  /** Write or remove the hermes.service override that restarts Hermes whenever it ends. */
  void sync_keep_running(bool enabled);
}  // namespace config

