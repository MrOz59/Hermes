/**
 * @file src/process.h
 * @brief Declarations for the startup and shutdown of the apps started by a streaming Session.
 */
#pragma once

#ifndef __kernel_entry
  #define __kernel_entry
#endif

#ifndef BOOST_PROCESS_VERSION
  #define BOOST_PROCESS_VERSION 1
#endif

// standard includes
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// lib includes
#include <boost/process/v1/child.hpp>
#include <boost/process/v1/group.hpp>
#include <boost/process/v1/environment.hpp>
#include <boost/process/v1/search_path.hpp>
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "config.h"
#include "platform/common.h"
#include "rtsp.h"
#include "utility.h"

  #include "platform/linux/virtual_display.h"

#define VIRTUAL_DISPLAY_UUID "8902CB19-674A-403D-A587-41B092E900BA"
#define FALLBACK_DESKTOP_UUID "EAAC6159-089A-46A9-9E24-6436885F6610"
#define REMOTE_INPUT_UUID "8CB5C136-DA67-4F99-B4A1-F9CD35005CF4"
#define TERMINATE_APP_UUID "E16CBE1B-295D-4632-9A76-EC4180C857D3"
#define DETACHED_DESKTOP_UUID "5B1C7E0A-3D52-4F8E-9A61-2E7D0C4B9F13"
#define DETACHED_STEAM_UUID "A4E2F6C8-1B37-4D95-8C0E-7F3A9D2B6E51"

namespace proc {
  using file_t = util::safe_ptr_v2<FILE, int, fclose>;

  extern VDISPLAY::DRIVER_STATUS vDisplayDriverStatus;

  typedef config::prep_cmd_t cmd_t;

  /**
   * Where a launch belongs when independent Hermes-KMS sessions are available.
   *
   * This is deliberately a per-launch decision. Enabling the capability must
   * not move ordinary host-desktop applications into a private compositor.
   */
  enum class session_route_e {
    shared,
    isolated_application,
    isolated_desktop,
  };

  /**
   * pre_cmds -- guaranteed to be executed unless any of the commands fail.
   * detached -- commands detached from Sunshine
   * cmd -- Runs indefinitely until:
   *    No session is running and a different set of commands it to be executed
   *    Command exits
   * working_dir -- the process working directory. This is required for some games to run properly.
   * cmd_output --
   *    empty    -- The output of the commands are appended to the output of sunshine
   *    "null"   -- The output of the commands are discarded
   *    filename -- The output of the commands are appended to filename
   */
  struct ctx_t {
    std::vector<cmd_t> prep_cmds;
    std::vector<cmd_t> state_cmds;

    /**
     * Some applications, such as Steam, either exit quickly, or keep running indefinitely.
     *
     * Apps that launch normal child processes and terminate will be handled by the process
     * grouping logic (wait_all). However, apps that launch child processes indirectly or
     * into another process group (such as UWP apps) can only be handled by the auto-detach
     * heuristic which catches processes that exit 0 very quickly, but we won't have proper
     * process tracking for those.
     *
     * For cases where users just want to kick off a background process and never manage the
     * lifetime of that process, they can use detached commands for that.
     */
    std::vector<std::string> detached;

    std::string idx;
    std::string uuid;
    std::string name;
    std::string cmd;
    std::string working_dir;
    std::string output;
    std::string image_path;
    std::string id;
    std::string gamepad;
    bool elevated;
    bool auto_detach;
    bool wait_all;
    bool virtual_display;
    /// virtual_display applies to every client, overriding the client's own
    /// choice. Unset, it is the default for clients that make none.
    bool force_virtual_display {false};
    /// scale_factor applies to every client, overriding the client's own
    /// resolution scale. Unset, it is the default for clients that send none.
    bool force_scale_factor {false};
    bool virtual_display_primary;
    bool use_app_identity;
    bool per_client_app_identity;
    bool allow_client_commands;
    bool terminate_on_pause;
    bool unlock_host_session;
    /// Stop the app's detached commands, and all they started, when the app ends.
    bool stop_detached {true};
    /// Cap the application's frame rate at the stream's (DXVK, VKD3D-Proton, MangoHud).
    bool limit_fps {false};
    /// Signal Dolby Vision Game content for this application.
    bool dolby_vision_game {false};
    bool game_hdr_mapping {false};
    // default: follow the global isolation_method when a virtual display is requested.
    // gamescope/kwin_virtual: always run in that isolated session.
    std::string isolation_method;
    // Never isolate, whatever is requested.
    bool host_session {false};
    // Isolated sessions only: how long the compositor has to put its first
    // frame on the session's card. Zero picks the profile's default.
    std::chrono::seconds first_frame_timeout {0};
    // auto: extend the virtual display beside the physical outputs and follow
    // the global exclusive option. extend/detached/mirror/exclusive: force that
    // layout for this app's session, overriding the global option.
    std::string virtual_display_layout;
    // Isolated application sessions only. auto: on when the command's program
    // is steam. on: gamescope's Steam mode (-e) with games on their own
    // Xwayland. off: plain gamescope with one Xwayland.
    std::string gamescope_steam_mode;
    // Isolated application sessions only. Replaces the default optional
    // gamescope flags when not empty; Hermes still sets backend, card and mode.
    std::string gamescope_args;
    // Isolated sessions only, auto/on/off. A private /dev without the host's
    // input, USB, camera and sound devices; and no /dev/snd. auto: when Hermes
    // can (capabilities), on: refuse to start without it.
    std::string isolate_devices;
    std::string isolate_sound;
    // Isolated sessions only, auto/on/off. Shut down a Steam client running
    // outside Hermes before the session starts; auto: when cmd runs steam.
    std::string stop_desktop_steam;
    int  scale_factor;
    std::chrono::seconds exit_timeout;
  };

  /**
   * Return whether policy explicitly requests a virtual display for this launch.
   *
   * This is intentionally narrower than the legacy execute() fallback that may
   * create a display merely because no active display is available. Losing a
   * monitor must not by itself change session ownership.
   */
  bool launch_requests_virtual_display(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    bool headless_mode
  );

  /** Who decided whether a launch uses a virtual display. */
  enum class virtual_display_source_e {
    headless,     ///< The host runs headless; there is nothing else to stream.
    app_forced,   ///< The app forces its setting on every client.
    client,       ///< The client chose (Hestia's session/prepare).
    default_rule  ///< No explicit choice: client request, per-client or app setting.
  };

  struct virtual_display_decision_t {
    bool use;
    virtual_display_source_e source;
  };

  /**
   * Decide whether a launch uses a virtual display.
   *
   * Headless mode always does. An app that forces its setting wins next, on
   * or off. Otherwise a client that stated a choice gets it. Without one, the
   * launch uses a virtual display if the client asked for one or the app's
   * setting is on, as before.
   */
  virtual_display_decision_t decide_virtual_display(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    bool headless_mode
  );

  /** A phrase for the log: "forced by the app", "the client's choice", ... */
  std::string_view describe(virtual_display_source_e source);

  /** Who decided a launch's resolution scale. */
  enum class scale_factor_source_e {
    app_forced,   ///< The app forces its scale on every client.
    client,       ///< The client sent a scale.
    app,          ///< The client sent none; the app's own scale.
    host_default  ///< Neither did; the host's default_scale_factor.
  };

  struct scale_factor_decision_t {
    int percent;
    scale_factor_source_e source;
  };

  /**
   * Decide a launch's resolution scale: an app that forces its scale wins,
   * then the client's, then the app's own when it is not 100, then the host
   * default.
   */
  scale_factor_decision_t decide_scale_factor(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    int host_default
  );

  std::string_view describe(scale_factor_source_e source);

  /**
   * Resolve a launch to the host session or an independent private session.
   *
   * An app's own isolation method always applies. An app on the default follows
   * global_method when a virtual display is requested, unless its layout places
   * that display on the host desktop. host-session apps always stay on the host.
   */
  session_route_e resolve_session_route(
    const ctx_t &app,
    bool isolated_sessions_enabled,
    bool virtual_display_requested,
    std::string_view global_method = "gamescope"
  );

  /** Rename session-type to isolation-method in a parsed apps.json. */
  void migration_v7(nlohmann::json &fileTree);

  class proc_t {
  public:
    KITTY_DEFAULT_CONSTR_MOVE_THROW(proc_t)

    std::string display_name;
    std::string initial_display;
    std::string mode_changed_display;
    bool initial_hdr = false;
    bool virtual_display = false;
    bool allow_client_commands = false;

    proc_t(
      boost::process::v1::environment &&env,
      std::vector<ctx_t> &&apps
    ):
        _env(std::move(env)),
        _apps(std::move(apps)) {
    }

    void launch_input_only();

    int execute(const ctx_t& _app, std::shared_ptr<rtsp_stream::launch_session_t> launch_session);

    /**
     * Allocate and activate one experimental Hermes-KMS output for a streaming
     * session. Used for additional clients after the app is already running.
     * @param apply_scale Whether to apply the current app/client scale policy.
     * @param session_app The app context, when different from the running one.
     * @param session_owner_uid When set, the uid a broker-created Hermes-KMS
     *        card for this display belongs to: the isolated session account
     *        whose compositor will run on it.
     * @return 0 on success, or an HTTP-compatible error code.
     */
    int prepare_session_virtual_display(
      std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
      bool apply_scale = true,
      const ctx_t *session_app = nullptr,
      std::optional<uid_t> session_owner_uid = std::nullopt,
    bool isolated_session = false
    );

    /**
     * Start an experimental compositor/app runtime bound to one independent
     * Hermes-KMS DRM card. This does not start another Hermes server.
     */
    int execute_isolated(
      const ctx_t &app,
      std::shared_ptr<rtsp_stream::launch_session_t> launch_session
    );

    /** Stop only the runtime owned by a streaming launch session. */
    void terminate_isolated(uint32_t launch_session_id);

    /** Apply the app's terminate-on-pause policy after a stream disconnects. */
    void disconnect_isolated(uint32_t launch_session_id);

    /** Stop the isolated runtime associated with a paired client. */
    void terminate_isolated_client(const std::string &client_uuid);

    /** True while this client owns or is launching an isolated runtime. */
    bool isolated_client_present(const std::string &client_uuid);

    /** Stop every experimental isolated runtime. */
    void terminate_all_isolated();

    /**
     * @brief One live isolated session, as the host needs to see it.
     *
     * A session outlives the stream that started it - that is what lets a
     * client reconnect to the desktop it left - so "who is streaming" is not
     * the same question as "what is running on this machine", and the second
     * one had no answer until now. Enough is reported here to tell one session
     * from another and to decide which to end: whose it is, what it is running,
     * where it is running, and whether it still is.
     */
    struct isolated_session_t {
      uint32_t launch_session_id {};
      std::string client_uuid;
      std::string client_name;
      std::string app_id;
      std::string app_name;
      std::string profile;  ///< "desktop" or "application".
      std::string compositor;
      std::string seat;
      std::string display;
      std::string account_user;  ///< Empty where the session runs as the Hermes user.
      uint32_t account_uid {};
      std::string unit;  ///< The systemd unit, where the session has one.
      std::string audio_sink;  ///< Empty where the session shares the host's audio.
      bool running {};  ///< False for one whose compositor has died but was not reaped.
      int64_t uptime_seconds {};
    };

    /** Every isolated session this server currently holds. */
    std::vector<isolated_session_t> list_isolated();

    /** Return the app exposed to a particular client in isolated mode. */
    int running_for_client(const std::string &client_uuid);
    std::string running_app_uuid_for_client(const std::string &client_uuid);

    /** True while either the legacy global app or an isolated runtime lives. */
    bool any_running();

    /** Copy the environment belonging to an isolated runtime, or the base env. */
    boost::process::v1::environment get_session_env(uint32_t launch_session_id);

    /**
     * @brief The sink an isolated session plays into, or empty for one that
     *        shares the host's.
     */
    std::string isolated_audio_sink(uint32_t launch_session_id);

    /** The audio server an isolated session's sink lives in, or empty for the host's. */
    std::string isolated_audio_server(uint32_t launch_session_id);

    /** The source playing the client's microphone to an isolated session, or empty. */
    std::string isolated_mic_source(uint32_t launch_session_id);

    /**
     * @brief Whether an isolated session runs under a helper account of its
     *        own, whose audio server the host's cannot reach.
     */
    bool isolated_session_has_account(uint32_t launch_session_id);

    /** Reattach launch metadata to a still-running client runtime. */
    bool prepare_isolated_resume(
      std::shared_ptr<rtsp_stream::launch_session_t> launch_session
    );

    /**
     * @return `_app_id` if a process is running, otherwise returns `0`
     */
    int running();

    ~proc_t();

    const std::vector<ctx_t> &get_apps() const;
    std::vector<ctx_t> &get_apps();
    std::string get_app_image(int app_id);
    std::string get_last_run_app_name();
    std::string get_running_app_uuid();
    boost::process::v1::environment get_env();
    void resume();
    void pause();
    void terminate(bool immediate = false, bool needs_refresh = true);

  private:
    int _app_id = 0;
    std::string _app_name;

    boost::process::v1::environment _env;

    std::shared_ptr<rtsp_stream::launch_session_t> _launch_session;
    std::shared_ptr<config::input_t> _saved_input_config;

    std::vector<ctx_t> _apps;
    ctx_t _app;
    std::chrono::steady_clock::time_point _app_launch_time;

    // If no command associated with _app_id, yet it's still running
    bool placebo {};
    /// What the frame limit replaced in _env: each variable and its value before, if it had one.
    std::vector<std::pair<std::string, std::optional<std::string>>> _frame_limit_restore;
    /// The app shut down the desktop's Steam to start its own; start it again when the app ends.
    bool _reopen_desktop_steam {};
    bool _desktop_steam_flatpak {};

    boost::process::v1::child _process;
    boost::process::v1::group _process_group;
    /// Transient scopes the current app's detached commands run in (Linux).
    std::vector<std::string> _detached_units;

    file_t _pipe;
    std::vector<cmd_t>::const_iterator _app_prep_it;
    std::vector<cmd_t>::const_iterator _app_prep_begin;
  };

  boost::filesystem::path
  find_working_directory(const std::string &cmd, const boost::process::v1::environment &env);

  /**
   * @brief Calculate a stable id based on name and image data
   * @return Tuple of id calculated without index (for use if no collision) and one with.
   */
  std::tuple<std::string, std::string> calculate_app_id(const std::string &app_name, std::string app_image_path, int index);

  std::string validate_app_image_path(std::string app_image_path);
  void refresh(const std::string &file_name, bool needs_terminate = true);
  void migrate_apps(nlohmann::json* fileTree_p, nlohmann::json* inputTree_p);
  /**
   * @brief Load the applications from apps.json.
   * @param file_name The apps file.
   * @param fallback_on_failure When the file can't be loaded, return the
   *        fallback Desktop and built-in entries (startup) instead of nothing
   *        (a reload, which keeps the current list).
   * @return The loaded applications, or `std::nullopt` when the file couldn't
   *         be loaded and no fallback was asked for.
   */
  std::optional<proc::proc_t> parse(const std::string &file_name, bool fallback_on_failure = true);

  /**
   * @brief Initialize proc functions
   * @return Unique pointer to `deinit_t` to manage cleanup
   */
  std::unique_ptr<platf::deinit_t> init();

  /**
   * @brief Initialize the virtual display driver.
   * This should be called early in startup to enable virtual display support.
   */
  void initVDisplayDriver();

  /**
   * @brief Terminates all child processes in a process group.
   * @param proc The child process itself.
   * @param group The group of all children in the process tree.
   * @param exit_timeout The timeout to wait for the process group to gracefully exit.
   */
  void terminate_process_group(boost::process::v1::child &proc, boost::process::v1::group &group, std::chrono::seconds exit_timeout);

  extern proc_t proc;

  extern int input_only_app_id;
  extern std::string input_only_app_id_str;
  extern int terminate_app_id;
  extern std::string terminate_app_id_str;
}  // namespace proc

#ifdef BOOST_PROCESS_VERSION
  #undef BOOST_PROCESS_VERSION
#endif
