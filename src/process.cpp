/**
 * @file src/process.cpp
 * @brief Definitions for the startup and shutdown of the apps started by a streaming Session.
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

#ifndef BOOST_PROCESS_VERSION
 #define BOOST_PROCESS_VERSION 1
#endif
// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

  #include <drm_fourcc.h>
  #include <fcntl.h>
  #include <poll.h>
  #include <signal.h>
  #include <spawn.h>
  #include <sys/wait.h>
  #include <unistd.h>
  #include <xf86drm.h>

    #include "platform/linux/bounded_command.h"
  #include "platform/linux/desktop_steam.h"
  #include "platform/linux/gamescope_session.h"
  #include "platform/linux/window_placement.h"
  // For the GBM allocation probe: picking the render node an isolated session
  // renders on is the same question the capture path answers, so it uses the
  // same answer rather than a second heuristic. Compiles to "yes" where Wayland
  // is not built, which leaves the search as it was.
  #include "platform/linux/wayland.h"

// lib includes
#include <boost/algorithm/string.hpp>
#include <boost/crc.hpp>
#include <boost/filesystem.hpp>
#include <boost/program_options/parsers.hpp>
#include <boost/process/v1/search_path.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <openssl/evp.h>
#include <openssl/sha.h>

// local includes
#include "config.h"
#include "crypto.h"
#include "display_device.h"
#include "file_handler.h"
#include "logging.h"
#include "platform/common.h"
#include "process.h"
#include "frame_limit_env.h"
#include "httpcommon.h"
#include "input_gamepad_state.h"
#include "system_tray.h"
#include "utility.h"
#include "audio.h"
#include "video.h"
#include "uuid.h"

  #include "platform/linux/session_audio.h"
  #include "platform/linux/session_broker.h"
  #include "platform/linux/process_group.h"
  #include "platform/linux/detached_scope.h"
  #include "platform/linux/session_devices.h"
  #include "platform/linux/session_bus.h"
  #include "platform/linux/wallet_bus.h"
  #include "platform/linux/virtual_display.h"
  #include <sys/stat.h>
  #include <unistd.h>

#define DEFAULT_APP_IMAGE_PATH HERMES_ASSETS_DIR "/box.png"

namespace proc {
  using namespace std::literals;
  namespace pt = boost::property_tree;

  proc_t proc;

  int input_only_app_id = -1;
  std::string input_only_app_id_str;
  int terminate_app_id = -1;
  std::string terminate_app_id_str;

  VDISPLAY::DRIVER_STATUS vDisplayDriverStatus = VDISPLAY::DRIVER_STATUS::UNKNOWN;

  static void finish_undo_command(
    boost::process::v1::child &child,
    boost::process::v1::group &group,
    std::chrono::seconds exit_timeout
  );

  virtual_display_decision_t decide_virtual_display(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    bool headless_mode
  ) {
    if (headless_mode) {
      return {true, virtual_display_source_e::headless};
    }
    if (app.force_virtual_display) {
      return {app.virtual_display, virtual_display_source_e::app_forced};
    }
    if (launch_session.client_virtual_display) {
      return {*launch_session.client_virtual_display, virtual_display_source_e::client};
    }
    return {launch_session.virtual_display || app.virtual_display, virtual_display_source_e::default_rule};
  }

  std::string_view describe(virtual_display_source_e source) {
    switch (source) {
      case virtual_display_source_e::headless:
        return "the host runs headless";
      case virtual_display_source_e::app_forced:
        return "forced by the app";
      case virtual_display_source_e::client:
        return "the client's choice";
      case virtual_display_source_e::default_rule:
        break;
    }
    return "the client's request or the app's default";
  }

  bool launch_requests_virtual_display(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    bool headless_mode
  ) {
    return decide_virtual_display(app, launch_session, headless_mode).use;
  }

  scale_factor_decision_t decide_scale_factor(
    const ctx_t &app,
    const rtsp_stream::launch_session_t &launch_session,
    int host_default
  ) {
    if (app.force_scale_factor) {
      return {app.scale_factor, scale_factor_source_e::app_forced};
    }
    if (launch_session.client_scale_factor) {
      return {*launch_session.client_scale_factor, scale_factor_source_e::client};
    }
    if (app.scale_factor != 100) {
      return {app.scale_factor, scale_factor_source_e::app};
    }
    return {host_default, scale_factor_source_e::host_default};
  }

  std::string_view describe(scale_factor_source_e source) {
    switch (source) {
      case scale_factor_source_e::app_forced:
        return "forced by the app";
      case scale_factor_source_e::client:
        return "the client's choice";
      case scale_factor_source_e::app:
        return "the app's setting (the client sent none)";
      case scale_factor_source_e::host_default:
        break;
    }
    return "the host default";
  }

  session_route_e resolve_session_route(
    const ctx_t &app,
    bool isolated_sessions_enabled,
    bool virtual_display_requested,
    std::string_view global_method
  ) {
    if (!isolated_sessions_enabled || app.host_session) {
      return session_route_e::shared;
    }

    if (app.isolation_method == "kwin_virtual") {
      return session_route_e::isolated_desktop;
    }

    if (app.isolation_method == "gamescope") {
      return session_route_e::isolated_application;
    }

    if (!virtual_display_requested) {
      return session_route_e::shared;
    }

    const auto &layout = app.virtual_display_layout;
    if (layout == "extend" || layout == "primary" || layout == "mirror" || layout == "exclusive") {
      return session_route_e::shared;
    }

    // Gamescope needs a command to run; without one, the only thing to show is a desktop.
    return global_method == "kwin_virtual" || app.cmd.empty() ?
             session_route_e::isolated_desktop :
             session_route_e::isolated_application;
  }

  namespace {
    VDISPLAY::virtual_display_layout_e linux_virtual_display_layout(const std::string &layout) {
      if (layout == "mirror") {
        return VDISPLAY::virtual_display_layout_e::mirror;
      }
      if (layout == "detached") {
        return VDISPLAY::virtual_display_layout_e::detached;
      }
      if (layout == "primary") {
        return VDISPLAY::virtual_display_layout_e::primary;
      }
      return VDISPLAY::virtual_display_layout_e::extend;
    }

    struct isolated_runtime_t {
      uint32_t launch_session_id {};
      std::string client_uuid;
      std::string client_name;
      ctx_t app;
      std::string profile;
      std::string runtime_id;
      std::string seat_id;
      std::string seatd_socket;
      std::string runtime_dir;
      // Where Hermes writes what the session only reads - a generated
      // compositor config, chiefly. It is the same directory as runtime_dir
      // until the session gets a uid of its own, at which point the two have to
      // part: runtime_dir becomes the session's, which Hermes cannot write, and
      // this stays Hermes', which the session cannot write.
      std::string assets_dir;
      std::optional<platf::session_broker::account_t> account;
      std::string unit;
      // A detached desktop runs as the user's own transient systemd unit.
      bool user_unit {false};
      std::string kwin_wayland_socket;
      std::string kwin_pipewire_socket;
      std::optional<bool> detached_drm_hdr;  ///< Set for a DRM desktop with a fixed EDID for this generation.
      std::string audio_sink;
      std::string mic_source;  ///< Empty where the client's microphone is not streamed.
      std::unique_ptr<platf::session_audio::server_t> audio_server;  ///< Where the session has its own.
      pid_t namespace_pid {};  ///< Holds the session's mount namespace, where it has a private /dev.
      std::unique_ptr<platf::session_devices::mirror_t> device_mirror;
      std::string isolated_seat_flag;  ///< Tells the ACL rule to leave the seat's host nodes alone.
      std::vector<int> held_x_displays;  ///< Locks keeping gamescope's Xwaylands adjacent.
      std::chrono::steady_clock::time_point started_at {std::chrono::steady_clock::now()};
      std::string wayland_display;
      std::string drm_device_path;
      std::string compositor_name;
      bool discover_socket {false};
      std::string display_name;
      uuid_util::uuid_t display_guid {};
      boost::process::v1::environment env;
      std::mutex process_mutex;  ///< Serializes child liveness probes with teardown.
      boost::process::v1::child process;
      boost::process::v1::group process_group;
      file_t pipe;
      size_t prep_completed {};
      std::atomic_bool stopping {false};
    };

    std::mutex isolated_runtimes_mutex;
    std::unordered_map<uint32_t, std::shared_ptr<isolated_runtime_t>> isolated_runtimes;
    std::unordered_map<std::string, std::shared_ptr<std::atomic_bool>>
      isolated_launching_clients;

    // NOTE: the isolated-session command below is handed to run_command(),
    // which passes the string straight to boost::process. That splits on
    // whitespace and never interprets shell syntax, so quoting an argument
    // only buries the quotes in argv. Every value interpolated there is a
    // generated identifier (a card basename, a seat id, a Wayland socket
    // name) or a path under XDG_RUNTIME_DIR, none of which carry whitespace.

    std::string host_runtime_dir() {
      if (const char *dir = std::getenv("XDG_RUNTIME_DIR"); dir && *dir) {
        return dir;
      }
      return {};
    }

    std::string x_lock_path(int display) {
      return "/tmp/.X" + std::to_string(display) + "-lock";
    }

    // Takes a display's lock as Xorg and wlroots do; a lock whose pid is gone is stale.
    bool take_x_display(int display) {
      const auto path = x_lock_path(display);
      for (int attempt = 0; attempt < 2; ++attempt) {
        if (const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0444); fd >= 0) {
          const auto pid = std::format("{:>10}\n", ::getpid());
          const bool written = ::write(fd, pid.data(), pid.size()) == static_cast<ssize_t>(pid.size());
          ::close(fd);
          if (!written) {
            ::unlink(path.c_str());
          }
          return written;
        }
        std::ifstream lock {path};
        long owner = 0;
        if (!(lock >> owner) || owner <= 0 || ::kill(static_cast<pid_t>(owner), 0) == 0 || errno != ESRCH) {
          return false;
        }
        ::unlink(path.c_str());
      }
      return false;
    }

    // Steam in gamescope's Steam mode sends games to its own DISPLAY plus one,
    // but wlroots gives each Xwayland the lowest free display. An X server in
    // between (desktop Xorg restarted on :1) puts the games on it. Hold every
    // free display below the first `count` adjacent free ones; returns those held.
    std::vector<int> hold_x_display_gaps(int count) {
      std::vector<int> taken;
      for (int display = 0; display <= 32; ++display) {
        if (!take_x_display(display)) {
          continue;
        }
        taken.push_back(display);
        if (taken.size() >= static_cast<size_t>(count) && taken[taken.size() - count] == display - count + 1) {
          for (int i = 0; i < count; ++i) {
            ::unlink(x_lock_path(taken.back()).c_str());
            taken.pop_back();
          }
          return taken;
        }
      }
      for (const int display : taken) {
        ::unlink(x_lock_path(display).c_str());
      }
      return {};
    }

    // Discord listens on discord-ipc-N in the host's runtime directory, which a
    // session's XDG_RUNTIME_DIR replaces; link them so Rich Presence still works.
    void link_host_discord_ipc(const std::string &runtime_dir) {
      const auto host_runtime = host_runtime_dir();
      if (host_runtime.empty()) {
        return;
      }
      for (int i = 0; i < 10; ++i) {
        const auto name = "discord-ipc-" + std::to_string(i);
        std::error_code ec;
        std::filesystem::create_symlink(std::filesystem::path {host_runtime} / name,
                                        std::filesystem::path {runtime_dir} / name, ec);
      }
    }

    /**
     * @brief The private /dev an app's session gets, or nullopt where an app
     *        that demands it (`on`) cannot have it.
     */
    std::optional<platf::session_devices::options_t> session_device_options(const ctx_t &app) {
      const platf::session_devices::options_t options {app.isolate_devices != "off", app.isolate_sound != "off"};
      if ((!options.devices && !options.sound) || platf::session_devices::available()) {
        return options;
      }
      if (app.isolate_devices == "on" || app.isolate_sound == "on") {
        BOOST_LOG(error) << "[IsolatedSession] " << app.name << " requires device isolation, but Hermes lacks "
                            "CAP_SYS_ADMIN and CAP_MKNOD (setcap cap_sys_admin,cap_mknod,cap_sys_chroot+p).";
        return std::nullopt;
      }
      BOOST_LOG(warning) << "[IsolatedSession] Hermes lacks CAP_SYS_ADMIN and CAP_MKNOD; "
                         << app.name << " sees the host's devices.";
      return platf::session_devices::options_t {};
    }

    bool runs_steam(const ctx_t &app) {
      // The same test Steam mode's auto uses, so the two never disagree.
      return platf::gamescope::steam_mode_for("auto", app.cmd);
    }

    /**
     * @brief Whether an app run in an isolated session starts Steam.
     *
     * Its command or any detached command counts: games added from the
     * library and the Big Picture app start Steam as a detached
     * `setsid steam steam://…`. Inside an isolated session that request
     * would go to the desktop's Steam, and the game with it.
     */
    bool session_runs_steam(const ctx_t &app) {
      const auto starts_steam = [](const std::string &command) {
        try {
          return platf::window_placement::launches_steam(boost::program_options::split_unix(command));
        } catch (const std::exception &) {
          return false;
        }
      };
      return runs_steam(app) || starts_steam(app.cmd) || std::ranges::any_of(app.detached, starts_steam);
    }

    std::string read_proc_line(pid_t pid, const char *file) {
      std::ifstream stream {"/proc/" + std::to_string(pid) + "/" + file};
      std::string line;
      std::getline(stream, line);
      return line;
    }

    std::optional<platf::desktop_steam::client_t> find_desktop_steam() {
      const char *home = std::getenv("HOME");
      return platf::desktop_steam::find("/proc", ::getuid(), std::string {home ? home : ""} + "/.steam/steam.pid", read_proc_line(getpid(), "cgroup"));
    }

    /**
     * @brief Shut down a Steam client running outside Hermes' sessions.
     *
     * Steam is one instance per user and hands a second launch to the running
     * one. SIGTERM shuts it down cleanly (logs off, saves its config) in a few
     * seconds even when its window is unmapped; `steam -shutdown` would start
     * Steam's updater if no client were left by then.
     *
     * @return The Steam that was running and has been stopped, if any.
     */
    std::optional<platf::desktop_steam::client_t> stop_desktop_steam(std::string_view tag = "[IsolatedSession]") {
      const auto client = find_desktop_steam();
      if (!client) {
        return std::nullopt;
      }
      const pid_t pid = client->pid;

      BOOST_LOG(info) << tag << " Shutting down the desktop's " << (client->flatpak ? "Flatpak " : "") << "Steam (pid " << pid << ") first.";
      ::kill(pid, SIGTERM);
      const auto deadline = std::chrono::steady_clock::now() + 30s;
      while (std::filesystem::exists("/proc/" + std::to_string(pid)) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(100ms);
      }
      if (!std::filesystem::exists("/proc/" + std::to_string(pid))) {
        BOOST_LOG(info) << tag << " The desktop's Steam has exited.";
        return client;
      }

      // Not graceful: no log-off, unsaved config and cloud sync are lost.
      BOOST_LOG(warning) << tag << " The desktop's Steam ignored SIGTERM for 30 s; killing it.";
      std::vector<pid_t> tree {pid};
      std::error_code ec;
      for (bool grew = true; grew;) {
        grew = false;
        for (const auto &entry : std::filesystem::directory_iterator {"/proc", ec}) {
          const auto name = entry.path().filename().string();
          if (!std::isdigit(static_cast<unsigned char>(name[0]))) {
            continue;
          }
          const pid_t child = std::stoi(name);
          const auto stat = read_proc_line(child, "stat");
          const auto end = stat.rfind(')');
          pid_t parent = 0;
          if (end != std::string::npos && std::sscanf(stat.c_str() + end + 1, " %*c %d", &parent) == 1 &&
              std::ranges::contains(tree, parent) && !std::ranges::contains(tree, child)) {
            tree.push_back(child);
            grew = true;
          }
        }
      }
      for (const auto member : tree) {
        ::kill(member, SIGKILL);
      }
      return client;
    }

    std::string isolated_runtime_root() {
      if (const char *xdg_runtime_dir = std::getenv("XDG_RUNTIME_DIR");
          xdg_runtime_dir && *xdg_runtime_dir) {
        return (std::filesystem::path {xdg_runtime_dir} / "hermes" / "sessions").string();
      }
      return (std::filesystem::path {"/tmp"} /
              ("hermes-" + std::to_string(static_cast<unsigned long>(::getuid()))) /
              "sessions").string();
    }

    std::string card_basename(const std::string &device_path) {
      return std::filesystem::path {device_path}.filename().string();
    }

    /**
     * @brief Split a launch command into an argument vector.
     *
     * On whitespace and nothing else, which is what run_command() has always
     * done with the same string - boost::process never interpreted shell syntax
     * here, so this changes where the split happens, not what it produces. The
     * note above this block is what makes it safe: every value interpolated
     * into these commands is a generated identifier or a path under a directory
     * Hermes named, and none of them carry whitespace.
     */
    std::vector<std::string> split_command(const std::string &command) {
      std::vector<std::string> arguments;
      std::istringstream stream {command};
      std::string word;
      while (stream >> word) {
        arguments.emplace_back(word);
      }
      return arguments;
    }

    /**
     * How to start one compositor on a session's private seat.
     *
     * Nothing around the launch is compositor-specific: the readiness wait polls
     * the Hermes-KMS driver rather than the compositor, and one that names its
     * own Wayland socket is found with discover_wayland_socket(). So the only
     * thing that differs between compositors is the command line - which is
     * what this describes, and why a new one needs no code.
     *
     * Note the readiness wait is weaker than its name suggests: the driver
     * reports the configured mode as soon as the output exists, so it clears on
     * the first poll, before any frame is drawn. What actually catches a
     * compositor that cannot start is the process-exited check beside it, and
     * only while the wait is still running.
     */
    struct compositor_profile_t {
      std::string name;
      std::string required_binary;
      std::string command;
      std::vector<std::pair<std::string, std::string>> env;
      // Some compositors take settings only through a config file. The
      // template is read from beside the profile and written, expanded, into
      // the session's own runtime directory.
      std::string config_template;
      std::string config_target;
      std::filesystem::path profile_dir;
      // Compositors that take a socket name are told one; the rest pick their
      // own and are discovered afterwards.
      bool discover_socket = false;
    };

    /**
     * Profile lookup order: the user's own directory wins, so a shipped
     * profile can be overridden without editing a root-owned file.
     */
    std::vector<std::filesystem::path> compositor_profile_paths(const std::string &name) {
      const auto file = name + ".conf";
      return {
        std::filesystem::path {platf::appdata()} / "session-compositors" / file,
        std::filesystem::path {HERMES_ASSETS_DIR} / "session-compositors" / file,
      };
    }

    std::vector<std::pair<std::string, std::string>> parse_profile_env(const std::string &value) {
      std::vector<std::pair<std::string, std::string>> env;
      std::stringstream stream {value};
      std::string entry;
      while (std::getline(stream, entry, ',')) {
        const auto begin = entry.find_first_not_of(" \t");
        if (begin == std::string::npos) {
          continue;
        }
        const auto end = entry.find_last_not_of(" \t");
        entry = entry.substr(begin, end - begin + 1);
        const auto split = entry.find('=');
        if (split == std::string::npos || split == 0) {
          continue;
        }
        env.emplace_back(entry.substr(0, split), entry.substr(split + 1));
      }
      return env;
    }

    std::optional<compositor_profile_t> read_compositor_profile(
      const std::filesystem::path &path,
      const std::string &name
    ) {
      {
        const auto vars = config::parse_config(file_handler::read_file(path.string().c_str()));
        const auto value = [&vars](const std::string &key) -> std::string {
          const auto it = vars.find(key);
          return it == vars.end() ? std::string {} : it->second;
        };

        compositor_profile_t profile;
        profile.name = name;
        profile.command = value("command");
        if (profile.command.empty()) {
          BOOST_LOG(error) << "[IsolatedSession] Session compositor profile " << path
                           << " has no command.";
          return std::nullopt;
        }
        profile.required_binary = value("requires");
        profile.discover_socket = value("socket") == "discovered";
        profile.env = parse_profile_env(value("env"));
        profile.config_template = value("config-template");
        profile.config_target = value("config-target");
        profile.profile_dir = path.parent_path();
        if (profile.config_template.empty() != profile.config_target.empty()) {
          BOOST_LOG(error) << "[IsolatedSession] Session compositor profile " << path
                           << " sets only one of config-template and config-target.";
          return std::nullopt;
        }

        BOOST_LOG(debug) << "[IsolatedSession] Loaded session compositor profile " << path;
        return profile;
      }
    }

    std::optional<compositor_profile_t> load_compositor_profile(const std::string &name) {
      if (name.empty() || name.find('/') != std::string::npos || name == "..") {
        BOOST_LOG(error) << "[IsolatedSession] Invalid session compositor name: " << name;
        return std::nullopt;
      }

      for (const auto &path : compositor_profile_paths(name)) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
          continue;
        }
        return read_compositor_profile(path, name);
      }

      BOOST_LOG(error) << "[IsolatedSession] No session compositor profile named \"" << name
                       << "\" under " << (std::filesystem::path {platf::appdata()} / "session-compositors")
                       << " or " << (std::filesystem::path {HERMES_ASSETS_DIR} / "session-compositors")
                       << '.';
      return std::nullopt;
    }

    /**
     * Expand {placeholders} in a profile string.
     *
     * Values are substituted verbatim: run_command() splits the result on
     * whitespace without any shell involved, so quoting one would only bury the
     * quotes in argv. Every value here is a generated identifier or a path
     * under XDG_RUNTIME_DIR.
     */
    std::string expand_profile_template(
      std::string text,
      const std::vector<std::pair<std::string, std::string>> &values
    ) {
      for (const auto &[key, value] : values) {
        const std::string token = "{" + key + "}";
        for (auto pos = text.find(token); pos != std::string::npos; pos = text.find(token, pos + value.size())) {
          text.replace(pos, token.size(), value);
        }
      }
      return text;
    }

    /**
     * The render node of a real GPU, for compositors that can render on one
     * device and scan out on another. The Hermes-KMS card is display-only: a
     * compositor that renders on it falls back to software, and one that
     * cannot fall back does not start at all.
     */
    /**
     * @brief The render node an isolated session's compositor should draw with.
     *
     * "The first node that is not ours" is the same heuristic that put the
     * capture path on a GPU the compositor never rendered on, and it fails the
     * same way here: node numbers follow module load order, so on a hybrid
     * machine the first one is as likely as not a card whose driver Mesa cannot
     * load. Opening it succeeds either way - Mesa falls back to kms_swrast
     * without complaint - and only the first allocation fails, by which point
     * the compositor is up and the session is black.
     *
     * So a candidate has to survive allocating a buffer before it is believed,
     * and adapter_name is honoured first, because a machine where the search
     * still guesses wrong needs somewhere to say so.
     */
    std::string real_render_node_path() {
      const auto usable = [](const std::string &path) {
        return wl::render_node_can_allocate(path.c_str());
      };

      if (!config::video.adapter_name.empty()) {
        const auto &node = config::video.adapter_name;
        if (usable(node)) {
          return node;
        }
        BOOST_LOG(warning) << "[IsolatedSession] adapter_name " << node
                           << " cannot allocate buffers; searching the other render nodes.";
      }

      std::error_code ec;
      std::filesystem::directory_iterator dir {"/dev/dri", ec};
      if (ec) {
        return {};
      }
      std::vector<std::string> nodes;
      for (const auto &entry : dir) {
        const auto name = entry.path().filename().string();
        if (!name.starts_with("renderD")) {
          continue;
        }
        const int fd = ::open(entry.path().c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
          continue;
        }
        drmVersionPtr version = drmGetVersion(fd);
        const bool candidate = version && version->name &&
                               std::string_view {version->name} != "hermes-kms";
        if (version) {
          drmFreeVersion(version);
        }
        ::close(fd);
        if (candidate) {
          nodes.emplace_back(entry.path().string());
        }
      }
      std::sort(nodes.begin(), nodes.end());

      for (const auto &node : nodes) {
        if (usable(node)) {
          return node;
        }
      }

      // Nothing proved itself. The first candidate is still a better answer
      // than none - it is what this returned before there was a probe, and a
      // session that fails loudly on it beats one that never starts - but say
      // so, because this is the shape the black-screen failure takes.
      if (!nodes.empty()) {
        BOOST_LOG(warning) << "[IsolatedSession] No render node could allocate a buffer; "
                           << "falling back to " << nodes.front()
                           << ". Set adapter_name if the session renders nothing.";
        return nodes.front();
      }
      return {};
    }

    std::string discover_wayland_socket(const std::string &runtime_dir) {
      std::error_code ec;
      std::vector<std::string> candidates;
      for (std::filesystem::directory_iterator it {runtime_dir, ec}, end;
           !ec && it != end;
           it.increment(ec)) {
        const auto name = it->path().filename().string();
        if ((name.starts_with("gamescope-") || name.starts_with("wayland-")) &&
            std::filesystem::is_socket(it->symlink_status(ec))) {
          candidates.emplace_back(name);
        }
      }
      std::sort(candidates.begin(), candidates.end());
      return candidates.empty() ? std::string {} : candidates.front();
    }

    /**
     * @brief What `gamescope --help` prints, or nothing if it could not be run.
     *
     * Gamescope writes its usage to stderr and exits 0, so both streams are
     * captured. It runs without a shell and against a deadline: a build that
     * hangs here must not hang a launch with it.
     */
    std::optional<std::string> gamescope_help_text(const std::string &binary) {
      int pipe_fds[2];
      if (::pipe2(pipe_fds, O_CLOEXEC) != 0) {
        return std::nullopt;
      }

      posix_spawn_file_actions_t actions;
      ::posix_spawn_file_actions_init(&actions);
      ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
      ::posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
      ::posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
      std::string help_option {"--help"};
      std::string program {binary};
      char *argv[] {program.data(), help_option.data(), nullptr};
      pid_t pid = -1;
      const int spawn_error = ::posix_spawn(&pid, program.c_str(), &actions, nullptr, argv, environ);
      ::posix_spawn_file_actions_destroy(&actions);
      ::close(pipe_fds[1]);
      if (spawn_error != 0) {
        ::close(pipe_fds[0]);
        BOOST_LOG(warning) << "[IsolatedSession] Could not run " << binary << " --help: "
                           << std::strerror(spawn_error);
        return std::nullopt;
      }

      // Usage text is a few kilobytes; anything far past that is not it.
      constexpr std::size_t output_limit = 1 << 20;
      const auto deadline = std::chrono::steady_clock::now() + 3s;
      std::string output;
      bool complete = false;
      for (;;) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
          deadline - std::chrono::steady_clock::now()
        );
        if (remaining <= 0ms) {
          break;
        }
        pollfd pending {pipe_fds[0], POLLIN, 0};
        const int ready = ::poll(&pending, 1, static_cast<int>(remaining.count()));
        if (ready < 0 && errno == EINTR) {
          continue;
        }
        if (ready <= 0) {
          break;
        }
        char buffer[4096];
        const auto read_size = ::read(pipe_fds[0], buffer, sizeof(buffer));
        if (read_size < 0 && errno == EINTR) {
          continue;
        }
        if (read_size <= 0) {
          complete = read_size == 0;
          break;
        }
        output.append(buffer, static_cast<std::size_t>(read_size));
        if (output.size() > output_limit) {
          break;
        }
      }
      ::close(pipe_fds[0]);
      if (!complete) {
        ::kill(pid, SIGKILL);
      }
      int status = 0;
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      if (!complete) {
        BOOST_LOG(warning) << "[IsolatedSession] " << binary << " --help did not finish in time.";
        return std::nullopt;
      }
      return output;
    }

    /**
     * @brief The scanout option this Gamescope build accepts, if any.
     *
     * Asked once per binary and remembered until the file changes, so an
     * update to Gamescope is noticed without restarting Hermes.
     */
    std::optional<platf::gamescope::drm_selector_e> gamescope_drm_selector(const std::string &binary) {
      static std::mutex probe_mutex;
      static std::string probed_binary;
      static std::filesystem::file_time_type probed_mtime {};
      static std::optional<platf::gamescope::drm_selector_e> probed_selector;

      std::error_code mtime_ec;
      const auto mtime = std::filesystem::last_write_time(binary, mtime_ec);

      std::lock_guard<std::mutex> lock(probe_mutex);
      if (!mtime_ec && binary == probed_binary && mtime == probed_mtime) {
        return probed_selector;
      }

      const auto help = gamescope_help_text(binary);
      if (!help) {
        // Not remembered: a probe that could not run says nothing about the
        // build, and the next launch should ask again.
        return std::nullopt;
      }
      const auto selector = platf::gamescope::drm_selector_from_help(*help);
      if (!mtime_ec) {
        probed_binary = binary;
        probed_mtime = mtime;
        probed_selector = selector;
      }
      return selector;
    }

    /**
     * @brief Where the Gamescope an application session runs lives.
     *
     * Hermes' own build (Open-Pantheon/hermescope, branch hermes) installs into a
     * prefix of its own instead of over the system's Gamescope, which a
     * Steam Deck-style session or a desktop user may depend on. It is looked
     * for there first; HERMES_GAMESCOPE names a binary outright; otherwise
     * whichever gamescope PATH finds is used and the probe below decides
     * whether it can do the job.
     */
    struct gamescope_install_t {
      std::string binary;
      std::string prefix;  ///< Empty for a Gamescope found on PATH.
    };

    gamescope_install_t find_gamescope() {
      const auto prefix_of = [](const std::filesystem::path &binary) {
        const auto dir = binary.parent_path();
        return dir.filename() == "bin" ? dir.parent_path().string() : std::string {};
      };
      const auto usable = [](const std::string &path) {
        return !path.empty() &&
               std::ranges::none_of(path, [](unsigned char ch) { return std::isspace(ch) != 0; }) &&
               ::access(path.c_str(), X_OK) == 0;
      };

      if (const char *forced = std::getenv("HERMES_GAMESCOPE"); forced && *forced) {
        if (usable(forced)) {
          return {forced, prefix_of(forced)};
        }
        BOOST_LOG(warning) << "[IsolatedSession] Ignoring HERMES_GAMESCOPE=" << forced
                           << ": not an executable path without spaces.";
      }
      for (const auto *prefix : {"/usr/lib/hermes-gamescope", "/opt/hermes-gamescope"}) {
        const auto binary = (std::filesystem::path {prefix} / "bin" / "gamescope").string();
        if (usable(binary)) {
          return {binary, prefix};
        }
      }
      const auto found = boost::process::v1::search_path("gamescope").string();
      return {usable(found) ? found : std::string {}, {}};
    }

    /**
     * @brief Start one command inside a session, wherever that session lives.
     *
     * Both halves used to be the same call, because everything ran as Hermes
     * and everything was a child. A session with an account of its own is
     * neither, so what runs inside it goes through the broker as a unit bound
     * to the session's - which is also what makes it die with the session, the
     * job the process group used to do.
     */
    bool launch_into_session(
      const std::shared_ptr<isolated_runtime_t> &runtime,
      const ctx_t &app,
      const std::string &command,
      const std::string &scope,
      std::error_code &ec
    ) {
      if (runtime->account) {
        const auto arguments = split_command(command);
        if (arguments.empty()) {
          return false;
        }
        std::vector<std::string> environment;
        for (const auto &entry : runtime->env) {
          environment.emplace_back(entry.get_name() + "=" + entry.to_string());
        }
        return platf::session_broker::start(
                 runtime->client_uuid,
                 arguments,
                 environment,
                 scope
               )
          .has_value();
      }

      auto working_dir = app.working_dir.empty() ?
                           find_working_directory(command, runtime->env) :
                           boost::filesystem::path {app.working_dir};
      const auto join = runtime->namespace_pid ? platf::session_devices::plan_t::join(runtime->namespace_pid) : nullptr;
      auto child = platf::session_devices::run_command(
        join.get(),
        command,
        working_dir,
        runtime->env,
        runtime->pipe.get(),
        ec,
        &runtime->process_group
      );
      if (ec) {
        return false;
      }
      child.detach();
      return true;
    }

    std::string choose_isolated_profile(const ctx_t &app) {
      const auto route = resolve_session_route(app, true, true, config::video.isolation_method);
      return route == session_route_e::isolated_desktop ? "desktop" : "application";
    }

    /**
     * @brief Drop every pointer back at the host's own session.
     *
     * The session's environment starts as a copy of the Hermes process's, which
     * is the desktop's, and a copy carries the addresses of everything that
     * desktop owns. The session bus is the one that bites: an application that
     * registers as a unique instance finds the host's copy of itself already on
     * that bus and hands the window to it, which is why a terminal opened in an
     * isolated session appears on the host while a browser opens in the
     * session. The same address is also how the session would reach the host's
     * clipboard, notifications and wallet.
     *
     * The audio and identity variables go for the same reason. What replaces
     * them is not set here: a session with a uid of its own gets a runtime
     * directory, a user manager and so a bus of its own from systemd, and HOME,
     * USER, LOGNAME and SHELL from its passwd entry.
     */
    void erase_host_session_environment(boost::process::v1::environment &env) {
      for (const auto *name : {
             // The host's session bus, and the two variables that would let a
             // client find it again after the first is gone.
             "DBUS_SESSION_BUS_ADDRESS", "DBUS_SESSION_BUS_PID",
             "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE",
             // The host's audio server.
             "PULSE_SERVER", "PULSE_COOKIE", "PIPEWIRE_REMOTE",
             // Who the process is, and where its files are.
             "HOME", "USER", "LOGNAME", "SHELL", "XDG_RUNTIME_DIR",
             "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME",
             // Credentials the host user holds and the session has no claim to.
             "SSH_AUTH_SOCK", "GPG_AGENT_INFO", "XAUTHORITY",
             // Leftovers that make a desktop believe it is already inside one.
             "XDG_SESSION_ID", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION",
             "KDE_FULL_SESSION", "KDE_SESSION_UID", "KDE_SESSION_VERSION",
             "GNOME_DESKTOP_SESSION_ID",
           }) {
        env.erase(name);
      }
    }

    void erase_host_graphical_session_environment(boost::process::v1::environment &env) {
      for (const auto *name : {
             "DBUS_SESSION_BUS_ADDRESS",
             "DBUS_SESSION_BUS_PID",
             "DBUS_STARTER_ADDRESS",
             "DBUS_STARTER_BUS_TYPE",
             "WAYLAND_DISPLAY",
             "WAYLAND_SOCKET",
             "_WAYLAND_DISPLAY",
             "DISPLAY",
             "XAUTHORITY",
             "XDG_SESSION_ID",
             "XDG_SESSION_DESKTOP",
             "DESKTOP_SESSION",
             "KDE_FULL_SESSION",
             "KDE_SESSION_UID",
             "KDE_SESSION_VERSION",
             "GNOME_DESKTOP_SESSION_ID",
           }) {
        env.erase(name);
      }
    }

    void populate_session_environment(
      boost::process::v1::environment &env,
      const ctx_t &app,
      const rtsp_stream::launch_session_t &session,
      const isolated_runtime_t &runtime
    ) {
      const auto render_width = session.width ? session.width : 1920;
      const auto render_height = session.height ? session.height : 1080;
      const auto fps_millihz = session.fps ? session.fps : 60000;
      char fps_buffer[16] {};
      std::snprintf(fps_buffer, sizeof(fps_buffer), "%.3f", static_cast<double>(fps_millihz) / 1000.0);

      if (runtime.account) {
        // The broker sets XDG_RUNTIME_DIR to the one systemd made for that uid,
        // and setting it here would only be a chance to disagree with it.
        erase_host_session_environment(env);
      } else {
        erase_host_graphical_session_environment(env);
        env["XDG_RUNTIME_DIR"] = runtime.runtime_dir;
        // That is also how a PulseAudio or PipeWire client finds its server.
        // The session's own lives there; named explicitly all the same, so
        // nothing (an X11 root window property, client.conf) overrides it.
        // Without one, the session would fail to connect to audio at all, so
        // it is pointed at the host's server and plays into its session sink.
        if (runtime.audio_server) {
          env["PULSE_SERVER"] = runtime.audio_server->pulse_server();
          env["PIPEWIRE_REMOTE"] = runtime.audio_server->pipewire_remote();
          env["PIPEWIRE_RUNTIME_DIR"] = runtime.runtime_dir;
          env["PULSE_SINK"] = runtime.audio_sink;
          if (runtime.mic_source.empty()) {
            env.erase("PULSE_SOURCE");
          } else {
            env["PULSE_SOURCE"] = runtime.mic_source;
          }
        } else if (const auto host_runtime = host_runtime_dir(); !host_runtime.empty()) {
          env["PULSE_SERVER"] = "unix:" + host_runtime + "/pulse/native";
          env["PIPEWIRE_REMOTE"] = host_runtime + "/pipewire-0";
        }
      }

      // Everything this session plays goes to the sink made for it, so it
      // reaches the client it belongs to and nobody else's stream. Without this
      // the session would play to whichever sink the machine currently defaults
      // to, which is the host's - audible on the host's speakers and captured
      // by whichever stream moved that default.
      if (!runtime.audio_sink.empty() && !runtime.audio_server) {
        env["PULSE_SINK"] = runtime.audio_sink;
      }
      env["XDG_SESSION_TYPE"] = "wayland";
      env["XDG_SESSION_CLASS"] = "user";
      env["XDG_SEAT"] = runtime.seat_id;
      env["WAYLAND_DISPLAY"] = runtime.wayland_display;
      env["DISPLAY"] = "";
      env["LIBSEAT_BACKEND"] = "seatd";
      env["SEATD_SOCK"] = runtime.seatd_socket;
      env["WLR_DRM_DEVICES"] = runtime.drm_device_path;
      // The seat's input devices appear once the client streams.
      env["WLR_LIBINPUT_NO_DEVICES"] = "1";

      env["SUNSHINE_APP_ID"] = app.id;
      env["SUNSHINE_APP_NAME"] = app.name;
      env["SUNSHINE_CLIENT_WIDTH"] = std::to_string(render_width);
      env["SUNSHINE_CLIENT_HEIGHT"] = std::to_string(render_height);
      env["SUNSHINE_CLIENT_FPS"] = config::sunshine.envvar_compatibility_mode ?
                                     std::to_string(std::lround(static_cast<double>(fps_millihz) / 1000.0)) :
                                     fps_buffer;
      env["SUNSHINE_CLIENT_HDR"] = session.enable_hdr ? "true" : "false";

      env["APOLLO_APP_ID"] = app.id;
      env["APOLLO_APP_NAME"] = app.name;
      env["APOLLO_APP_UUID"] = app.uuid;
      env["APOLLO_APP_STATUS"] = "STARTING";
      env["APOLLO_CLIENT_UUID"] = session.unique_id;
      env["APOLLO_CLIENT_NAME"] = session.device_name;
      env["APOLLO_CLIENT_WIDTH"] = std::to_string(render_width);
      env["APOLLO_CLIENT_HEIGHT"] = std::to_string(render_height);
      env["APOLLO_CLIENT_RENDER_WIDTH"] = std::to_string(render_width);
      env["APOLLO_CLIENT_RENDER_HEIGHT"] = std::to_string(render_height);
      env["APOLLO_CLIENT_FPS"] = fps_buffer;

      env["HERMES_APP_ID"] = app.id;
      env["HERMES_APP_NAME"] = app.name;
      env["HERMES_APP_UUID"] = app.uuid;
      env["HERMES_APP_STATUS"] = "STARTING";
      env["HERMES_CLIENT_UUID"] = session.unique_id;
      env["HERMES_CLIENT_NAME"] = session.device_name;
      env["HERMES_CLIENT_WIDTH"] = std::to_string(render_width);
      env["HERMES_CLIENT_HEIGHT"] = std::to_string(render_height);
      env["HERMES_CLIENT_RENDER_WIDTH"] = std::to_string(render_width);
      env["HERMES_CLIENT_RENDER_HEIGHT"] = std::to_string(render_height);
      env["HERMES_CLIENT_FPS"] = fps_buffer;
      if (app.limit_fps) {
        const auto existing = env.find("MANGOHUD_CONFIG");
        for (const auto &[name, value] : frame_limit::environment(
               static_cast<int>(std::lround(static_cast<double>(fps_millihz) / 1000.0)),
               existing != env.end() ? existing->to_string() : std::string {})) {
          env[name] = value;
        }
      }
      env["HERMES_SESSION_ID"] = runtime.runtime_id;
      env["HERMES_SESSION_SEAT"] = runtime.seat_id;
      env["HERMES_SEATD_SOCKET"] = runtime.seatd_socket;
      env["HERMES_SESSION_PROFILE"] = runtime.profile;
      env["HERMES_DRM_DEVICE"] = runtime.drm_device_path;
      env["HERMES_WAYLAND_DISPLAY"] = runtime.wayland_display;

      if (!session.enable_hdr) {
        env["DXVK_HDR"] = "0";
        env["PROTON_ENABLE_HDR"] = "0";
      }
    }

    /**
     * Run a program by absolute path, without a shell, and wait at most
     * `timeout` for it. Its output goes to Hermes' own, which is the journal.
     */
    int run_program(const std::vector<std::string> &arguments, std::chrono::seconds timeout) {
      if (arguments.empty() || !arguments.front().starts_with('/')) {
        return -1;
      }
      std::vector<char *> argv;
      for (const auto &argument : arguments) {
        argv.push_back(const_cast<char *>(argument.c_str()));
      }
      argv.push_back(nullptr);
      const pid_t pid = ::fork();
      if (pid < 0) {
        return -1;
      }
      if (pid == 0) {
        ::execv(argv.front(), argv.data());
        ::_exit(127);
      }
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      int status = 0;
      for (;;) {
        const pid_t waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
          return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        if (waited < 0 && errno != EINTR) {
          return -1;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
          ::kill(pid, SIGKILL);
          ::waitpid(pid, &status, 0);
          BOOST_LOG(error) << "[IsolatedSession] " << arguments.front() << " timed out.";
          return -1;
        }
        std::this_thread::sleep_for(20ms);
      }
    }

    std::string find_program(const std::string &name) {
      const auto path = boost::process::v1::search_path(name);
      return path.empty() ? std::string {} : boost::filesystem::absolute(path).string();
    }

    /**
     * @brief Start the desktop's Steam again, after an app that had to shut it down.
     *
     * Runs in the background: it first waits for the app's own Steam to exit,
     * because a Steam started while another is running hands itself to that
     * one. The new Steam is a unit of the user's service manager, not a child
     * of Hermes, so ending a later app leaves it alone. `-silent` brings it
     * back to the tray, as a Steam started at login runs.
     *
     * @param environment `NAME=value` pairs it needs to reach the desktop.
     * @param flatpak The desktop's Steam was the Flatpak.
     */
    void reopen_desktop_steam(std::vector<std::string> environment, bool flatpak) {
      const auto systemd_run = find_program("systemd-run");
      const char *launcher = flatpak ? "flatpak" : "steam";
      const auto steam = find_program(launcher);
      if (systemd_run.empty() || steam.empty()) {
        BOOST_LOG(warning) << "[Gamescope] Cannot start the desktop's Steam again: "
                           << (systemd_run.empty() ? "systemd-run" : launcher) << " is not in PATH.";
        return;
      }
      std::thread {[systemd_run, steam, flatpak, environment = std::move(environment)]() {
        const auto steam_running = []() {
          return find_desktop_steam().has_value();
        };
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (steam_running() && std::chrono::steady_clock::now() < deadline) {
          std::this_thread::sleep_for(250ms);
        }
        if (steam_running()) {
          BOOST_LOG(warning) << "[Gamescope] The app's Steam is still running after 30 s; "
                                "not starting the desktop's Steam again.";
          return;
        }

        const auto unit = "hermes-desktop-steam-" +
                          std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                           std::chrono::system_clock::now().time_since_epoch())
                                           .count());
        std::vector<std::string> arguments {systemd_run, "--user", "--quiet", "--collect", "--unit=" + unit};
        for (const auto &variable : environment) {
          arguments.push_back("--setenv=" + variable);
        }
        arguments.push_back("--");
        arguments.push_back(steam);
        if (flatpak) {
          arguments.insert(arguments.end(), {"run", std::string {platf::desktop_steam::flatpak_id}});
        }
        arguments.push_back("-silent");
        if (run_program(arguments, 30s) == 0) {
          BOOST_LOG(info) << "[Gamescope] Started the desktop's Steam again (" << unit << ").";
        } else {
          BOOST_LOG(warning) << "[Gamescope] Could not start the desktop's Steam again.";
        }
      }}.detach();
    }

    /**
     * The session tool ships beside the Hermes executable, so a build tree
     * runs its own copy rather than whichever one is installed.
     */
    std::string find_detached_session_tool() {
      std::error_code ec;
      const auto self = std::filesystem::canonical("/proc/self/exe", ec);
      if (!ec) {
        const auto sibling = self.parent_path() / "hermes-detached-session";
        if (::access(sibling.c_str(), X_OK) == 0) {
          return sibling.string();
        }
      }
      return find_program("hermes-detached-session");
    }

    std::string detached_unit_name(const std::string &runtime_id) {
      return "hermes-detached-" + runtime_id + ".scope";
    }

    /**
     * The unit Hermes itself runs in, so a detached desktop can stop when
     * Hermes does. Empty when Hermes is not a service.
     */
    std::string own_service_unit() {
      std::ifstream cgroup {"/proc/self/cgroup"};
      std::string line;
      while (std::getline(cgroup, line)) {
        const auto slash = line.rfind('/');
        if (slash == std::string::npos) {
          continue;
        }
        const auto unit = line.substr(slash + 1);
        if (unit.ends_with(".service") && !unit.starts_with("user@")) {
          return unit;
        }
      }
      return {};
    }

    bool stop_user_unit(const std::string &unit) {
      const auto systemctl = find_program("systemctl");
      // A collected scope can disappear before we get to stop it. systemctl
      // reports that as LSB status 4. A bus error does not establish cleanup.
      return !systemctl.empty() &&
             (run_program({systemctl, "--user", "--quiet", "stop", unit}, 30s) == 0 ||
              run_program({systemctl, "--user", "--quiet", "is-active", unit}, 5s) == 4);
    }

    /**
     * Stop Plasma's desktop services left running after their session ended.
     *
     * Plasma runs KWin as the user service plasma-kwin_wayland.service. When a
     * session ends without a normal logout (`loginctl terminate-session`, for
     * one), that service and the rest of plasma-workspace.target can keep
     * running with no session. That KWin still holds the GPU and Hermes-KMS
     * cards and answers on the user's Wayland socket, so a display created for
     * the login screen is configured through it and the login screen never
     * takes it. Call this only when logind has no graphical session for this
     * user and a greeter is in front on seat0: the KWin is then nobody's
     * desktop. Detached desktops run in units of their own and are not touched.
     */
    void stop_leftover_plasma_desktop() {
      const auto systemctl = find_program("systemctl");
      if (systemctl.empty() ||
          run_program({systemctl, "--user", "--quiet", "is-active", "plasma-kwin_wayland.service"}, 5s) != 0) {
        return;
      }
      BOOST_LOG(warning) << "[Session] Plasma's KWin is still running from a desktop session that has ended and "
                            "holds the displays the login screen needs; stopping plasma-workspace.target and "
                            "plasma-kwin_wayland.service.";
      if (run_program({systemctl, "--user", "--quiet", "stop", "plasma-workspace.target", "plasma-kwin_wayland.service"}, 30s) == 0) {
        BOOST_LOG(info) << "[Session] Stopped the leftover Plasma desktop; the login screen can take the display.";
      } else {
        BOOST_LOG(warning) << "[Session] Could not stop the leftover Plasma desktop. Run `systemctl --user stop "
                              "plasma-workspace.target plasma-kwin_wayland.service`, then start the stream again.";
      }
    }

    bool stop_detached_unit(isolated_runtime_t &runtime) {
      // Mode changes finish before this generation's compositor is stopped.
      std::lock_guard<std::mutex> lock(runtime.process_mutex);
      const bool stopped = runtime.unit.empty() || stop_user_unit(runtime.unit);
      if (runtime.process.valid()) {
        std::error_code wait_ec;
        if (runtime.process.running(wait_ec)) {
          runtime.process.terminate(wait_ec);
        }
        runtime.process.wait(wait_ec);
        runtime.process = boost::process::v1::child {};
      }
      return stopped;
    }

    void clear_isolated_devices(isolated_runtime_t &runtime) {
      runtime.device_mirror.reset();
      runtime.namespace_pid = 0;
      if (!runtime.isolated_seat_flag.empty()) {
        std::error_code flag_ec;
        std::filesystem::remove(runtime.isolated_seat_flag, flag_ec);
        runtime.isolated_seat_flag.clear();
      }
    }

    void set_detached_stream_endpoints(const isolated_runtime_t &runtime, rtsp_stream::launch_session_t &launch) {
      launch.kwin_input_socket = runtime.kwin_wayland_socket;
      launch.wayland_display = runtime.kwin_wayland_socket;
      launch.kwin_wayland_socket = runtime.detached_drm_hdr.has_value() ? "" : runtime.kwin_wayland_socket;
      launch.kwin_pipewire_socket = runtime.detached_drm_hdr.has_value() ? "" : runtime.kwin_pipewire_socket;
    }

    bool detached_scanout_ready(int capture_fd, int width, int height, bool hdr) {
      int actual_width, actual_height;
      if (!VDISPLAY::hermesKmsCaptureSize(capture_fd, actual_width, actual_height) ||
          actual_width != width || actual_height != height) {
        return false;
      }
      if (!hdr) {
        return true;
      }
      VDISPLAY::hermes_kms::color_t color;
      uint32_t fourcc;
      return VDISPLAY::hermesKmsCaptureColor(capture_fd, color, fourcc) && color.pq() &&
             (fourcc == DRM_FORMAT_XRGB2101010 || fourcc == DRM_FORMAT_ARGB2101010 ||
              fourcc == DRM_FORMAT_XBGR2101010 || fourcc == DRM_FORMAT_ABGR2101010);
    }

    bool wait_for_detached_scanout(int capture_fd, int width, int height, bool hdr, const std::atomic<bool> &cancelled) {
      const auto deadline = std::chrono::steady_clock::now() + 3s;
      while (!cancelled.load(std::memory_order_relaxed)) {
        if (detached_scanout_ready(capture_fd, width, height, hdr)) {
          return true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
          break;
        }
        std::this_thread::sleep_until(std::min(deadline, now + 50ms));
      }
      return false;
    }

    // Isolated launches probe encoders while another may be doing the same;
    // one at a time, since a probe resets the chosen encoder while it runs.
    std::mutex encoder_probe_mutex;

    std::string read_small_file(const std::filesystem::path &path) {
      std::ifstream file {path};
      std::string text {std::istreambuf_iterator<char> {file}, {}};
      while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
      }
      return text.size() > 512 ? text.substr(0, 512) : text;
    }

    /**
     * The KWin wrapper names its own socket, the first free one in the
     * session's runtime directory, and the session tool reports that name in
     * `ready` once Plasma is up. It removes `ready` the moment Plasma exits.
     */
    std::string detached_wayland_socket(const std::string &runtime_dir) {
      std::ifstream ready {std::filesystem::path {runtime_dir} / "ready"};
      std::string line;
      constexpr std::string_view key {"WAYLAND_DISPLAY="};
      while (std::getline(ready, line)) {
        if (!line.starts_with(key)) {
          continue;
        }
        const auto name = line.substr(key.size());
        if (name.empty() || name.find('/') != std::string::npos) {
          return {};
        }
        return (std::filesystem::path {runtime_dir} / name).string();
      }
      return {};
    }

    /**
     * @brief The client and app variables populate_session_environment()
     * sets, as NAME=value, for a command started inside a detached desktop.
     *
     * Only these: the desktop has its own display, audio and runtime
     * directory, and the rest of that environment describes an isolated
     * Gamescope session.
     */
    std::vector<std::string> detached_client_assignments(
      const ctx_t &app,
      const rtsp_stream::launch_session_t &session,
      const isolated_runtime_t &runtime
    ) {
      boost::process::v1::environment env;
      populate_session_environment(env, app, session, runtime);
      std::vector<std::string> assignments;
      for (const auto &entry : env) {
        const auto name = entry.get_name();
        for (const std::string_view prefix : {"HERMES_CLIENT_", "HERMES_APP_", "APOLLO_CLIENT_", "APOLLO_APP_", "SUNSHINE_CLIENT_", "SUNSHINE_APP_"}) {
          if (name.starts_with(prefix)) {
            assignments.push_back(name + '=' + entry.to_string());
            break;
          }
        }
      }
      return assignments;
    }

    /**
     * @brief Write the stand-ins a detached desktop puts ahead of the host's
     * programs, and return their directory, or nothing when they could not be
     * written.
     *
     * game-performance: CachyOS' wrapper runs the game under systemd-inhibit
     * and powerprofilesctl, which polkit allows only inside a login session.
     * The stand-in asks polkit first (pkcheck, no prompt) and runs the real
     * wrapper when both would be allowed, so a host that grants them keeps its
     * power profile; otherwise it starts the game without the wrapper and says
     * so on stderr, where Steam's log keeps it.
     */
    std::string write_detached_compat(const std::string &runtime_dir) {
      const auto directory = std::filesystem::path {runtime_dir} / "compat";
      std::error_code ec;
      std::filesystem::create_directories(directory, ec);
      const auto script = directory / "game-performance";
      {
        std::ofstream stream {script, std::ios::binary | std::ios::trunc};
        stream << R"(#!/bin/sh
# Hermes detached desktop stand-in for CachyOS game-performance.
here=$(dirname "$0")
real=$(PATH=$(printf '%s\n' "$PATH" | tr ':' '\n' | grep -vxF "$here" | paste -sd: -) command -v game-performance)
allowed() { pkcheck --action-id "$1" --process $$ >/dev/null 2>&1; }
if [ -n "$real" ] && allowed org.freedesktop.UPower.PowerProfiles.hold-profile &&
  { [ -n "$GAME_PERFORMANCE_SCREENSAVER_ON" ] ||
    { allowed org.freedesktop.login1.inhibit-block-sleep && allowed org.freedesktop.login1.inhibit-block-shutdown; }; }; then
  exec "$real" "$@"
fi
echo "hermes: game-performance needs a login session for its sleep block and power profile; starting the game without it" >&2
exec "$@"
)";
        if (!stream.flush()) {
          return {};
        }
      }
      std::filesystem::permissions(script, std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec | std::filesystem::perms::others_read | std::filesystem::perms::others_exec, ec);
      if (ec) {
        return {};
      }
      const auto result = directory.string();
      // run_command splits the desktop's command line on whitespace.
      return result.find_first_of(" \t\n\"'\\") == std::string::npos ? result : std::string {};
    }

    /**
     * @brief Write the bus configuration that keeps a detached desktop on the
     * host's wallet daemon, and return its path, or nothing when the desktop
     * should get a plain private bus.
     *
     * See wallet_bus.h: the desktop's bus would otherwise start a second,
     * locked wallet daemon on the host's wallet files.
     */
    std::string write_detached_wallet_bus(const std::string &runtime_dir, const std::string &session_tool) {
      const char *host_bus = std::getenv("DBUS_SESSION_BUS_ADDRESS");
      if (!host_bus || !*host_bus) {
        return {};
      }
      std::string base;
      for (const auto *candidate : {"/usr/share/dbus-1/session.conf", "/etc/dbus-1/session.conf"}) {
        if (std::error_code ec; std::filesystem::is_regular_file(candidate, ec)) {
          base = candidate;
          break;
        }
      }
      const auto directory = std::filesystem::path {runtime_dir} / "wallet-bus";
      const auto services = directory / "services";
      const auto config = platf::wallet_bus::bus_config(services.string(), base);
      if (base.empty() || !config) {
        BOOST_LOG(warning) << "[IsolatedSession] Detached desktops will start their own wallet daemon: no usable session bus configuration";
        return {};
      }
      std::error_code ec;
      std::filesystem::create_directories(services, ec);
      const auto write = [](const std::filesystem::path &path, const std::string &contents) {
        std::ofstream stream {path, std::ios::binary | std::ios::trunc};
        stream << contents;
        return static_cast<bool>(stream.flush());
      };
      for (const auto name : platf::wallet_bus::names) {
        const auto file = platf::wallet_bus::service_file(name, session_tool, host_bus);
        if (!file || !write(services / (std::string {name} + ".service"), *file)) {
          BOOST_LOG(warning) << "[IsolatedSession] Detached desktops will start their own wallet daemon: could not prepare " << name;
          return {};
        }
      }
      const auto path = directory / "session.conf";
      if (!write(path, *config)) {
        return {};
      }
      const auto result = path.string();
      // run_command splits the desktop's command line on whitespace.
      return result.find_first_of(" \t\n\"'\\") == std::string::npos ? result : std::string {};
    }

    /**
     * @brief Have a detached desktop start one command.
     *
     * Its session supervisor starts it, so it gets the desktop's environment,
     * private /dev and unit, which Hermes could only copy, and stops with the
     * desktop. The request is a file in the desktop's runtime directory: the
     * working directory and the arguments, each ended by a NUL.
     */
    bool start_in_detached_desktop(
      const isolated_runtime_t &runtime,
      const ctx_t &app,
      const std::string &command,
      const std::string &name,
      const std::vector<std::string> &assignments = {}
    ) {
      auto arguments = boost::program_options::split_unix(command);
      if (arguments.empty()) {
        return false;
      }
      // The desktop's environment is its own, so what Hermes tells a launched
      // command about the client goes in front of it, through env(1).
      if (!assignments.empty()) {
        arguments.insert(arguments.begin(), assignments.begin(), assignments.end());
        arguments.insert(arguments.begin(), "env");
      }
      std::string request = app.working_dir;
      request += '\0';
      for (const auto &argument : arguments) {
        request += argument;
        request += '\0';
      }

      const auto directory = std::filesystem::path {runtime.runtime_dir} / "launch";
      const auto path = directory / name;
      std::error_code ec;
      std::filesystem::create_directories(directory, ec);
      std::filesystem::remove(std::filesystem::path {path} += ".error", ec);
      {
        std::ofstream stream {std::filesystem::path {path} += ".tmp", std::ios::binary | std::ios::trunc};
        stream << request;
        if (!stream.flush()) {
          BOOST_LOG(error) << "[IsolatedSession] Could not ask detached desktop " << runtime.runtime_id << " to start [" << command << ']';
          return false;
        }
      }
      std::filesystem::rename(std::filesystem::path {path} += ".tmp", path, ec);
      if (ec) {
        BOOST_LOG(error) << "[IsolatedSession] Could not ask detached desktop " << runtime.runtime_id << " to start [" << command << "]: " << ec.message();
        return false;
      }

      BOOST_LOG(info) << "[IsolatedSession] Starting [" << command << "] in detached desktop " << runtime.runtime_id;
      const auto deadline = std::chrono::steady_clock::now() + 5s;
      while (std::filesystem::exists(path, ec) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(50ms);
      }
      if (std::filesystem::exists(path, ec)) {
        BOOST_LOG(warning) << "[IsolatedSession] Detached desktop " << runtime.runtime_id << " has not picked up [" << command << "] yet.";
        return false;
      }
      if (const auto reason = read_small_file(std::filesystem::path {path} += ".error"); !reason.empty()) {
        BOOST_LOG(error) << "[IsolatedSession] Detached desktop " << runtime.runtime_id << " could not start [" << command << "]: " << reason;
        return false;
      }
      return true;
    }

    /**
     * Alive means Plasma reported itself up and the compositor still answers
     * on its socket: a socket nobody is listening on means the unit is gone.
     */
    bool detached_desktop_alive(const isolated_runtime_t &runtime) {
      std::error_code ec;
      if (std::filesystem::exists(std::filesystem::path {runtime.runtime_dir} / "failure", ec)) {
        BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime.runtime_id << " reported a failure: "
                        << read_small_file(std::filesystem::path {runtime.runtime_dir} / "failure");
        return false;
      }
      const auto socket = detached_wayland_socket(runtime.runtime_dir);
      if (socket.empty()) {
        // Not ready yet while it starts; gone once its supervisor has exited.
        return false;
      }
      // Never a blocking connect: this runs under the runtime registry lock,
      // and a compositor that stopped accepting would hold that lock forever
      // once its backlog filled. A full backlog still means it is there. A
      // compositor busy for a moment is not gone, and a false answer here
      // ends the desktop and everything in it, so it gets a few tries.
      for (int attempt = 0; attempt < 5; ++attempt) {
        if (attempt) {
          std::this_thread::sleep_for(100ms);
        }
        if (VDISPLAY::displayServerReachable(socket, {}, {})) {
          if (attempt) {
            BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime.runtime_id << " answered after "
                            << attempt + 1 << " tries.";
          }
          return true;
        }
      }
      BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime.runtime_id << " does not answer on " << socket << ": "
                      << std::strerror(errno);
      return false;
    }

    bool isolated_runtime_running(const std::shared_ptr<isolated_runtime_t> &runtime) {
      if (!runtime || runtime->stopping.load()) {
        return false;
      }
      if (runtime->user_unit) {
        return detached_desktop_alive(*runtime);
      }
      // A session with an account of its own is a systemd unit rather than a
      // child of this process, so there is no handle here to ask and systemd is
      // the only thing that knows.
      if (!runtime->unit.empty()) {
        // A broker restart or slow account operation is not evidence that
        // this session exited. Tear down only after a confirmed inactive reply.
        const bool active = platf::session_broker::query_active(runtime->client_uuid).value_or(true);
        return active && !runtime->stopping.load();
      }
      std::lock_guard<std::mutex> lock(runtime->process_mutex);
      return !runtime->stopping.load() && runtime->process.valid() && runtime->process.running();
    }

    void stop_isolated_runtime(const std::shared_ptr<isolated_runtime_t> &runtime) {
      if (!runtime || runtime->stopping.exchange(true)) {
        return;
      }

      BOOST_LOG(info) << "[IsolatedSession] Stopping " << runtime->runtime_id
                      << " for client " << runtime->client_name;
      if (runtime->user_unit) {
        stop_detached_unit(*runtime);
      } else if (!runtime->unit.empty()) {
        // Stopping the unit takes the whole session with it: systemd kills the
        // cgroup, so a game that outlived its compositor goes too, which a
        // process group could only manage for children that stayed in it.
        platf::session_broker::stop(runtime->client_uuid);
        // Keep published identity fields immutable for registry snapshots.
      } else {
        std::lock_guard<std::mutex> lock(runtime->process_mutex);
        terminate_process_group(
          runtime->process,
          runtime->process_group,
          runtime->app.exit_timeout
        );
        runtime->process = boost::process::v1::child {};
        runtime->process_group = boost::process::v1::group {};
      }
      auto stopping_env = runtime->env;
      stopping_env["APOLLO_APP_STATUS"] = "TERMINATING";
      stopping_env["HERMES_APP_STATUS"] = "TERMINATING";

      for (size_t index = runtime->prep_completed; index > 0; --index) {
        const auto &cmd = runtime->app.prep_cmds[index - 1];
        if (cmd.undo_cmd.empty()) {
          continue;
        }
        std::error_code ec;
        auto working_dir = runtime->app.working_dir.empty() ?
                             find_working_directory(cmd.undo_cmd, stopping_env) :
                             boost::filesystem::path {runtime->app.working_dir};
        BOOST_LOG(info) << "[IsolatedSession] Executing Undo Cmd: [" << cmd.undo_cmd << ']';
        boost::process::v1::group undo_group;
        auto child = platf::run_command(
          cmd.elevated,
          true,
          cmd.undo_cmd,
          working_dir,
          stopping_env,
          runtime->pipe.get(),
          ec,
          &undo_group
        );
        if (!ec) {
          finish_undo_command(child, undo_group, runtime->app.exit_timeout);
        } else {
          BOOST_LOG(warning) << "[IsolatedSession] Undo command failed to start: " << ec.message();
        }
      }

      if (runtime->audio_server) {
        runtime->audio_server.reset();
      } else if (!runtime->audio_sink.empty()) {
        audio::remove_session_sink(runtime->audio_sink);
      }
      if (runtime->user_unit && !runtime->seat_id.empty()) {
        // The desktop's gamepads, kept between its streams, go with it.
        platf::forget_kept_gamepads(runtime->seat_id);
      }
#ifdef HERMES_BUILD_KWIN_TRANSPORT
      if (runtime->user_unit && !runtime->kwin_wayland_socket.empty()) {
        // So do its pointer and keyboard.
        platf::forget_private_kwin_input(runtime->kwin_wayland_socket);
      }
#endif
      clear_isolated_devices(*runtime);
      for (const int display : runtime->held_x_displays) {
        ::unlink(x_lock_path(display).c_str());
      }
      runtime->held_x_displays.clear();

      runtime->pipe.reset();
      if (!runtime->display_name.empty()) {
        VDISPLAY::removeVirtualDisplay(runtime->display_guid);
      }
      // The assets directory, never runtime_dir: once the session has an
      // account those are different places, and runtime_dir is then the
      // session user's own /run/user, which belongs to systemd and not to us.
      std::error_code remove_ec;
      std::filesystem::remove_all(runtime->assets_dir, remove_ec);
      if (remove_ec) {
        BOOST_LOG(debug) << "[IsolatedSession] Could not remove runtime directory "
                         << runtime->assets_dir << ": " << remove_ec.message();
      }
    }

    std::shared_ptr<isolated_runtime_t> find_isolated_client_locked(const std::string &client_uuid) {
      for (const auto &[id, runtime] : isolated_runtimes) {
        if (runtime && runtime->client_uuid == client_uuid) {
          return runtime;
        }
      }
      return {};
    }
  }  // namespace

  #ifdef HERMES_TESTS
  // Exercise the production registry/RPC lock ordering without a compositor,
  // display card or account manager. The test owns this synthetic entry.
  void seed_isolated_runtime_for_test(uint32_t id, const std::string &client_uuid) {
    auto runtime = std::make_shared<isolated_runtime_t>();
    runtime->launch_session_id = id;
    runtime->client_uuid = client_uuid;
    runtime->app.id = "123";
    runtime->app.uuid = "runtime-test-app";
    runtime->unit = "hermes-session-01.service";
    runtime->env["HERMES_REGISTRY_TEST"] = "ready";
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    isolated_runtimes[id] = runtime;
  }

  void erase_isolated_runtime_for_test(uint32_t id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    isolated_runtimes.erase(id);
  }
  #endif

  void onVDisplayWatchdogFailed() {
    vDisplayDriverStatus = VDISPLAY::DRIVER_STATUS::WATCHDOG_FAILED;
    VDISPLAY::closeVDisplayDevice();
  }

  void initVDisplayDriver() {
    vDisplayDriverStatus = VDISPLAY::openVDisplayDevice();
    if (vDisplayDriverStatus == VDISPLAY::DRIVER_STATUS::OK) {
      if (!VDISPLAY::startPingThread(onVDisplayWatchdogFailed)) {
        onVDisplayWatchdogFailed();
        return;
      }
    }
  }

  class deinit_t: public platf::deinit_t {
  public:
    ~deinit_t() {
      proc.terminate_all_isolated();
      proc.terminate();
      // Join the watchdog thread before global destructors run, otherwise a
      // still-joinable std::thread aborts the process on exit.
      VDISPLAY::closeVDisplayDevice();
    }
  };

  std::unique_ptr<platf::deinit_t> init() {
    // Detached desktops are units of the user's manager, not children of this
    // process, so a Hermes that crashed or was killed leaves them running with
    // nothing to stream them. None of them can belong to this instance yet.
    if (const auto systemctl = find_program("systemctl"); !systemctl.empty()) {
      run_program({systemctl, "--user", "--quiet", "stop", "hermes-detached-*.scope", "hermes-detached-*.service"}, 30s);
    }
    return std::make_unique<deinit_t>();
  }

  void terminate_process_group(boost::process::v1::child &proc, boost::process::v1::group &group, std::chrono::seconds exit_timeout) {
    if (group.valid()) {
      const auto handle = (std::uintptr_t) group.native_handle();
      const auto running = [handle]() {
        // Reap our own terminated children while waiting; zombies alone must
        // not keep signal-0 liveness true until the entire grace period expires.
        platf::process_group::reap_children(handle);
        return platf::process_group_running(handle);
      };
      if (running()) {
        if (exit_timeout.count() > 0 && platf::request_process_group_exit(handle)) {
          BOOST_LOG(info) << "Successfully requested the app to exit. Waiting up to "sv
                          << exit_timeout.count() << " seconds for it to close."sv;
          const auto deadline = std::chrono::steady_clock::now() + exit_timeout;
          while (running() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(50ms);
          }
          if (running()) {
            BOOST_LOG(warning) << "App did not fully exit within the timeout. Terminating the app's remaining processes."sv;
          } else {
            BOOST_LOG(info) << "All app processes have successfully exited."sv;
          }
        } else {
          BOOST_LOG(info) << "Forcefully terminating the app's remaining processes."sv;
        }

        std::error_code ec;
        group.terminate(ec);
        if (ec && ec != std::errc::no_such_process) {
          BOOST_LOG(warning) << "Unable to terminate app process group [" << handle << "]: " << ec.message();
        }
        // SIGKILL delivery is asynchronous. Give reaping a bounded window before
        // releasing process/pipe/display ownership and handing control to systemd.
        const auto deadline = std::chrono::steady_clock::now() + 1s;
        while (running() && std::chrono::steady_clock::now() < deadline) {
          std::this_thread::sleep_for(10ms);
        }
        if (running()) {
          BOOST_LOG(warning) << "App process group [" << handle << "] still exists after forced termination.";
        }
      }
      // Also detach an already-exited group so resetting its Boost wrapper
      // cannot issue an implicit, unlogged kill later in cleanup.
      group.detach();
    }

    if (proc.valid()) {
      proc.detach();
    }
  }

  static void finish_undo_command(
    boost::process::v1::child &child,
    boost::process::v1::group &group,
    std::chrono::seconds exit_timeout
  ) {
    std::error_code ec;
    const bool finished = platf::process_group::wait_for_exit([&]() {
      return child.running(ec);
    }, std::max(10s, exit_timeout));
    if (!finished) {
      BOOST_LOG(warning) << "Undo command exceeded its cleanup deadline; terminating its process group.";
      terminate_process_group(child, group, 0s);
      return;
    }
    if (ec) {
      BOOST_LOG(warning) << "Unable to read undo command status: " << ec.message();
    } else if (child.exit_code() != 0) {
      BOOST_LOG(warning) << "Undo command exited with code [" << child.exit_code() << ']';
    }
    group.detach();
    child.detach();
  }

  boost::filesystem::path find_working_directory(const std::string &cmd, const boost::process::v1::environment &env) {
    // Parse the raw command string into parts to get the actual command portion
    auto parts = boost::program_options::split_unix(cmd);
    if (parts.empty()) {
      BOOST_LOG(error) << "Unable to parse command: "sv << cmd;
      return boost::filesystem::path();
    }

    BOOST_LOG(debug) << "Parsed target ["sv << parts.at(0) << "] from command ["sv << cmd << ']';

    // If the target is a URL, don't parse any further here
    if (parts.at(0).find("://") != std::string::npos) {
      return boost::filesystem::path();
    }

    // If the cmd path is not an absolute path, resolve it using our PATH variable
    boost::filesystem::path cmd_path(parts.at(0));
    if (!cmd_path.is_absolute()) {
      cmd_path = boost::process::v1::search_path(parts.at(0));
      if (cmd_path.empty()) {
        BOOST_LOG(error) << "Unable to find executable ["sv << parts.at(0) << "]. Is it in your PATH?"sv;
        return boost::filesystem::path();
      }
    }

    BOOST_LOG(debug) << "Resolved target ["sv << parts.at(0) << "] to path ["sv << cmd_path << ']';

    // Now that we have a complete path, we can just use parent_path()
    return cmd_path.parent_path();
  }

  void proc_t::launch_input_only() {
    _app_id = input_only_app_id;
    _app_name = "Remote Input";
    _app.uuid = REMOTE_INPUT_UUID;
    _app.terminate_on_pause = true;
    allow_client_commands = false;
    placebo = true;

#if defined HERMES_TRAY && HERMES_TRAY >= 1
    system_tray::update_tray_playing(_app_name);
#endif
  }

  int proc_t::prepare_session_virtual_display(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
    bool apply_scale,
    const ctx_t *session_app,
    std::optional<uid_t> session_owner_uid,
    bool isolated_session
  ) {
    if (config::video.virtual_display_backend != "hermes_kms" ||
        (isolated_session ?
           !config::video.hermes_kms_isolated_sessions :
           !config::video.hermes_kms_multi_output)) {
      return 0;
    }

    const auto &app = session_app ? *session_app : _app;
    if (apply_scale) {
      uint32_t render_width = launch_session->width ? launch_session->width : 1920;
      uint32_t render_height = launch_session->height ? launch_session->height : 1080;
      const int scale_factor =
        decide_scale_factor(app, *launch_session, config::video.default_scale_factor).percent;
      if (scale_factor != 100) {
        render_width = static_cast<uint32_t>(render_width * (static_cast<float>(scale_factor) / 100.0f)) & ~1U;
        render_height = static_cast<uint32_t>(render_height * (static_cast<float>(scale_factor) / 100.0f)) & ~1U;
      }
      launch_session->width = render_width;
      launch_session->height = render_height;
    }

    if (vDisplayDriverStatus != VDISPLAY::DRIVER_STATUS::OK) {
      initVDisplayDriver();
    }
    if (vDisplayDriverStatus != VDISPLAY::DRIVER_STATUS::OK) {
      BOOST_LOG(error) << "[VDISPLAY/Hermes-KMS] Cannot allocate a session output because the driver is unavailable.";
      return 503;
    }

    std::string device_name;
    std::string device_uuid_str;
    uuid_util::uuid_t device_uuid;
    if (app.use_app_identity) {
      device_name = app.name;
      if (app.per_client_app_identity) {
        device_uuid = uuid_util::uuid_t::parse(launch_session->unique_id);
        auto app_uuid_string = app.uuid;
        const auto app_uuid = uuid_util::uuid_t::parse(app_uuid_string);
        device_uuid.b64[0] ^= app_uuid.b64[0];
        device_uuid.b64[1] ^= app_uuid.b64[1];
        device_uuid_str = device_uuid.string();
      } else {
        // Session-scoped outputs must remain distinct for simultaneous
        // clients, even when the app normally requests one shared identity.
        device_uuid = uuid_util::uuid_t::parse(launch_session->unique_id);
        device_uuid_str = device_uuid.string();
      }
    } else {
      device_name = launch_session->device_name;
      device_uuid_str = launch_session->unique_id;
      device_uuid = uuid_util::uuid_t::parse(launch_session->unique_id);
    }

    if (isolated_session) {
      // The display is a session resource. Mix in the launch ID so a stale
      // connection from the same paired client cannot collide with a new one.
      device_uuid.b32[2] ^= launch_session->id;
      device_uuid_str = device_uuid.string();
    }

    launch_session->display_guid = device_uuid;
    int target_fps = launch_session->fps ? launch_session->fps : 60000;
    if (target_fps < 1000) {
      target_fps *= 1000;
    }
    if (config::video.double_refreshrate) {
      target_fps *= 2;
    }

    const auto display_name = VDISPLAY::createVirtualDisplay(
      device_uuid_str.c_str(),
      device_name.c_str(),
      launch_session->width,
      launch_session->height,
      target_fps,
      launch_session->display_guid,
      session_owner_uid,
      linux_virtual_display_layout(app.virtual_display_layout),
      isolated_session,
      launch_session->enable_hdr
    );
    if (display_name.empty()) {
      return 503;
    }

    if (VDISPLAY::changeDisplaySettings(
          display_name.c_str(),
          launch_session->width,
          launch_session->height,
          target_fps
        ) != 0) {
      // Not fatal: capture re-reads the real scanout geometry, so the stream
      // follows the display rather than the request. Say it, though - a
      // resolution the client did not ask for is otherwise a silent surprise.
      BOOST_LOG(warning) << "Virtual display did not reach "sv << launch_session->width << 'x'
                         << launch_session->height << "; streaming the display's active mode instead."sv;
    }
    if (!isolated_session &&
        !VDISPLAY::activateVirtualDisplayOutput(display_name)) {
      BOOST_LOG(error) << "[VDISPLAY/Hermes-KMS] The compositor did not activate session output "
                       << display_name << "; removing it instead of capturing another monitor.";
      VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
      return 503;
    }
    if (!isolated_session &&
        !VDISPLAY::configureVirtualDisplayHdr(display_name, launch_session->enable_hdr)) {
      launch_session->launch_error_message = "The virtual display could not apply the requested HDR/SDR mode.";
      VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
      return 503;
    }

    launch_session->virtual_display = true;
    launch_session->session_scoped_virtual_display = true;
    launch_session->session_virtual_display_cleanup_pending = true;
    launch_session->display_name = display_name;
    launch_session->drm_device_path = VDISPLAY::getHermesKmsDevicePath(display_name);
    if (isolated_session &&
        launch_session->drm_device_path.empty()) {
      BOOST_LOG(error) << "[VDISPLAY/Hermes-KMS] Could not resolve the independent DRM card for "
                       << display_name;
      VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
      launch_session->session_virtual_display_cleanup_pending = false;
      launch_session->session_scoped_virtual_display = false;
      launch_session->display_name.clear();
      return 503;
    }
    BOOST_LOG(info) << "[VDISPLAY/Hermes-KMS] Experimental session-scoped output "
                    << display_name << " assigned to client " << launch_session->device_name;
    if (config::video.isolated_virtual_display_option) {
      BOOST_LOG(warning) << "[VDISPLAY/Hermes-KMS] Host exclusive-display mode does not apply to "
                            "experimental session-scoped outputs; physical and other client "
                            "sessions remain active.";
    }
    return 0;
  }

  int proc_t::execute_isolated(
    const ctx_t &app,
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session
  ) {
    if (!config::video.hermes_kms_isolated_sessions ||
        config::video.virtual_display_backend != "hermes_kms") {
      launch_session->launch_error_message = "Independent-session capability is unavailable.";
      return 503;
    }
    if (app.host_session) {
      BOOST_LOG(error) << "[IsolatedSession] A host-session app was incorrectly routed "
                          "to the isolated-session executor.";
      return 400;
    }

    std::shared_ptr<isolated_runtime_t> stale_runtime;
    auto launch_cancelled = std::make_shared<std::atomic_bool>(false);
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      if (isolated_launching_clients.contains(launch_session->unique_id)) {
        BOOST_LOG(warning) << "[IsolatedSession] Client " << launch_session->device_name
                           << " already has a launch in progress.";
        return 409;
      }
      stale_runtime = find_isolated_client_locked(launch_session->unique_id);
      isolated_launching_clients.emplace(
        launch_session->unique_id,
        launch_cancelled
      );
    }
    auto release_launch_reservation = util::fail_guard([
      client_uuid = launch_session->unique_id,
      launch_cancelled
    ]() {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      const auto it = isolated_launching_clients.find(client_uuid);
      if (it != isolated_launching_clients.end() &&
          it->second == launch_cancelled) {
        isolated_launching_clients.erase(it);
      }
    });
    // The reservation prevents a second launch for this client while liveness
    // is queried. A broker timeout must not hold every other client's registry
    // lock while we wait for it.
    if (isolated_runtime_running(stale_runtime)) {
      BOOST_LOG(warning) << "[IsolatedSession] Client " << launch_session->device_name
                         << " already owns runtime " << stale_runtime->runtime_id;
      return 409;
    }
    if (stale_runtime) {
      {
        std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
        const auto it = isolated_runtimes.find(stale_runtime->launch_session_id);
        if (it != isolated_runtimes.end() && it->second == stale_runtime) {
          isolated_runtimes.erase(it);
        }
      }
      stop_isolated_runtime(stale_runtime);
    }
    auto launch_was_cancelled = [&]() {
      if (!launch_cancelled->load(std::memory_order_relaxed)) {
        return false;
      }
      BOOST_LOG(info) << "[IsolatedSession] Launch cancelled for client "
                      << launch_session->device_name;
      return true;
    };

    if (launch_was_cancelled()) {
      return 503;
    }

    auto runtime = std::make_shared<isolated_runtime_t>();
    runtime->launch_session_id = launch_session->id;
    runtime->client_uuid = launch_session->unique_id;
    runtime->client_name = launch_session->device_name;
    runtime->app = app;
    runtime->profile = choose_isolated_profile(app);
    runtime->runtime_id = "hermes-s" + std::to_string(launch_session->id);
    runtime->wayland_display = "wayland-" + runtime->runtime_id;
    runtime->assets_dir =
      (std::filesystem::path {isolated_runtime_root()} / runtime->runtime_id).string();
    runtime->runtime_dir = runtime->assets_dir;

    // Install cleanup before acquiring the audio sink or creating directories.
    // Every failed launch must release the resources it has acquired so far.
    auto cleanup = util::fail_guard([&]() {
      stop_isolated_runtime(runtime);
      if (launch_session->session_virtual_display_cleanup_pending) {
        // stop_isolated_runtime() owns the actual display removal once the
        // runtime has copied display_name/display_guid.
        if (runtime->display_name.empty()) {
          VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
        }
        launch_session->session_virtual_display_cleanup_pending = false;
        launch_session->session_scoped_virtual_display = false;
        launch_session->display_name.clear();
      }
    });

    // With a broker present the session gets a uid of its own, and the single
    // runtime directory has to become two: the session's, which systemd made
    // for that uid and Hermes cannot write, and this one, which Hermes writes
    // the generated compositor config into and the session only reads.
    // A detached Plasma desktop is the user's own, by definition, so it never
    // takes a helper account; every other isolated session still does.
    const bool own_plasma_desktop =
      runtime->profile == "desktop" && config::video.hermes_kms_session_compositor == "plasma";
    if (!own_plasma_desktop && platf::session_broker::available()) {
      runtime->account = platf::session_broker::ensure(runtime->client_uuid);
      if (!runtime->account) {
        // Falling back to the host user here would quietly hand this client the
        // host's files, which is the one thing installing the broker was meant
        // to prevent. A refusal is the safe direction.
        BOOST_LOG(error) << "[IsolatedSession] The session broker is running but would not "
                            "provide an account for this client. Refusing to start the "
                            "session as the host user.";
        return 503;
      }
      runtime->runtime_dir = "/run/user/" + std::to_string(runtime->account->uid);
    }

    // Only a session of the Hermes user shares its Steam instance.
    if (!runtime->account && (app.stop_desktop_steam == "on" || (app.stop_desktop_steam != "off" && session_runs_steam(app)))) {
      stop_desktop_steam();
      if (launch_was_cancelled()) {
        return 503;
      }
    }

    std::error_code dir_ec;
    std::filesystem::create_directories(runtime->assets_dir, dir_ec);
    // Traversable and readable when the session is somebody else, because that
    // is the only way it can read the config written here; it holds nothing
    // secret. Private otherwise, the way it always was.
    const auto assets_mode = runtime->account ?
                               static_cast<mode_t>(S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH) :
                               static_cast<mode_t>(S_IRWXU);
    if (dir_ec || ::chmod(runtime->assets_dir.c_str(), assets_mode) != 0) {
      BOOST_LOG(error) << "[IsolatedSession] Could not create private runtime directory "
                       << runtime->assets_dir << ": "
                       << (dir_ec ? dir_ec.message() : std::strerror(errno));
      return -1;
    }
    if (!runtime->account) {
      link_host_discord_ipc(runtime->runtime_dir);
    }

    // One sink per session, with the layout this client negotiated at launch.
    //
    // Only where the session shares the host's audio server. A session with a
    // uid of its own gets a user manager, and with it an audio server of its
    // own that nothing here can reach - /run/user/<uid> is 0700 and somebody
    // else's. A sink created in the host's server would then be one the session
    // never plays into, and capturing it would hand the client silence, which
    // is worse than the host's audio it hears today.
    //
    // A failure is not fatal for an application: it falls back to what it did
    // before any of this existed. A same-user desktop must never fall back to
    // recording the host's sink, so it is refused instead.
    if (!runtime->account) {
      const int audio_channels = launch_session->surround_info & 65535;
      const std::string audio_sink = "sink-" + runtime->runtime_id;
      // Preferably in a PipeWire server of its own, which knows no host device
      // and which the host's server never sees. Its mic is silent until a
      // client's microphone streams into it, so nothing records the host's.
      const auto mic_source = platf::session_mic_source(audio_sink);
      runtime->audio_server = platf::session_audio::start(runtime->runtime_dir, audio_sink, audio_channels, mic_source);
      if (runtime->audio_server) {
        runtime->audio_sink = audio_sink;
        // Clients that negotiate a microphone are heard through this source.
        if (config::audio.stream_mic) {
          runtime->mic_source = mic_source;
        }
      } else if (own_plasma_desktop) {
        // A sink on the host's server would only steer PulseAudio clients:
        // native PipeWire ones would still play on the host's own outputs.
        launch_session->launch_error_message = "Could not start the KWin virtual desktop's own audio server.";
        BOOST_LOG(error) << "[IsolatedSession] Could not start a private audio server for "
                         << runtime->runtime_id << "; refusing to share the host's audio devices.";
        return 503;
      } else if (audio::create_session_sink(audio_sink, audio_channels)) {
        runtime->audio_sink = audio_sink;
        BOOST_LOG(info) << "[IsolatedSession] Session " << runtime->runtime_id << " plays into "
                        << audio_sink << " on the host's audio server (" << audio_channels << " channels).";
      } else if (runtime->profile == "desktop") {
        launch_session->launch_error_message = "Could not create the KWin virtual desktop's private audio sink.";
        BOOST_LOG(error) << "[IsolatedSession] Could not create a private audio sink for "
                         << runtime->runtime_id << "; refusing to capture host audio.";
        return 503;
      } else {
        BOOST_LOG(warning) << "[IsolatedSession] Could not create a private audio sink for "
                           << runtime->runtime_id
                           << "; this session will share the host's audio, and the client will "
                              "hear whatever the host is playing.";
      }
    } else {
      BOOST_LOG(warning) << "[IsolatedSession] Session " << runtime->runtime_id
                         << " runs as its own user, which has an audio server Hermes cannot "
                            "reach; audio for this session is not isolated yet.";
    }

    // hermes_kms_session_compositor = plasma, the default: the user's own
    // Plasma, detached.
    //
    // A detached desktop is stock KWin on a virtual output of its own, run as
    // this same user in a transient unit of the user's own systemd manager:
    // same uid, same home, same files, a private D-Bus and runtime directory.
    // The DRM route opens only its assigned virtual card. Both routes use
    // a private KWin input socket and capture the private desktop.
    if (runtime->profile == "desktop" && config::video.hermes_kms_session_compositor == "plasma") {
      if (!app.prep_cmds.empty()) {
        // They exist to rearrange the host's displays for a stream, which is
        // exactly what a detached desktop must leave alone.
        BOOST_LOG(info) << "[IsolatedSession] Not running " << app.prep_cmds.size()
                        << " prep command(s) for a detached desktop; they act on the host desktop.";
      }

      // Weston is an opt-in fallback, never a requirement, so every way this
      // can fail names it - for the client and in the log alike.
      const auto plasma_failed = [&](const std::string &reason) {
        constexpr std::string_view fallback {
          " To use Weston instead, if it is installed, set hermes_kms_session_compositor = weston."
        };
        launch_session->launch_error_message = "The KWin virtual desktop " + reason + '.' + std::string {fallback};
        BOOST_LOG(error) << "[IsolatedSession] " << launch_session->launch_error_message;
        return 503;
      };

  #ifndef HERMES_BUILD_KWIN_TRANSPORT
      return plasma_failed(
        "is not available: Hermes was built without the KWin transport, which needs "
        "plasma-wayland-protocols 1.23 or newer"
      );
  #endif
      const auto systemd_run = find_program("systemd-run");
      const auto dbus_run_session = find_program("dbus-run-session");
      const auto session_tool = find_detached_session_tool();
      std::error_code self_ec;
      const auto self = std::filesystem::canonical("/proc/self/exe", self_ec);
      std::vector<std::string> missing;
      for (const auto &[name, path] : std::initializer_list<std::pair<const char *, std::string>> {
             {"kwin_wayland_wrapper", find_program("kwin_wayland_wrapper")},
             {"startplasma-wayland", find_program("startplasma-wayland")},
             {"kscreen-doctor", find_program("kscreen-doctor")},
             {"systemd-run", systemd_run},
             {"dbus-run-session", dbus_run_session},
             {"hermes-detached-session", session_tool},
           }) {
        if (path.empty()) {
          missing.emplace_back(name);
        }
      }
      if (!missing.empty()) {
        std::string list;
        for (const auto &name : missing) {
          list += (list.empty() ? "" : ", ") + name;
        }
        return plasma_failed("cannot start: " + list + " not found");
      }
      if (self_ec) {
        return plasma_failed("cannot start: Hermes cannot resolve its own executable");
      }
      // The startup probe can fail, and capture needs a chosen encoder.
      // Validate one before starting the desktop, without a screen, as startup
      // does: a temporary host output would wake the monitors this desktop
      // leaves alone. A failure here cannot be ignored, as there is nothing to
      // encode with.
      {
        std::lock_guard<std::mutex> probe_lock(encoder_probe_mutex);
        if (rtsp_stream::session_count() == 0 && video::probe_encoders_without_display()) {
          launch_session->launch_error_message = "No working video encoder was found for the KWin virtual desktop.";
          BOOST_LOG(error) << "[IsolatedSession] " << launch_session->launch_error_message;
          return 503;
        }
      }

      const int width = static_cast<int>(launch_session->width ? launch_session->width : 1920);
      const int height = static_cast<int>(launch_session->height ? launch_session->height : 1080);
      runtime->user_unit = true;
      runtime->unit = detached_unit_name(runtime->runtime_id);
      // Private PipeWire always carries audio. It also carries the screencast
      // when the desktop uses KWin's virtual backend.
      runtime->kwin_pipewire_socket = runtime->audio_server->pipewire_remote();
      // Runtime ids restart with Hermes. Retire any scope from an earlier instance.
      stop_user_unit(runtime->unit);

      // Hermes starts the desktop itself, in a mount namespace with a private
      // /dev where it can (isolate-devices, as for isolated Gamescope
      // sessions): host input devices and sound cards are hidden, and the
      // desktop gets only what Hermes gives it. systemd-run --scope then puts
      // it in a transient unit of the user's manager and execs in place, so
      // the namespace stays and the desktop keeps a cgroup of its own. It
      // reaches that manager over the host's bus; env then sets the desktop's
      // own environment for everything below it.
      std::vector<std::string> user_scope {
        systemd_run,
        "--user",
        "--scope",
        "--quiet",
        "--collect",
        "--unit=" + runtime->unit,
        "--property=TimeoutStopSec=15",
      };
      if (const auto owner = own_service_unit(); !owner.empty()) {
        // Stopping Hermes stops every desktop it started. PartOf= would also
        // restart one alongside Hermes, bringing up a desktop nobody asked for.
        user_scope.push_back("--property=StopPropagatedFrom=" + owner);
      }
      user_scope.push_back("--");
      std::vector<std::string> session_command {"env"};
      // The user manager carries the host desktop's session variables once
      // Plasma has imported them; none of them may leak into this one. Nor
      // may what Hermes sets on itself: AMD_DEBUG for its own encoder, and
      // the tray's QT_QPA_PLATFORM=minimal when it found no display.
      for (const auto *name : {"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER", "XDG_SESSION_ID", "XDG_SEAT", "XDG_VTNR", "XDG_SESSION_DESKTOP", "XDG_CURRENT_DESKTOP", "DESKTOP_SESSION", "KDE_FULL_SESSION", "KDE_SESSION_UID", "KDE_SESSION_VERSION", "KDE_APPLICATIONS_AS_SCOPE", "AMD_DEBUG", "QT_QPA_PLATFORM", "HERMES_DETACHED_STAGE", "HERMES_DETACHED_DRM_COLOR"}) {
        session_command.push_back("--unset="s + name);
      }
      // Programs in this desktop belong to no login session, so polkit refuses
      // what it grants only to one: blocking sleep and shutdown
      // (systemd-inhibit) and holding a power profile (powerprofilesctl
      // launch). CachyOS' game-performance, the usual wrapper in a game's
      // launch options, needs both and exits before the game starts. Its
      // stand-in runs the real one when polkit would allow it, and otherwise
      // the game alone.
      if (const auto compat = write_detached_compat(runtime->runtime_dir); !compat.empty()) {
        const char *path = std::getenv("PATH");
        const std::string inherited = path && *path ? path : "/usr/local/bin:/usr/bin:/bin";
        // The desktop's command line is split on whitespace; a PATH holding
        // any would stop the desktop from starting at all.
        if (inherited.find_first_of(" \t\n\"'\\") == std::string::npos) {
          session_command.push_back("PATH=" + compat + ':' + inherited);
        }
      }
      session_command.insert(session_command.end(), {
        "XDG_RUNTIME_DIR=" + runtime->runtime_dir,
        "XDG_SESSION_TYPE=wayland",
        "PULSE_SERVER=" + runtime->audio_server->pulse_server(),
        "PIPEWIRE_REMOTE=" + runtime->kwin_pipewire_socket,
        dbus_run_session,
      });
      // Apps in the desktop reach the host's wallet daemon, already unlocked,
      // instead of starting a second, locked one on the same wallet files.
      if (const auto wallet_bus = write_detached_wallet_bus(runtime->runtime_dir, session_tool); !wallet_bus.empty()) {
        session_command.push_back("--config-file=" + wallet_bus);
      }
      session_command.insert(session_command.end(), {"--", session_tool});
      const bool private_devices = platf::session_devices::available();
      const auto systemctl = find_program("systemctl");
      const auto root = std::filesystem::path {runtime->runtime_dir};

      const auto start_desktop = [&](const std::string &render = {}, const std::string &preload = {}, const std::string &launcher = {}) -> std::string {
        const bool drm = !render.empty();
        if (launch_was_cancelled()) {
          return "launch was cancelled";
        }
        for (const auto *stale : {"ready", "failure", "status"}) {
          std::error_code remove_ec;
          std::filesystem::remove(root / stale, remove_ec);
          if (remove_ec) {
            return "could not clear the previous desktop's startup status: " + remove_ec.message();
          }
        }

        auto command = user_scope;
        if (drm) {
          // A scope keeps the child's inherited output streams. Connect KWin
          // to the journal explicitly so a failed test run can be diagnosed.
          if (const auto journal = find_program("systemd-cat"); !journal.empty()) {
            command.insert(command.end(), {journal, "--identifier=hermes-detached-kms", "--"});
          }
        }
        command.insert(command.end(), session_command.begin(), session_command.end());
        command.insert(command.end(), {
          drm ? "--bootstrap-kms" : "--bootstrap",
          std::to_string(width),
          std::to_string(height),
          self.string(),
          std::to_string(launch_session->fps ? launch_session->fps : 60000),
        });
        if (drm) {
          command.insert(command.end(), {
            render,
            platf::session_devices::detached_kms_card_path,
            preload,
            launcher,
            launch_session->enable_hdr ? "hdr" : "sdr",
          });
        }
        // run_command takes one command line; refuse what would not survive it.
        std::string command_line;
        for (const auto &argument : command) {
          if (argument.empty() || argument.find_first_of(" \t\n\"'\\") != std::string::npos) {
            return "cannot start: an argument contains whitespace or quotes (" + argument + ")";
          }
          command_line += (command_line.empty() ? "" : " ") + argument;
        }

        auto devices = platf::session_devices::options_t {private_devices, private_devices};
        if (drm) {
          devices.hermes_kms_card = runtime->drm_device_path;
        }
        std::unique_ptr<platf::session_devices::plan_t> plan;
        if (devices.devices) {
          const auto staging = std::filesystem::path {runtime->runtime_dir} / "dev";
          std::error_code staging_ec;
          std::filesystem::create_directories(staging, staging_ec);
          plan = platf::session_devices::plan_t::isolate(staging.string(), devices);
        } else {
          BOOST_LOG(warning) << "[IsolatedSession] Hermes lacks CAP_SYS_ADMIN and CAP_MKNOD; detached desktop "
                             << runtime->runtime_id << " sees the host's devices.";
        }

        if (drm && !plan) {
          return "could not prepare a private /dev for the assigned Hermes-KMS card";
        }

        BOOST_LOG(info) << "[IsolatedSession] Starting detached desktop " << runtime->runtime_id
                        << " (" << width << 'x' << height << ") in user unit " << runtime->unit
                        << " using " << (drm ? runtime->display_name : "KWin virtual output");
        {
          std::lock_guard<std::mutex> lock(runtime->process_mutex);
          std::error_code launch_ec;
          boost::filesystem::path working_dir {runtime->runtime_dir};
          runtime->process = platf::session_devices::run_command(
            plan.get(),
            command_line,
            working_dir,
            boost::this_process::environment(),
            nullptr,
            launch_ec,
            nullptr
          );
          if (launch_ec) {
            return "could not be started: " + launch_ec.message();
          }
          if (plan) {
            runtime->namespace_pid = runtime->process.id();
            BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime->runtime_id
                            << " has a private /dev: host input and sound devices hidden.";
          }
        }
        if (runtime->namespace_pid) {
          // The client's gamepads carry this tag. udev keeps devices so tagged
          // off every seat and closed to the user's processes (60-hermes.rules);
          // Hermes gives the desktop its own copies of their nodes instead.
          // Without it, gamepads are refused rather than shown to the host.
          const auto tag = "hermes-detached-" + runtime->runtime_id;
          // For 60-hermes.rules, as for isolated Gamescope sessions: the
          // desktop's mount namespace and Hermes' pid, so that the Steam Input
          // pads a Steam in this desktop makes are kept off the host too.
          runtime->isolated_seat_flag = (std::filesystem::path {host_runtime_dir()} / "hermes" / "isolated" / tag).string();
          std::error_code flag_ec;
          std::filesystem::create_directories(std::filesystem::path {runtime->isolated_seat_flag}.parent_path(), flag_ec);
          std::ofstream {runtime->isolated_seat_flag}
            << std::filesystem::read_symlink("/proc/" + std::to_string(runtime->namespace_pid) + "/ns/mnt", flag_ec).string()
            << ' ' << ::getpid() << '\n';
          runtime->device_mirror = platf::session_devices::mirror(runtime->namespace_pid, tag, config::input.isolated_hide_hid_gamepads);
          if (runtime->device_mirror) {
            runtime->seat_id = tag;
          } else {
            BOOST_LOG(warning) << "[IsolatedSession] Detached desktop " << runtime->runtime_id
                               << " gets no gamepads: its private /dev cannot be given devices.";
          }
        }

        const auto deadline = std::chrono::steady_clock::now() + 60s;
        auto next_unit_check = std::chrono::steady_clock::now() + 1s;
        for (;;) {
          if (launch_was_cancelled()) {
            return "launch was cancelled";
          }
          std::error_code ec;
          if (std::filesystem::exists(root / "failure", ec)) {
            return "failed to start (" + read_small_file(root / "failure") + "; journalctl --user -u " +
                   runtime->unit + ")";
          }
          if (detached_desktop_alive(*runtime)) {
            break;
          }
          const auto now = std::chrono::steady_clock::now();
          if (now >= next_unit_check) {
            next_unit_check = now + 1s;
            if (!systemctl.empty() &&
                run_program({systemctl, "--user", "--quiet", "is-active", runtime->unit}, 5s) != 0) {
              return "exited while starting (last stage: " + read_small_file(root / "status") +
                     "; journalctl --user -u " + runtime->unit + ")";
            }
          }
          if (now >= deadline) {
            return "was not ready within 60 seconds (last stage: " + read_small_file(root / "status") +
                   "; journalctl --user -u " + runtime->unit + ")";
          }
          std::this_thread::sleep_for(100ms);
        }

        runtime->kwin_wayland_socket = detached_wayland_socket(runtime->runtime_dir);
        if (runtime->kwin_wayland_socket.empty()) {
          return "exited before its private Wayland socket could be assigned";
        }
        BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime->runtime_id
                        << " is up on " << runtime->kwin_wayland_socket;
        return {};
      };

      const auto start_drm_desktop = [&]() -> std::string {
        if (!private_devices || systemctl.empty()) {
          return "a private device namespace and a user scope are required";
        }
        // Both come with Hermes-KMS (the hermes-kms-compositor package).
        const auto usable = [](const std::string &path, int mode) {
          std::error_code file_ec;
          return std::filesystem::path {path}.is_absolute() &&
                 path.find_first_of(": \t\n\"'\\") == std::string::npos &&
                 std::filesystem::is_regular_file(path, file_ec) && ::access(path.c_str(), mode) == 0;
        };
        const auto &preload = config::video.hermes_kms_detached_drm_preload;
        if (!usable(preload, R_OK)) {
          return "the Hermes-KMS GPU pairing library " + preload + " is unavailable (install hermes-kms-compositor)";
        }
        const auto &launcher = config::video.hermes_kms_detached_drm_launcher;
        if (!usable(launcher, X_OK)) {
          return "the Hermes-KMS KWin launcher " + launcher + " is unavailable (install hermes-kms-compositor)";
        }
        std::error_code ec;
        const auto render = std::filesystem::canonical(real_render_node_path(), ec);
        // Never give KWin the primary node of the host GPU as a display.
        if (ec || render.parent_path() != "/dev/dri" || !render.filename().string().starts_with("renderD")) {
          return "no usable real GPU render node was found";
        }
        if (prepare_session_virtual_display(launch_session, false, &app, std::nullopt, true) != 0 ||
            launch_session->drm_device_path.empty()) {
          return "no independent Hermes-KMS card could be assigned";
        }
        runtime->display_name = launch_session->display_name;
        runtime->display_guid = launch_session->display_guid;
        runtime->drm_device_path = launch_session->drm_device_path;

        const int capture_fd = VDISPLAY::hermesKmsOpenCapture(runtime->display_name);
        if (capture_fd < 0) {
          return "the assigned card could not be opened for capture";
        }
        auto close_capture = util::fail_guard([capture_fd]() { ::close(capture_fd); });
        const bool hdr = launch_session->enable_hdr;
        if (hdr && !VDISPLAY::hermesKmsReportsFrameColor(capture_fd)) {
          return "the driver does not report scanout colors (Hermes-KMS UAPI 14 is required for HDR)";
        }
        if (auto failure = start_desktop(render.string(), preload, launcher); !failure.empty()) {
          return failure;
        }

        if (!wait_for_detached_scanout(capture_fd, width, height, hdr, *launch_cancelled)) {
          return hdr ? "the card did not present 10-bit BT.2020/PQ at the requested size" :
                       "the card did not present an exportable frame at the requested size";
        }
        runtime->detached_drm_hdr = hdr;
        BOOST_LOG(info) << "[IsolatedSession] Detached Hermes-KMS scanout on " << runtime->display_name
                        << " verified at " << width << 'x' << height << (hdr ? " in 10-bit BT.2020/PQ." : " in SDR.");
        return {};
      };

      if (config::video.hermes_kms_detached_drm) {
        if (const auto failure = start_drm_desktop(); !failure.empty()) {
          if (launch_was_cancelled()) {
            return 503;
          }
          BOOST_LOG(warning) << "[IsolatedSession] Detached Hermes-KMS unavailable: " << failure
                             << ". Trying the Detached SDR desktop.";
          if (runtime->process.valid() && !stop_detached_unit(*runtime)) {
            return plasma_failed("could not shut down the failed DRM desktop");
          }
          clear_isolated_devices(*runtime);
          runtime->seat_id.clear();
          if (!runtime->display_name.empty() && !VDISPLAY::removeVirtualDisplay(runtime->display_guid)) {
            return plasma_failed("could not release the failed DRM desktop's display");
          }
          runtime->display_name.clear();
          runtime->drm_device_path.clear();
          runtime->display_guid = {};
          launch_session->display_name.clear();
          launch_session->drm_device_path.clear();
          launch_session->display_guid = {};
          launch_session->session_virtual_display_cleanup_pending = false;
          launch_session->session_scoped_virtual_display = false;
          if (launch_was_cancelled()) {
            return 503;
          }
        }
      }
      if (!runtime->detached_drm_hdr.has_value()) {
        if (const auto failure = start_desktop(); !failure.empty()) {
          return plasma_failed(failure);
        }
      }

      // The app's command and detached commands run inside the desktop, as
      // if started from its menu. A command that does not start leaves the
      // desktop up, as it would at the machine.
      //
      // They get the client's size, refresh rate and name, as commands on the
      // host desktop and in isolated Gamescope sessions do. Without them
      // hermes-gamescope-launch fell back to 1280x800 and Gamescope, full
      // screen on a wider client, showed a 16:10 picture between black bars.
      const auto client_assignments = detached_client_assignments(app, *launch_session, *runtime);
      if (!app.cmd.empty()) {
        start_in_detached_desktop(*runtime, app, app.cmd, "0-app", client_assignments);
      }
      for (size_t index = 0; index < app.detached.size(); ++index) {
        start_in_detached_desktop(*runtime, app, app.detached[index], "1-detached-" + std::to_string(index), client_assignments);
      }

      launch_session->isolated_session = true;
      launch_session->isolated_runtime_owner_id = runtime->launch_session_id;
      launch_session->isolated_session_profile = runtime->profile;
      launch_session->isolated_runtime_id = runtime->runtime_id;
      launch_session->isolated_seat_id = runtime->seat_id;
      set_detached_stream_endpoints(*runtime, *launch_session);
      launch_session->virtual_display = true;

      {
        std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
        if (launch_cancelled->load(std::memory_order_relaxed)) {
          BOOST_LOG(info) << "[IsolatedSession] Launch cancelled during runtime handoff for client "
                          << launch_session->device_name;
          return 503;
        }
        isolated_runtimes[runtime->launch_session_id] = runtime;
      }
      cleanup.disable();

      BOOST_LOG(info) << "[IsolatedSession] Detached desktop " << runtime->runtime_id
                      << " ready at " << width << 'x' << height;
      return 0;
    }

    // The account was ensured above, before the display exists, so a card the
    // broker creates here can be made for it: the session's compositor runs as
    // that uid, and the card's device nodes follow its access_uid.
    if (const int result = prepare_session_virtual_display(
          launch_session,
          true,
          &app,
          runtime->account ?
            std::optional<uid_t> {runtime->account->uid} :
            std::nullopt,
          true
        );
        result != 0) {
      return result;
    }
    if (launch_was_cancelled()) {
      return 503;
    }

    runtime->display_name = launch_session->display_name;
    runtime->display_guid = launch_session->display_guid;
    runtime->drm_device_path = launch_session->drm_device_path;
    runtime->seat_id = VDISPLAY::getHermesKmsSeatName(runtime->display_name);
    if (runtime->seat_id.empty()) {
      BOOST_LOG(error) << "[IsolatedSession] Could not resolve the independent seat for "
                       << runtime->display_name;
      return 503;
    }
    constexpr std::string_view seat_prefix {"hermes-kms-"};
    if (!runtime->seat_id.starts_with(seat_prefix) ||
        runtime->seat_id.size() == seat_prefix.size()) {
      BOOST_LOG(error) << "[IsolatedSession] Invalid Hermes-KMS seat name "
                       << runtime->seat_id;
      return 503;
    }
    const auto seat_instance = runtime->seat_id.substr(seat_prefix.size());
    if (!std::ranges::all_of(seat_instance, [](unsigned char ch) {
          return std::isdigit(ch);
        })) {
      BOOST_LOG(error) << "[IsolatedSession] Invalid Hermes-KMS seat instance "
                       << runtime->seat_id;
      return 503;
    }
    runtime->seatd_socket =
      (std::filesystem::path {"/run/hermes-kms-seatd"} /
       seat_instance /
       "seatd.sock")
        .string();
    runtime->env = _env;
    populate_session_environment(runtime->env, app, *launch_session, *runtime);
    std::error_code socket_ec;
    if (!std::filesystem::is_socket(runtime->seatd_socket, socket_ec) ||
        ::access(runtime->seatd_socket.c_str(), R_OK | W_OK) != 0) {
      BOOST_LOG(error) << "[IsolatedSession] Private seat broker is unavailable at "
                       << runtime->seatd_socket
                       << "; enable hermes-kms-seatd@" << seat_instance
                       << ".service and grant this user access to the seat group.";
      return 503;
    }

    if (!app.output.empty() && app.output != "null") {
      runtime->pipe.reset(std::fopen(app.output.c_str(), "a"));
    }

    for (size_t index = 0; index < app.prep_cmds.size(); ++index) {
      if (launch_was_cancelled()) {
        return 503;
      }
      const auto &cmd = app.prep_cmds[index];
      if (cmd.do_cmd.empty()) {
        runtime->prep_completed = index + 1;
        continue;
      }

      std::error_code ec;
      auto working_dir = app.working_dir.empty() ?
                           find_working_directory(cmd.do_cmd, runtime->env) :
                           boost::filesystem::path {app.working_dir};
      BOOST_LOG(info) << "[IsolatedSession] Executing Do Cmd: [" << cmd.do_cmd
                      << "] elevated: " << cmd.elevated;
      auto child = platf::run_command(
        cmd.elevated,
        true,
        cmd.do_cmd,
        working_dir,
        runtime->env,
        runtime->pipe.get(),
        ec,
        nullptr
      );
      if (ec) {
        BOOST_LOG(error) << "[IsolatedSession] Could not start prep command: " << ec.message();
        return -1;
      }
      child.wait();
      if (child.exit_code() != 0) {
        BOOST_LOG(error) << "[IsolatedSession] Prep command failed with code "
                         << child.exit_code();
        return -1;
      }
      runtime->prep_completed = index + 1;
      if (launch_was_cancelled()) {
        return 503;
      }
    }

    const int width = static_cast<int>(launch_session->width ? launch_session->width : 1920);
    const int height = static_cast<int>(launch_session->height ? launch_session->height : 1080);
    const int refresh_hz = std::max(1, (launch_session->fps ? launch_session->fps : 60000) / 1000);
    const auto connector = VDISPLAY::getHermesKmsConnectorName(runtime->display_name);
    std::string launch_command;

    // Erased, not emptied: wlroots and gamescope try to nest whenever these are
    // set at all, and exit before touching the DRM device they were handed.
    const auto forget_wayland_display = [&runtime]() {
      runtime->wayland_display.clear();
      for (const auto *name : {"WAYLAND_DISPLAY", "WAYLAND_SOCKET",
                               "_WAYLAND_DISPLAY", "DISPLAY",
                               "HERMES_WAYLAND_DISPLAY"}) {
        runtime->env.erase(name);
      }
    };

    if (runtime->profile == "application") {
      forget_wayland_display();
      if (app.cmd.empty()) {
        BOOST_LOG(error) << "[IsolatedSession] Application profile requires a command.";
        return -1;
      }
      const auto gamescope = find_gamescope();
      const auto &gamescope_binary = gamescope.binary;
      if (gamescope_binary.empty()) {
        BOOST_LOG(error) << "[IsolatedSession] Application profile requires gamescope; Hermes' own build "
                            "installs to /usr/lib/hermes-gamescope (see scripts/install.sh).";
        return -1;
      }
      if (!gamescope.prefix.empty()) {
        // Gamescope starts its children through gamescopereaper, which it
        // finds on PATH: the reaper has to be the one from the same build.
        // Its WSI layer lives in the same prefix and is not registered with
        // the system loader, so the session's Vulkan applications are pointed
        // at it.
        const auto bin_dir = (std::filesystem::path {gamescope.prefix} / "bin").string();
        const auto path = runtime->env.count("PATH") ? runtime->env["PATH"].to_string() : std::string {};
        runtime->env["PATH"] = path.empty() ? bin_dir : bin_dir + ":" + path;
        const auto layer_dir = std::filesystem::path {gamescope.prefix} / "share" / "vulkan" / "implicit_layer.d";
        if (std::error_code layer_ec; std::filesystem::is_directory(layer_dir, layer_ec)) {
          const auto layers = runtime->env.count("VK_ADD_IMPLICIT_LAYER_PATH") ?
                                runtime->env["VK_ADD_IMPLICIT_LAYER_PATH"].to_string() :
                                std::string {};
          runtime->env["VK_ADD_IMPLICIT_LAYER_PATH"] = layers.empty() ? layer_dir.string() : layer_dir.string() + ":" + layers;
        }
      }
      BOOST_LOG(info) << "[IsolatedSession] Using " << gamescope_binary;

      // Gamescope scans out on this session's own Hermes-KMS card and renders
      // on the real GPU. Upstream cannot be told the two apart: it opens the
      // primary node of the GPU it renders with, which is the card the host's
      // desktop is on, and either fails to become DRM master there or fights
      // the desktop for it. So the card goes to Gamescope explicitly, and a
      // build that cannot take it is refused rather than let loose on the
      // host's display.
      //
      // The card is this session's, never a process-wide setting: two
      // sessions are two cards.
      if (const char *legacy_device = std::getenv("HERMES_ISOLATED_GAMESCOPE_DRM_DEVICE");
          legacy_device && *legacy_device) {
        BOOST_LOG(warning) << "[IsolatedSession] HERMES_ISOLATED_GAMESCOPE_DRM_DEVICE is no longer read; "
                           << "each session scans out on its own card, here "
                           << runtime->drm_device_path << '.';
      }
      if (!platf::gamescope::is_primary_card_path(runtime->drm_device_path)) {
        BOOST_LOG(error) << "[IsolatedSession] Session card " << runtime->drm_device_path
                         << " is not a DRM primary node; Gamescope cannot scan out on it.";
        return 503;
      }

      std::optional<platf::gamescope::drm_selector_e> selector;
      if (const char *forced = std::getenv("HERMES_ISOLATED_GAMESCOPE_DRM_FLAG");
          forced && *forced) {
        selector = platf::gamescope::drm_selector_from_override(forced);
        if (!selector) {
          BOOST_LOG(warning) << "[IsolatedSession] Ignoring HERMES_ISOLATED_GAMESCOPE_DRM_FLAG=" << forced
                             << "; expected --prefer-drm, --drm-device or none.";
        }
      }
      if (!selector) {
        selector = gamescope_drm_selector(gamescope_binary);
      }
      if (!selector) {
        BOOST_LOG(error) << "[IsolatedSession] " << gamescope_binary
                         << " cannot scan out on a different device than it renders with, so it "
                            "would open the host GPU's display instead of this session's card. Install "
                            "Hermes' Gamescope (scripts/install.sh), use one with --prefer-drm "
                            "(ValveSoftware/gamescope#2220), or set "
                            "HERMES_ISOLATED_GAMESCOPE_DRM_FLAG for a build whose --help does not "
                            "list the option it accepts.";
        return 503;
      }
      if (*selector == platf::gamescope::drm_selector_e::none) {
        BOOST_LOG(warning) << "[IsolatedSession] Launching Gamescope without a scanout device "
                              "(HERMES_ISOLATED_GAMESCOPE_DRM_FLAG=none); it will pick the GPU it "
                              "renders with, not " << runtime->drm_device_path << '.';
      } else {
        // Also read by #2220 when the flag is absent. Setting both costs
        // nothing and keeps the device in the session's environment, where a
        // Gamescope started by a script inside the session finds it too.
        runtime->env["GAMESCOPE_PREFER_DRM"] = runtime->drm_device_path;
      }

      // Steam picks the visible app and shows its overlay only in gamescope's
      // Steam mode (-e). Games need an Xwayland apart from Steam's: sharing
      // one, the overlay takes their X focus and Wine minimizes them for good.
      // auto turns it on for a steam command; the environment switch predates
      // the setting and still forces it on everywhere, for testing.
      bool steam_mode = platf::gamescope::steam_mode_for(app.gamescope_steam_mode, app.cmd);
      try {
        const auto arguments = boost::program_options::split_unix(app.gamescope_args);
        if (const auto option = platf::gamescope::session_option_override(arguments)) {
          BOOST_LOG(error) << "[IsolatedSession] gamescope-args cannot override the session's card, backend or mode: " << *option;
          return 400;
        }
      } catch (const std::exception &exception) {
        BOOST_LOG(error) << "[IsolatedSession] Invalid gamescope-args: " << exception.what();
        return 400;
      }
      if (const char *forced_steam_mode = std::getenv("HERMES_ISOLATED_GAMESCOPE_STEAM_MODE");
          forced_steam_mode && std::string_view {forced_steam_mode} == "1") {
        steam_mode = true;
      }
      if (steam_mode) {
        runtime->held_x_displays = hold_x_display_gaps(2);
        if (!runtime->held_x_displays.empty()) {
          // Joined by hand: GCC 13 (Ubuntu 24.04) has no std::format for ranges.
          std::string held;
          for (const int display : runtime->held_x_displays) {
            held += (held.empty() ? "[" : ", ") + std::to_string(display);
          }
          BOOST_LOG(info) << "[IsolatedSession] Holding X displays below gamescope's so Steam's games land on its Xwayland: "
                          << held << ']';
        }
      }

      launch_command = platf::gamescope::launch_command({
        .binary = gamescope_binary,
        .width = width,
        .height = height,
        .refresh_hz = refresh_hz,
        .connector = connector,
        .selector = *selector,
        .scanout_card = runtime->drm_device_path,
        .steam_mode = steam_mode,
        .args = app.gamescope_args,
        .command = app.cmd,
      });
      BOOST_LOG(info) << "[IsolatedSession] " << launch_command;
    } else {
      const auto profile = load_compositor_profile(config::video.hermes_kms_session_compositor);
      if (!profile) {
        return -1;
      }
      if (!profile->required_binary.empty() &&
          boost::process::v1::search_path(profile->required_binary).empty()) {
        BOOST_LOG(error) << "[IsolatedSession] Session compositor \"" << profile->name
                         << "\" requires " << profile->required_binary << ", which is not in PATH.";
        return -1;
      }

      // A compositor that names its own socket is discovered after scanout;
      // until then nothing may be launched into it. Clearing the environment
      // matters as much as clearing the field: populate_session_environment()
      // has already written a WAYLAND_DISPLAY, and wlroots reads that as "nest
      // yourself inside this compositor" - so it picks its Wayland backend,
      // fails to connect to a socket that will never exist, and exits before
      // it ever looks at the DRM device it was given.
      if (profile->discover_socket) {
        forget_wayland_display();
      }

      // Expanded against the assets directory, not the session's runtime
      // directory: Hermes writes this file and the session only reads it, and
      // once the session has a uid of its own those are two different places.
      // Profiles go on saying {runtime_dir} and never learn the difference.
      const auto config_path = expand_profile_template(
        profile->config_target,
        {{"runtime_dir", runtime->assets_dir}}
      );
      // Some compositors take a directory rather than a file - labwc is given
      // one with -C and reads several names out of it - so a profile needs to be
      // able to name the directory its config was written into.
      const auto config_dir = config_path.empty() ?
                                std::string {} :
                                std::filesystem::path {config_path}.parent_path().string();

      const std::vector<std::pair<std::string, std::string>> values {
        {"card", card_basename(runtime->drm_device_path)},
        {"card_path", runtime->drm_device_path},
        {"seat", runtime->seat_id},
        {"socket", runtime->wayland_display},
        {"log", (std::filesystem::path {runtime->runtime_dir} / "compositor.log").string()},
        {"runtime_dir", runtime->runtime_dir},
        {"render_node", real_render_node_path()},
        {"width", std::to_string(width)},
        {"height", std::to_string(height)},
        {"refresh", std::to_string(refresh_hz)},
        {"connector", connector},
        {"config", config_path},
        {"config_dir", config_dir},
      };

      // A profile that needs a config file gets one written into the session's
      // own runtime directory, so two sessions never share it.
      if (!profile->config_template.empty()) {
        const auto source = profile->profile_dir / profile->config_template;
        std::error_code template_ec;
        if (!std::filesystem::is_regular_file(source, template_ec)) {
          BOOST_LOG(error) << "[IsolatedSession] Session compositor profile \"" << profile->name
                           << "\" names a config template that is missing: " << source;
          return -1;
        }
        const auto &target = config_path;
        // A config-target may name a subdirectory that does not exist yet -
        // a compositor given a config directory rather than a file expects one.
        std::error_code dir_ec;
        std::filesystem::create_directories(std::filesystem::path {target}.parent_path(), dir_ec);
        if (dir_ec) {
          BOOST_LOG(error) << "[IsolatedSession] Could not create compositor config directory "
                           << std::filesystem::path {target}.parent_path() << ": " << dir_ec.message();
          return -1;
        }
        std::ofstream out {target, std::ios::trunc};
        if (!out) {
          BOOST_LOG(error) << "[IsolatedSession] Could not write compositor config " << target;
          return -1;
        }
        out << expand_profile_template(file_handler::read_file(source.string().c_str()), values);
        if (!out) {
          BOOST_LOG(error) << "[IsolatedSession] Could not write compositor config " << target;
          return -1;
        }
        out.close();
        // The session reads this as another user once it has an account, so it
        // is readable rather than private. It is generated from a template that
        // ships with Hermes and holds nothing the session may not see.
        if (runtime->account) {
          ::chmod(target.c_str(), S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
          // A directory created here inherits Hermes' umask, which a service
          // may well have set to 0077 - and a config the session cannot
          // traverse to is the same as no config at all.
          // Every level, not just the last one. create_directories() can build
          // a whole chain, and a single untraversable link in it is the same as
          // no config at all - which is the failure the comment above describes,
          // reintroduced one directory higher up.
          for (auto dir = std::filesystem::path {target}.parent_path();
               !dir.empty() && dir.string() != runtime->assets_dir && dir != dir.root_path();
               dir = dir.parent_path()) {
            ::chmod(dir.c_str(), S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
          }
        }
        BOOST_LOG(debug) << "[IsolatedSession] Wrote compositor config " << target
                         << " from " << source;
      }

      for (const auto &[key, value] : profile->env) {
        runtime->env[key] = expand_profile_template(value, values);
      }
      // The socket the profile was given is also what clients must connect to.
      if (!runtime->wayland_display.empty()) {
        runtime->env["WAYLAND_DISPLAY"] = runtime->wayland_display;
      }
      launch_command = expand_profile_template(profile->command, values);
      runtime->compositor_name = profile->name;
      runtime->discover_socket = profile->discover_socket;
    }

    auto working_dir = app.working_dir.empty() ?
                         boost::filesystem::path {runtime->runtime_dir} :
                         boost::filesystem::path {app.working_dir};
    std::error_code launch_ec;
    BOOST_LOG(info) << "[IsolatedSession] Starting " << runtime->profile
                    << " runtime " << runtime->runtime_id
                    << " on seat " << runtime->seat_id
                    << " on " << runtime->drm_device_path
                    << " for " << runtime->display_name;
    if (runtime->account) {
      // The session cannot be a child of Hermes, because it runs as a uid
      // Hermes may not assume. The broker asks systemd for a transient unit
      // instead - which is also what gives the session a cgroup, a lifetime and
      // a runtime directory that are its own rather than borrowed.
      const auto arguments = split_command(launch_command);
      if (arguments.empty()) {
        BOOST_LOG(error) << "[IsolatedSession] The session compositor command is empty.";
        return -1;
      }

      std::vector<std::string> environment;
      for (const auto &entry : runtime->env) {
        environment.emplace_back(entry.get_name() + "=" + entry.to_string());
      }

      const auto unit = platf::session_broker::start(
        runtime->client_uuid,
        arguments,
        environment
      );
      if (!unit) {
        BOOST_LOG(error) << "[IsolatedSession] The broker would not start the session for "
                         << runtime->account->user << '.';
        return -1;
      }
      runtime->unit = *unit;
      BOOST_LOG(info) << "[IsolatedSession] Session " << runtime->runtime_id << " runs as "
                      << runtime->account->user << " (uid " << runtime->account->uid
                      << ") in " << runtime->unit << "; its log is in the journal.";
    } else {
      const auto devices = session_device_options(app);
      if (!devices) {
        return 503;
      }
      // The desktop's bus was removed from the session's environment, and
      // only a uid of its own would get a bus from systemd.
      const bool has_bus = runtime->env.find("DBUS_SESSION_BUS_ADDRESS") != runtime->env.end();
      if (const auto with_bus = platf::session_bus::with_private_bus(launch_command, has_bus, find_program("dbus-run-session"))) {
        if (!has_bus) {
          BOOST_LOG(info) << "[IsolatedSession] Session " << runtime->runtime_id << " gets a D-Bus session bus of its own.";
        }
        launch_command = *with_bus;
      } else {
        BOOST_LOG(warning) << "[IsolatedSession] dbus-run-session is not installed, so session " << runtime->runtime_id
                           << " has no D-Bus session bus; applications that need one, Steam among them, will exit.";
      }
      std::unique_ptr<platf::session_devices::plan_t> plan;
      if (devices->devices || devices->sound) {
        const auto staging = std::filesystem::path {runtime->runtime_dir} / "dev";
        std::error_code staging_ec;
        std::filesystem::create_directories(staging, staging_ec);
        plan = platf::session_devices::plan_t::isolate(staging.string(), *devices);
      }
      runtime->process = platf::session_devices::run_command(
        plan.get(),
        launch_command,
        working_dir,
        runtime->env,
        runtime->pipe.get(),
        launch_ec,
        &runtime->process_group
      );
      if (launch_ec) {
        BOOST_LOG(error) << "[IsolatedSession] Could not start compositor: "
                         << launch_ec.message();
        return -1;
      }
      if (plan) {
        runtime->namespace_pid = runtime->process.id();
        BOOST_LOG(info) << "[IsolatedSession] Session " << runtime->runtime_id << " has a private /dev: host devices "
                        << (devices->devices ? "hidden" : "visible") << ", sound devices "
                        << (devices->sound ? "hidden" : "visible") << '.';
      }
      if (devices->devices) {
        // Before any of the seat's devices, which come with the stream. For
        // 60-hermes.rules: the session's mount namespace and Hermes' pid, to
        // tell the Steam Input pads the session makes; for 74-: no ACL.
        runtime->isolated_seat_flag = (std::filesystem::path {host_runtime_dir()} / "hermes" / "isolated" / runtime->seat_id).string();
        std::error_code flag_ec;
        std::filesystem::create_directories(std::filesystem::path {runtime->isolated_seat_flag}.parent_path(), flag_ec);
        std::ofstream {runtime->isolated_seat_flag}
          << std::filesystem::read_symlink("/proc/" + std::to_string(runtime->namespace_pid) + "/ns/mnt", flag_ec).string()
          << ' ' << ::getpid() << '\n';
        runtime->device_mirror = platf::session_devices::mirror(runtime->namespace_pid, runtime->seat_id, config::input.isolated_hide_hid_gamepads);
        if (!runtime->device_mirror) {
          return -1;
        }
      }
    }

    // How long the compositor has to attach a framebuffer to the session's
    // output, which is what Hermes-KMS reports as ready. A desktop compositor
    // does that as it starts. An application session can take far longer to
    // put anything up - Steam's gamepad UI under Gamescope was reported in #57
    // to need up to 30 seconds - and giving up at the old five seconds failed
    // sessions that were only slow. A compositor that dies is still caught on
    // the next poll, so the longer deadline costs nothing when it fails.
    const auto first_frame_timeout = app.first_frame_timeout.count() > 0 ?
                                       app.first_frame_timeout :
                                       runtime->profile == "application" ?
                                       std::chrono::seconds {30} :
                                       std::chrono::seconds {5};
    const auto first_frame_started = std::chrono::steady_clock::now();
    const auto first_frame_deadline = first_frame_started + first_frame_timeout;
    bool reported_slow_first_frame = false;
    bool scanout_ready = false;
    int active_width = 0;
    int active_height = 0;
    while (std::chrono::steady_clock::now() < first_frame_deadline) {
      if (launch_was_cancelled()) {
        return 503;
      }
      if (!isolated_runtime_running(runtime)) {
        if (runtime->account) {
          BOOST_LOG(error) << "[IsolatedSession] The session unit " << runtime->unit
                           << " stopped before scanout became ready. What the compositor "
                              "said is in the journal: journalctl -u " << runtime->unit;
        } else {
          BOOST_LOG(error) << "[IsolatedSession] Compositor exited before scanout became ready"
                           << " (code=" << runtime->process.native_exit_code() << ").";
        }
        return 503;
      }

      const int capture_fd = VDISPLAY::hermesKmsOpenCapture(runtime->display_name);
      if (capture_fd >= 0) {
        scanout_ready = VDISPLAY::hermesKmsCaptureSize(
          capture_fd,
          active_width,
          active_height
        );
        ::close(capture_fd);
      }
      if (scanout_ready && active_width > 0 && active_height > 0) {
        break;
      }
      if (!reported_slow_first_frame &&
          std::chrono::steady_clock::now() - first_frame_started >= 5s) {
        reported_slow_first_frame = true;
        BOOST_LOG(info) << "[IsolatedSession] Still waiting for the first frame on "
                        << runtime->display_name << "; allowing up to "
                        << first_frame_timeout.count() << "s.";
      }
      std::this_thread::sleep_for(50ms);
    }
    if (!scanout_ready) {
      BOOST_LOG(error) << "[IsolatedSession] No frame reached " << runtime->display_name
                       << " within " << first_frame_timeout.count()
                       << "s. Raise first-frame-timeout for this app if it is only slow to start.";
      return 503;
    }
    if (launch_was_cancelled()) {
      return 503;
    }
    if (active_width != width || active_height != height) {
      BOOST_LOG(warning) << "[IsolatedSession] Requested " << width << 'x' << height
                         << " but compositor scanout is " << active_width << 'x'
                         << active_height << ". Capture will follow scanout.";
    }

    if (runtime->profile == "application" || runtime->discover_socket) {
      // The scanout wait above clears on its first poll - the driver reports
      // the configured mode as soon as the output exists, whether or not
      // anything has drawn - so by itself it says nothing about the compositor
      // being up. A compositor that names its own socket has not usually
      // created it yet at that point, and launching into a session with no
      // WAYLAND_DISPLAY leaves the client to die on its own. Wait for the
      // socket, which is a signal the compositor actually produces.
      std::string compositor_socket;
      for (int attempt = 0; attempt < 100; ++attempt) {
        if (launch_was_cancelled()) {
          return 503;
        }
        if (!isolated_runtime_running(runtime)) {
          BOOST_LOG(error) << "[IsolatedSession] "
                           << (runtime->compositor_name.empty() ? "Gamescope" : runtime->compositor_name)
                           << " exited before it created a Wayland socket"
                           << (runtime->account ?
                                 "; see journalctl -u " + runtime->unit :
                                 " (code=" + std::to_string(runtime->process.native_exit_code()) + ")")
                           << '.';
          return 503;
        }
        // The session's runtime directory is 0700 and somebody else's once it
        // has an account, so the broker does the listing and returns the name.
        compositor_socket = runtime->account ?
                              platf::session_broker::wayland_socket(runtime->client_uuid)
                                .value_or(std::string {}) :
                              discover_wayland_socket(runtime->runtime_dir);
        if (!compositor_socket.empty()) {
          break;
        }
        std::this_thread::sleep_for(50ms);
      }

      if (!compositor_socket.empty()) {
        runtime->wayland_display = compositor_socket;
        runtime->env["WAYLAND_DISPLAY"] = compositor_socket;
        runtime->env["HERMES_WAYLAND_DISPLAY"] = compositor_socket;
        BOOST_LOG(debug) << "[IsolatedSession] Discovered Wayland socket " << compositor_socket;
      } else {
        BOOST_LOG(error) << "[IsolatedSession] "
                         << (runtime->compositor_name.empty() ? "Gamescope" : runtime->compositor_name)
                         << " never created a Wayland socket in " << runtime->runtime_dir
                         << "; nothing can be launched into this session.";
        return 503;
      }
    }

    if (runtime->profile == "desktop" && !app.cmd.empty()) {
      std::error_code app_ec;
      BOOST_LOG(info) << "[IsolatedSession] Starting desktop application: ["
                      << app.cmd << ']';
      if (!launch_into_session(runtime, app, app.cmd, "app", app_ec)) {
        BOOST_LOG(error) << "[IsolatedSession] Could not start desktop application"
                         << (app_ec ? ": " + app_ec.message() : std::string {"."});
        return -1;
      }
    }
    if (launch_was_cancelled()) {
      return 503;
    }

    runtime->env["APOLLO_APP_STATUS"] = "RUNNING";
    runtime->env["HERMES_APP_STATUS"] = "RUNNING";
    for (size_t index = 0; index < app.detached.size(); ++index) {
      std::error_code ec;
      // One scope per command, because each becomes a unit and two units
      // cannot share a name.
      if (!launch_into_session(runtime, app, app.detached[index], "d" + std::to_string(index), ec)) {
        BOOST_LOG(warning) << "[IsolatedSession] Detached command failed to start"
                           << (ec ? ": " + ec.message() : std::string {"."});
      }
    }

    {
      std::lock_guard<std::mutex> probe_lock(encoder_probe_mutex);
      const auto previous_output = config::video.output_name;
      auto mapped_name = display_device::map_display_name(runtime->display_name);
      config::video.output_name = mapped_name.empty() ? runtime->display_name : std::move(mapped_name);
      auto restore_output = util::fail_guard([&]() {
        config::video.output_name = previous_output;
      });
      if (rtsp_stream::session_count() == 0 && video::probe_encoders() &&
          !config::video.ignore_encoder_probe_failure) {
        return 503;
      }
    }
    if (launch_was_cancelled()) {
      return 503;
    }

    launch_session->isolated_session = true;
    launch_session->isolated_runtime_owner_id = runtime->launch_session_id;
    launch_session->isolated_session_profile = runtime->profile;
    launch_session->isolated_runtime_id = runtime->runtime_id;
    launch_session->isolated_seat_id = runtime->seat_id;
    launch_session->wayland_display = runtime->wayland_display;
    launch_session->virtual_display = true;

    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      // Atomically hand the launch from the cancellation registry to the
      // runtime registry. A concurrent /cancel either marks us before this
      // check or waits for the lock and finds the newly registered runtime.
      if (launch_cancelled->load(std::memory_order_relaxed)) {
        BOOST_LOG(info) << "[IsolatedSession] Launch cancelled during runtime handoff for client "
                        << launch_session->device_name;
        return 503;
      }
      isolated_runtimes[runtime->launch_session_id] = runtime;
    }
    cleanup.disable();

    BOOST_LOG(info) << "[IsolatedSession] Runtime " << runtime->runtime_id
                    << " ready at " << active_width << 'x' << active_height
                    << '@' << refresh_hz << "Hz";
    return 0;
  }

  void proc_t::terminate_isolated(uint32_t launch_session_id) {
    std::shared_ptr<isolated_runtime_t> runtime;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      const auto it = isolated_runtimes.find(launch_session_id);
      if (it == isolated_runtimes.end()) {
        return;
      }
      runtime = std::move(it->second);
      isolated_runtimes.erase(it);
    }
    stop_isolated_runtime(runtime);
  }

  void proc_t::disconnect_isolated(uint32_t launch_session_id) {
    bool terminate_on_pause = false;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      const auto it = isolated_runtimes.find(launch_session_id);
      if (it == isolated_runtimes.end() || !it->second) {
        return;
      }
      terminate_on_pause = it->second->app.terminate_on_pause;
      if (!terminate_on_pause) {
        BOOST_LOG(info) << "[IsolatedSession] Keeping " << it->second->runtime_id
                        << " alive for client resume.";
        return;
      }
    }
    terminate_isolated(launch_session_id);
  }

  void proc_t::terminate_isolated_client(const std::string &client_uuid) {
    std::shared_ptr<isolated_runtime_t> runtime;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      if (const auto launching = isolated_launching_clients.find(client_uuid);
          launching != isolated_launching_clients.end() &&
          launching->second) {
        launching->second->store(true, std::memory_order_relaxed);
      }
      runtime = find_isolated_client_locked(client_uuid);
      if (runtime) {
        isolated_runtimes.erase(runtime->launch_session_id);
      }
    }
    stop_isolated_runtime(runtime);
  }

  bool proc_t::isolated_client_present(const std::string &client_uuid) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    return isolated_launching_clients.contains(client_uuid) ||
           find_isolated_client_locked(client_uuid) != nullptr;
  }

  void proc_t::terminate_all_isolated() {
    std::vector<std::shared_ptr<isolated_runtime_t>> runtimes;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      for (const auto &[client_uuid, cancelled] : isolated_launching_clients) {
        if (cancelled) {
          cancelled->store(true, std::memory_order_relaxed);
        }
      }
      for (auto &[id, runtime] : isolated_runtimes) {
        runtimes.emplace_back(std::move(runtime));
      }
      isolated_runtimes.clear();
    }
    for (const auto &runtime : runtimes) {
      stop_isolated_runtime(runtime);
    }
  }

  int proc_t::running_for_client(const std::string &client_uuid) {
    std::shared_ptr<isolated_runtime_t> runtime;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      runtime = find_isolated_client_locked(client_uuid);
    }
    if (!runtime) {
      return 0;
    }
    const bool active = isolated_runtime_running(runtime);
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      const auto it = isolated_runtimes.find(runtime->launch_session_id);
      if (it == isolated_runtimes.end() || it->second != runtime) {
        return 0;
      }
      if (active && !runtime->stopping.load()) {
        return util::from_view(runtime->app.id);
      }
      isolated_runtimes.erase(it);
    }
    stop_isolated_runtime(runtime);
    return 0;
  }

  std::string proc_t::running_app_uuid_for_client(const std::string &client_uuid) {
    std::shared_ptr<isolated_runtime_t> runtime;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      runtime = find_isolated_client_locked(client_uuid);
    }
    if (!isolated_runtime_running(runtime)) {
      return {};
    }
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(runtime->launch_session_id);
    return it != isolated_runtimes.end() && it->second == runtime && !runtime->stopping.load() ?
             runtime->app.uuid :
             std::string {};
  }

  bool proc_t::any_running() {
    // Liveness is asked for outside the lock, the way list_isolated() does it:
    // where the session is a systemd unit the answer comes from the broker
    // over a socket, and holding the registry lock across that stalls every
    // launch and teardown behind a round trip - or, when a broker peer stalls
    // it, behind a timeout. The runtimes are snapshotted under the lock, the
    // lock is dropped for the ask, and only entries that still map to the
    // same runtime afterwards are erased.
    std::vector<std::shared_ptr<isolated_runtime_t>> runtimes;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      for (const auto &[id, runtime] : isolated_runtimes) {
        if (runtime) {
          runtimes.push_back(runtime);
        }
      }
    }

    bool isolated_running = false;
    std::vector<std::shared_ptr<isolated_runtime_t>> stopped;
    for (const auto &runtime : runtimes) {
      if (isolated_runtime_running(runtime)) {
        isolated_running = true;
      } else {
        stopped.push_back(runtime);
      }
    }

    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      for (const auto &runtime : stopped) {
        const auto it = isolated_runtimes.find(runtime->launch_session_id);
        if (it != isolated_runtimes.end() && it->second == runtime) {
          isolated_runtimes.erase(it);
        }
      }
    }
    for (const auto &runtime : stopped) {
      stop_isolated_runtime(runtime);
    }
    if (isolated_running) {
      return true;
    }
    return running() != 0;
  }

  boost::process::v1::environment proc_t::get_session_env(uint32_t launch_session_id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(launch_session_id);
    if (it != isolated_runtimes.end() && it->second) {
      return it->second->env;
    }
    return _env;
  }

  std::vector<proc_t::isolated_session_t> proc_t::list_isolated() {
    std::vector<isolated_session_t> sessions;
    std::vector<std::shared_ptr<isolated_runtime_t>> runtimes;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      runtimes.reserve(isolated_runtimes.size());
      for (const auto &[id, runtime] : isolated_runtimes) {
        if (runtime) {
          runtimes.push_back(runtime);
        }
      }
    }

    // Liveness is asked for outside the lock. Where the session is a systemd
    // unit the answer comes from the broker over a socket, and holding the
    // registry lock across that would stall every launch and teardown behind a
    // round trip.
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::shared_ptr<isolated_runtime_t>> stopped;
    for (const auto &runtime : runtimes) {
      const bool running = isolated_runtime_running(runtime);
      if (!running) {
        stopped.push_back(runtime);
        continue;
      }

      isolated_session_t session;
      session.launch_session_id = runtime->launch_session_id;
      session.client_uuid = runtime->client_uuid;
      session.client_name = runtime->client_name;
      session.app_id = runtime->app.id;
      session.app_name = runtime->app.name;
      session.profile = runtime->profile;
      session.compositor = runtime->compositor_name;
      session.seat = runtime->seat_id;
      session.display = runtime->display_name;
      if (runtime->account) {
        session.account_user = runtime->account->user;
        session.account_uid = runtime->account->uid;
      }
      session.unit = runtime->unit;
      session.audio_sink = runtime->audio_sink;
      session.running = true;
      session.uptime_seconds =
        std::chrono::duration_cast<std::chrono::seconds>(now - runtime->started_at).count();
      sessions.push_back(std::move(session));
    }

    std::vector<std::shared_ptr<isolated_runtime_t>> removed;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      for (const auto &runtime : stopped) {
        const auto it = isolated_runtimes.find(runtime->launch_session_id);
        if (it != isolated_runtimes.end() && it->second == runtime) {
          isolated_runtimes.erase(it);
          removed.push_back(runtime);
        }
      }
    }

    for (const auto &runtime : removed) {
      BOOST_LOG(info) << "[IsolatedSession] Removing stale runtime "
                      << runtime->runtime_id << " while listing sessions.";
      stop_isolated_runtime(runtime);
    }

    std::ranges::sort(sessions, [](const auto &left, const auto &right) {
      return left.launch_session_id < right.launch_session_id;
    });
    return sessions;
  }

  std::string proc_t::isolated_audio_sink(uint32_t launch_session_id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(launch_session_id);
    if (it != isolated_runtimes.end() && it->second) {
      return it->second->audio_sink;
    }
    // Empty for every session that is not isolated, and for one whose private
    // sink could not be made - both of which mean "capture the way you always
    // did".
    return {};
  }

  std::string proc_t::isolated_audio_server(uint32_t launch_session_id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(launch_session_id);
    if (it != isolated_runtimes.end() && it->second && it->second->audio_server) {
      return it->second->audio_server->pulse_server();
    }
    return {};
  }

  std::string proc_t::isolated_mic_source(uint32_t launch_session_id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(launch_session_id);
    if (it != isolated_runtimes.end() && it->second) {
      return it->second->mic_source;
    }
    return {};
  }

  bool proc_t::isolated_session_has_account(uint32_t launch_session_id) {
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(launch_session_id);
    return it != isolated_runtimes.end() && it->second && it->second->account;
  }

  bool proc_t::prepare_isolated_resume(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session
  ) {
    std::shared_ptr<isolated_runtime_t> runtime;
    {
      std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
      runtime = find_isolated_client_locked(launch_session->unique_id);
    }
    if (!isolated_runtime_running(runtime)) {
      if (runtime) {
        bool removed = false;
        {
          std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
          const auto it = isolated_runtimes.find(runtime->launch_session_id);
          if (it != isolated_runtimes.end() && it->second == runtime) {
            isolated_runtimes.erase(it);
            removed = true;
          }
        }
        if (removed) {
          BOOST_LOG(info) << "[IsolatedSession] Removing stale runtime "
                          << runtime->runtime_id << " before resume.";
          stop_isolated_runtime(runtime);
        }
      }
      return false;
    }
    if (runtime->user_unit) {
      std::lock_guard<std::mutex> mode_lock(runtime->process_mutex);
      if (runtime->stopping.load()) {
        return false;
      }
      if (runtime->detached_drm_hdr.has_value() && *runtime->detached_drm_hdr != launch_session->enable_hdr) {
        launch_session->launch_error_message = "Start a fresh Detached desktop to change HDR on its virtual monitor.";
        return false;
      }
      const auto helper = find_detached_session_tool();
      const int width = static_cast<int>(launch_session->width ? launch_session->width : 1920);
      const int height = static_cast<int>(launch_session->height ? launch_session->height : 1080);
      const int refresh = launch_session->fps ? launch_session->fps : 60000;
      std::vector<std::string> command {helper, "--configure-output", runtime->runtime_dir, std::to_string(width), std::to_string(height), std::to_string(refresh)};
      const bool hdr = runtime->detached_drm_hdr.value_or(false);
      if (hdr) {
        command.emplace_back("hdr");
      }
      if (helper.empty() || run_program(command, 10s) != 0) {
        launch_session->launch_error_message = "Could not apply the requested Detached display mode; see the Hermes log";
        BOOST_LOG(error) << "[IsolatedSession] " << launch_session->launch_error_message;
        return false;
      }
      if (runtime->detached_drm_hdr.has_value()) {
        const int fd = VDISPLAY::hermesKmsOpenCapture(runtime->display_name);
        auto close_capture = util::fail_guard([fd]() { if (fd >= 0) { ::close(fd); } });
        if (fd < 0 || !wait_for_detached_scanout(fd, width, height, hdr, runtime->stopping)) {
          launch_session->launch_error_message = "The Detached Hermes-KMS display did not present the requested mode.";
          BOOST_LOG(error) << "[IsolatedSession] " << launch_session->launch_error_message;
          return false;
        }
      }
    }
    std::lock_guard<std::mutex> lock(isolated_runtimes_mutex);
    const auto it = isolated_runtimes.find(runtime->launch_session_id);
    // The client may have started a newer runtime while the broker replied.
    if (it == isolated_runtimes.end() || it->second != runtime || runtime->stopping.load() ||
        find_isolated_client_locked(launch_session->unique_id) != runtime) {
      return false;
    }

    launch_session->isolated_session = true;
    launch_session->isolated_runtime_owner_id = runtime->launch_session_id;
    launch_session->isolated_session_profile = runtime->profile;
    launch_session->isolated_runtime_id = runtime->runtime_id;
    launch_session->isolated_seat_id = runtime->seat_id;
    launch_session->session_scoped_virtual_display = true;
    launch_session->session_virtual_display_cleanup_pending = false;
    launch_session->virtual_display = true;
    launch_session->display_name = runtime->display_name;
    launch_session->display_guid = runtime->display_guid;
    launch_session->drm_device_path = runtime->drm_device_path;
    launch_session->wayland_display = runtime->wayland_display;
    if (runtime->user_unit) {
      set_detached_stream_endpoints(*runtime, *launch_session);
    }
    if (!runtime->app.allow_client_commands) {
      launch_session->client_do_cmds.clear();
      launch_session->client_undo_cmds.clear();
    }
    return true;
  }

  int proc_t::execute(const ctx_t& app, std::shared_ptr<rtsp_stream::launch_session_t> launch_session) {
    if (_app_id == input_only_app_id) {
      terminate(false, false);
      std::this_thread::sleep_for(1s);
    } else {
      // Ensure starting from a clean slate
      terminate(false, false);
    }

    _app = app;
    _app_id = util::from_view(app.id);
    _app_name = app.name;
    _launch_session = launch_session;
    allow_client_commands = app.allow_client_commands;

    uint32_t client_width = launch_session->width ? launch_session->width : 1920;
    uint32_t client_height = launch_session->height ? launch_session->height : 1080;

    uint32_t render_width = client_width;
    uint32_t render_height = client_height;

    const int scale_factor =
      decide_scale_factor(_app, *launch_session, config::video.default_scale_factor).percent;

    if (scale_factor != 100) {
      render_width *= ((float)scale_factor / 100);
      render_height *= ((float)scale_factor / 100);

      // Chop the last bit to ensure the scaled resolution is even numbered
      // Most odd resolutions won't work well
      render_width &= ~1;
      render_height &= ~1;
    }

    launch_session->width = render_width;
    launch_session->height = render_height;

    this->initial_display = config::video.output_name;
    // Executed when returning from function
    auto fg = util::fail_guard([&]() {
      if (launch_session->session_virtual_display_cleanup_pending) {
        VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
        launch_session->session_virtual_display_cleanup_pending = false;
        launch_session->session_scoped_virtual_display = false;
        launch_session->display_name.clear();
      }
      // Restore to user defined output name
      config::video.output_name = this->initial_display;
      terminate();
      display_device::revert_configuration();
    });

    if (!app.gamepad.empty()) {
      _saved_input_config = std::make_shared<config::input_t>(config::input);
      if (app.gamepad == "disabled") {
        config::input.controller = false;
      } else {
        config::input.controller = true;
        config::input.gamepad = app.gamepad;
      }
    }

    // In a standalone Gamescope session (e.g. SteamOS Game Mode), Gamescope is
    // itself the compositor and already provides an isolated, client-sized
    // surface on DRM/KMS. Creating a Hermes virtual display there is both
    // redundant and unactivatable (there's no desktop output-management to
    // adopt the connector), so we skip virtual-display creation and capture the
    // Gamescope output directly via the normal (non-virtual) capture path.
    const auto session_env = platf::detect_session_environment();
    const bool gamescope_session = session_env.kind == platf::session_environment_e::gamescope_session;
    if (gamescope_session) {
      BOOST_LOG(info) << "Gamescope session detected; capturing the Gamescope output directly "
                         "instead of creating a virtual display.";
      launch_session->virtual_display = false;
    }

    // A client launch has already decided under the app's rules; other
    // launches (the web UI, resumes of old sessions) still combine them.
    const bool virtual_display_requested =
      launch_session->virtual_display_decided ?
        (config::video.headless_mode || launch_session->virtual_display) :
        launch_requests_virtual_display(_app, *launch_session, config::video.headless_mode);
    // Screens put to sleep read as unlit, the same as no monitor at all.
    if (!virtual_display_requested && !gamescope_session && !video::display_present()) {
      VDISPLAY::wakeSleepingMonitor();
    }
    const bool needs_virtual_display =
      !gamescope_session &&                 // Not in a standalone Gamescope session
      (virtual_display_requested ||
       !video::display_present()            // No active display presents
      );

    if (needs_virtual_display && !virtual_display_requested) {
      BOOST_LOG(info) << "No monitor is lit on this host; using a virtual display for this session.";
    }

    // A nested application launched into the host compositor cannot appear above
    // the desktop's screen locker. For unattended same-session streaming, an app
    // may explicitly ask Hermes to unlock the host graphical session first. This
    // is deliberately independent of virtual-display layout: that controls monitor
    // arrangement, while this controls the security state of the existing host
    // desktop. Failure is non-fatal so the stream can still present the lock
    // screen and be unlocked manually.
    if (_app.unlock_host_session && !VDISPLAY::unlockHostSessionIfLocked()) {
      BOOST_LOG(warning) << "[Session] Host-session unlock was requested for '" << _app.name
                         << "' but could not be completed; launch will continue.";
    }

    // Two independent reports arrived from users whose Hermes-KMS status panel
    // read "ready", who then found their physical monitor being streamed and no
    // explanation anywhere. Nothing was wrong with the driver in either case:
    // selecting a backend is not the same as asking for a virtual display, and
    // when nothing asks, this block is skipped without a word. Say so.
    if (!needs_virtual_display) {
      if (gamescope_session) {
        BOOST_LOG(info) << "Virtual display skipped: this is a standalone Gamescope session, "
                           "which provides its own display.";
      } else {
        BOOST_LOG(info) << "Virtual display not requested for this session; capturing the existing "
                           "display instead. Enabling a backend only makes virtual displays "
                           "available - something still has to ask for one. Turn on 'virtual "
                           "display' for the app being launched (Desktop, Steam Big Picture and so "
                           "on) to have every session on it use one; the alternatives are the "
                           "client sending virtualDisplay=1, the client's certificate set to always "
                           "use one, or headless mode. 'virtual_display_backend' and "
                           "'hermes_kms_multi_output' pick which backend serves the request, never "
                           "whether one is made.";
        // Bind touch and pen to the monitor this session streams once the capture
        // reports it, instead of wherever KWin puts an unbound touchscreen.
        VDISPLAY::beginPhysicalOutputSession();
      }
    }

    bool session_scoped_display_prepared = false;
    if (needs_virtual_display &&
        config::video.virtual_display_backend == "hermes_kms" &&
        config::video.hermes_kms_multi_output) {
      if (const int result = prepare_session_virtual_display(launch_session, false); result != 0) {
        return result;
      }
      session_scoped_display_prepared = true;
      this->virtual_display = true;
      this->display_name = launch_session->display_name;
      config::video.output_name = display_device::map_display_name(this->display_name);
    }

    if (needs_virtual_display && !session_scoped_display_prepared) {
      if (vDisplayDriverStatus != VDISPLAY::DRIVER_STATUS::OK) {
        // Try init driver again
        initVDisplayDriver();
      }

      if (vDisplayDriverStatus == VDISPLAY::DRIVER_STATUS::OK) {
        // Try set the render adapter matching the capture adapter if user has specified one
        if (!config::video.adapter_name.empty()) {
          VDISPLAY::setRenderAdapterByName(config::video.adapter_name);
        }

        std::string device_name;
        std::string device_uuid_str;
        uuid_util::uuid_t device_uuid;

        if (_app.use_app_identity) {
          device_name = _app.name;
          if (_app.per_client_app_identity) {
            device_uuid = uuid_util::uuid_t::parse(launch_session->unique_id);
            auto app_uuid = uuid_util::uuid_t::parse(_app.uuid);

            // Use XOR to mix the two UUIDs
            device_uuid.b64[0] ^= app_uuid.b64[0];
            device_uuid.b64[1] ^= app_uuid.b64[1];

            device_uuid_str = device_uuid.string();
          } else {
            device_uuid_str = _app.uuid;
            device_uuid = uuid_util::uuid_t::parse(_app.uuid);
          }
        } else {
          device_name = launch_session->device_name;
          device_uuid_str = launch_session->unique_id;
          device_uuid = uuid_util::uuid_t::parse(launch_session->unique_id);
        }

        launch_session->display_guid = device_uuid;

        int target_fps = launch_session->fps ? launch_session->fps : 60000;

        if (target_fps < 1000) {
          target_fps *= 1000;
        }

        if (config::video.double_refreshrate) {
          target_fps *= 2;
        }

        // Per-app virtual display layout: "mirror" overlaps the primary
        // output so the desktop is cloned, "exclusive" hands the desktop to
        // the virtual display for the session, "extend" forces the default
        // side-by-side placement, "primary" does the same with the virtual
        // display as the primary output, "detached" places it beside the physical
        // desktop without intentionally rewriting physical-output state, and
        // "auto" follows the global exclusive option. Any explicit non-exclusive
        // placement also disables the global exclusive option for this session.
        const std::string &vd_layout = _app.virtual_display_layout;
        const bool vd_layout_explicit =
          vd_layout == "extend" || vd_layout == "primary" || vd_layout == "detached" || vd_layout == "mirror";
        const bool want_exclusive = vd_layout == "exclusive" ||
                                    (config::video.isolated_virtual_display_option && !vd_layout_explicit);
        if (config::video.isolated_virtual_display_option && vd_layout_explicit) {
          BOOST_LOG(info) << "[VDISPLAY] Application layout '" << vd_layout
                          << "' overrides the global exclusive-display setting; physical outputs remain enabled. "
                             "Select Auto or Exclusive in this application's Virtual Display Layout to disable them.";
        }

        // A desktop session that ended without a normal logout can leave
        // Plasma's KWin running with the displays (see
        // stop_leftover_plasma_desktop). Clear it before the display is made, so
        // the login screen is the compositor that takes it.
        if (VDISPLAY::graphicalSessionPresent() == false && VDISPLAY::greeterHoldsSeat() == true) {
          stop_leftover_plasma_desktop();
        }

        std::string vdisplayName = VDISPLAY::createVirtualDisplay(
          device_uuid_str.c_str(),
          device_name.c_str(),
          render_width,
          render_height,
          target_fps,
          launch_session->display_guid,
          std::nullopt,
          linux_virtual_display_layout(vd_layout),
          false,
          launch_session->enable_hdr
        );

        // No matter we get the display name or not, the virtual display might still be created.
        // We need to track it properly to remove the display when the session terminates.
        launch_session->virtual_display = true;

        if (!vdisplayName.empty()) {
          BOOST_LOG(info) << "Virtual Display created at " << vdisplayName;

          // Don't change display settings when no params are given
          if (launch_session->width && launch_session->height && launch_session->fps) {
            // Apply display settings
            const int mode_result = VDISPLAY::changeDisplaySettings(vdisplayName.c_str(), render_width, render_height, target_fps);
            if (mode_result != 0) {
              // Capture follows the display's active mode when mode setting fails.
              BOOST_LOG(warning) << "Virtual display did not reach "sv << render_width << 'x' << render_height
                                 << "; streaming the display's active mode instead."sv;
            }
          }

          // Some Wayland compositors expose the DRM connector but cannot add it
          // to their output layout; encoding that untouched virtual buffer
          // yields a black stream while audio continues normally. Streaming a
          // physical monitor instead would hand the client the host desktop it
          // asked to be kept away from, so the launch fails here.
          if (!VDISPLAY::activateVirtualDisplayOutput(vdisplayName)) {
            const char *backend_label = VDISPLAY::isHermesKmsDisplay(vdisplayName) ? "Hermes-KMS" : "EVDI";
            if (VDISPLAY::graphicalSessionPresent() == false) {
              // This app joins the host's desktop (its layout is extend,
              // mirror, primary or exclusive), and nobody is logged into one.
              // Say that, rather than a display failure the user cannot act on.
              BOOST_LOG(error) << "Nobody is logged into a desktop on this host, and the login screen did not "
                                  "take the "
                               << backend_label << " output; [" << _app.name
                               << "] runs on the host desktop, so it cannot start until someone logs in. "
                                  "Detached apps run a desktop of their own and need no login.";
              launch_session->launch_error_message =
                "Nobody is logged into the host's desktop, which this app runs on. Log in first, "
                "or use a Detached app.";
            } else {
              BOOST_LOG(error) << "The compositor did not activate the " << backend_label
                               << " output; refusing physical-display fallback for a virtual-display session.";
              launch_session->launch_error_message =
                "Virtual display setup failed. Physical display fallback was not attempted.";
            }
            return 503;
          }

          // Rearrange the displays when this session asked for the virtual
          // display exclusively - through the global ISOLATED DISPLAY setting
          // or the app's virtual-display-layout.
          if (want_exclusive) {
            // Read the host's default sink before the monitors go dark, not
            // after. A monitor's audio device leaves with the monitor, and the
            // sound server hands the default to whatever is still there - so a
            // session that looks afterwards records the substitute and restores
            // that, leaving the user on the wrong speakers once the stream
            // ends. terminate() releases this once the monitors are back.
            audio::hold_host_sink();

            // Apply the isolated display settings
            VDISPLAY::changeDisplaySettings2(vdisplayName.c_str(), render_width, render_height, target_fps, true);
            if (!VDISPLAY::enableExclusiveVirtualDisplay(vdisplayName)) {
              BOOST_LOG(warning) << "Virtual display is active, but exclusive mode could not disable physical outputs.";
            }
          }

          this->virtual_display = true;
          this->display_name = vdisplayName;

          if (!VDISPLAY::configureVirtualDisplayHdr(this->display_name, launch_session->enable_hdr)) {
            launch_session->launch_error_message = "The virtual display could not apply the requested HDR/SDR mode.";
            return 503;
          }

          // When using virtual display, we don't care which display user configured to use.
          // So we always set output_name to the newly created virtual display as a workaround for
          // empty name when probing graphics cards.
          //
          config::video.output_name = this->display_name;
        } else {
          BOOST_LOG(error) << "Virtual display was requested but creation failed or no display name became available; "
                           << "refusing physical-display fallback.";
          launch_session->launch_error_message =
            "Virtual display setup failed. Physical display fallback was not attempted.";
          return 503;
        }
      } else {
        BOOST_LOG(error) << "Virtual display was requested but the virtual-display driver is unavailable; "
                         << "refusing physical-display fallback.";
        launch_session->launch_error_message =
          "Virtual display setup failed. Physical display fallback was not attempted.";
        return 503;
      }
    }

    display_device::configure_display(config::video, *launch_session);

    // We should not preserve display state when using virtual display.
    if (this->virtual_display) {
      display_device::reset_persistence();
    }

    // Probe encoders again before streaming to ensure our chosen
    // encoder matches the active GPU (which could have changed
    // due to hotplugging, driver crash, primary monitor change,
    // or any number of other factors).
    if (rtsp_stream::session_count() == 0 && video::probe_encoders()) {
      if (config::video.ignore_encoder_probe_failure) {
        BOOST_LOG(warning) << "Encoder probe failed, but continuing due to user configuration.";
      } else {
        return 503;
      }
    }

    std::string fps_str;
    char fps_buf[8];
    snprintf(fps_buf, sizeof(fps_buf), "%.3f", (float)launch_session->fps / 1000.0f);
    fps_str = fps_buf;

    // Add Stream-specific environment variables
    // Sunshine Compatibility
    _env["SUNSHINE_APP_ID"] = _app.id;
    _env["SUNSHINE_APP_NAME"] = _app.name;
    _env["SUNSHINE_CLIENT_WIDTH"] = std::to_string(render_width);
    _env["SUNSHINE_CLIENT_HEIGHT"] = std::to_string(render_height);
    _env["SUNSHINE_CLIENT_FPS"] = config::sunshine.envvar_compatibility_mode ? std::to_string(std::round((float)launch_session->fps / 1000.0f)) : fps_str;
    _env["SUNSHINE_CLIENT_HDR"] = launch_session->enable_hdr ? "true" : "false";
    _env["SUNSHINE_CLIENT_GCMAP"] = std::to_string(launch_session->gcmap);
    _env["SUNSHINE_CLIENT_HOST_AUDIO"] = launch_session->host_audio ? "true" : "false";
    _env["SUNSHINE_CLIENT_ENABLE_SOPS"] = launch_session->enable_sops ? "true" : "false";

    _env["APOLLO_APP_ID"] = _app.id;
    _env["APOLLO_APP_NAME"] = _app.name;
    _env["APOLLO_APP_UUID"] = _app.uuid;
    _env["APOLLO_APP_STATUS"] = "STARTING";
    _env["APOLLO_CLIENT_UUID"] = launch_session->unique_id;
    _env["APOLLO_CLIENT_NAME"] = launch_session->device_name;
    _env["APOLLO_CLIENT_WIDTH"] = std::to_string(render_width);
    _env["APOLLO_CLIENT_HEIGHT"] = std::to_string(render_height);
    _env["APOLLO_CLIENT_RENDER_WIDTH"] = std::to_string(launch_session->width);
    _env["APOLLO_CLIENT_RENDER_HEIGHT"] = std::to_string(launch_session->height);
    _env["APOLLO_CLIENT_SCALE_FACTOR"] = std::to_string(scale_factor);
    _env["APOLLO_CLIENT_FPS"] = fps_str;
    _env["APOLLO_CLIENT_HDR"] = launch_session->enable_hdr ? "true" : "false";
    _env["APOLLO_CLIENT_GCMAP"] = std::to_string(launch_session->gcmap);
    _env["APOLLO_CLIENT_HOST_AUDIO"] = launch_session->host_audio ? "true" : "false";
    _env["APOLLO_CLIENT_ENABLE_SOPS"] = launch_session->enable_sops ? "true" : "false";

    // Hermes-branded env vars (mirror the APOLLO_* lineage contract). New
    // tooling (e.g. hermes-gamescope-launch) reads these; APOLLO_*/SUNSHINE_*
    // remain for client/lineage compatibility.
    _env["HERMES_APP_ID"] = _app.id;
    _env["HERMES_APP_NAME"] = _app.name;
    _env["HERMES_APP_UUID"] = _app.uuid;
    _env["HERMES_APP_STATUS"] = "STARTING";
    _env["HERMES_CLIENT_UUID"] = launch_session->unique_id;
    _env["HERMES_CLIENT_NAME"] = launch_session->device_name;
    _env["HERMES_CLIENT_WIDTH"] = std::to_string(render_width);
    _env["HERMES_CLIENT_HEIGHT"] = std::to_string(render_height);
    _env["HERMES_CLIENT_RENDER_WIDTH"] = std::to_string(launch_session->width);
    _env["HERMES_CLIENT_RENDER_HEIGHT"] = std::to_string(launch_session->height);
    _env["HERMES_CLIENT_SCALE_FACTOR"] = std::to_string(scale_factor);
    _env["HERMES_CLIENT_FPS"] = fps_str;
    _env["HERMES_CLIENT_HDR"] = launch_session->enable_hdr ? "true" : "false";
    _env["HERMES_CLIENT_GCMAP"] = std::to_string(launch_session->gcmap);
    _env.erase("HERMES_INPUT_STATE_FILE");
    if (config::input.controller && (launch_session->perm & crypto::PERM::input_controller) == crypto::PERM::input_controller) {
      launch_session->gamepad_state = input::gamepad_state_file_t::create(launch_session->gcmap);
      if (launch_session->gamepad_state) {
        _env["HERMES_INPUT_STATE_FILE"] = launch_session->gamepad_state->path().string();
      }
    }
    _env["HERMES_CLIENT_HOST_AUDIO"] = launch_session->host_audio ? "true" : "false";
    _env["HERMES_CLIENT_ENABLE_SOPS"] = launch_session->enable_sops ? "true" : "false";
    _env["HERMES_GAMESCOPE_BACKEND"] = config::video.gamescope_backend;
    _env["HERMES_SESSION_ENVIRONMENT"] = session_env.describe();
    if (!launch_session->enable_hdr) {
      _env["DXVK_HDR"] = "0";
      _env["PROTON_ENABLE_HDR"] = "0";
    }

    if (_app.limit_fps) {
      const auto existing = _env.find("MANGOHUD_CONFIG");
      const auto limits = frame_limit::environment(
        static_cast<int>(std::lround(static_cast<double>(launch_session->fps) / 1000.0)),
        existing != _env.end() ? existing->to_string() : std::string {}
      );
      // _env outlives the app: remember what was there, so terminate() can
      // give the next app the environment without this app's limit.
      for (const auto &[name, value] : limits) {
        const auto previous = _env.find(name);
        _frame_limit_restore.emplace_back(name, previous != _env.end() ? std::optional<std::string> {previous->to_string()} : std::nullopt);
        _env[name] = value;
      }
      if (!limits.empty()) {
        BOOST_LOG(info) << "Capping " << _app.name << " at the stream's " << limits.front().second
                        << " FPS (DXVK, VKD3D-Proton, and MangoHud where it is enabled)";
      }
    }

    int channelCount = launch_session->surround_info & 65535;
    switch (channelCount) {
      case 2:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "2.0";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "2.0";
        break;
      case 6:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "5.1";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "5.1";
        break;
      case 8:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "7.1";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "7.1";
        break;
    }
    _env["SUNSHINE_CLIENT_AUDIO_SURROUND_PARAMS"] = launch_session->surround_params;
    _env["APOLLO_CLIENT_AUDIO_SURROUND_PARAMS"] = launch_session->surround_params;

    if (!_app.output.empty() && _app.output != "null"sv) {
      _pipe.reset(fopen(_app.output.c_str(), "a"));
    }

    std::error_code ec;
    _app_prep_begin = std::begin(_app.prep_cmds);
    _app_prep_it = _app_prep_begin;

    for (; _app_prep_it != std::end(_app.prep_cmds); ++_app_prep_it) {
      auto &cmd = *_app_prep_it;

      // Skip empty commands
      if (cmd.do_cmd.empty()) {
        continue;
      }

      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(cmd.do_cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      BOOST_LOG(info) << "Executing Do Cmd: ["sv << cmd.do_cmd << "] elevated: " << cmd.elevated;
      auto child = platf::run_command(cmd.elevated, true, cmd.do_cmd, working_dir, _env, _pipe.get(), ec, nullptr);

      if (ec) {
        BOOST_LOG(error) << "Couldn't run ["sv << cmd.do_cmd << "]: System: "sv << ec.message();
        // We don't want any prep commands failing launch of the desktop.
        // This is to prevent the issue where users reboot their PC and need to log in with Sunshine.
        // permission_denied is typically returned when the user impersonation fails, which can happen when user is not signed in yet.
        if (!(_app.cmd.empty() && ec == std::errc::permission_denied)) {
          return -1;
        }
      }

      child.wait();
      auto ret = child.exit_code();
      if (ret != 0 && ec != std::errc::permission_denied) {
        BOOST_LOG(error) << '[' << cmd.do_cmd << "] failed with code ["sv << ret << ']';
        return -1;
      }
    }

    _env["APOLLO_APP_STATUS"] = "RUNNING";

    // Parse exactly as application commands are parsed elsewhere. Quoted
    // executable paths and Flatpak Steam entries must not silently miss this.
    const auto placement_arguments = [](const std::string &command) {
      try {
        return boost::program_options::split_unix(command);
      } catch (const std::exception &error) {
        BOOST_LOG(warning) << "[VDISPLAY] Could not parse window placement command: " << error.what();
        return std::vector<std::string> {};
      }
    };
    const auto app_arguments = placement_arguments(_app.cmd);
    bool place_steam = platf::window_placement::opens_big_picture(app_arguments);
    const bool app_gamescope = !gamescope_session &&
                              (platf::window_placement::launches_gamescope(app_arguments) ||
                               launch_session->launch_mode == "gamescope");
    std::vector<std::uint32_t> gamescope_pids;

    // A Gamescope nested in the desktop starts a Steam of its own. Steam runs
    // once per user: with another Steam running, that one takes the request,
    // the new one exits, and Gamescope and the app end within a second. Shut
    // the other Steam down first, as independent sessions do. Inside a
    // standalone Gamescope session the running Steam is the session's own and
    // is meant to take the request.
    if (!gamescope_session && _app.stop_desktop_steam != "off") {
      bool nested_steam = platf::window_placement::gamescope_runs_steam(app_arguments) ||
                          (launch_session->launch_mode == "gamescope" && runs_steam(_app));
      for (const auto &cmd : _app.detached) {
        nested_steam = nested_steam || platf::window_placement::gamescope_runs_steam(placement_arguments(cmd));
      }
      // It was the user's, so it comes back when the app ends.
      if (nested_steam) {
        if (const auto stopped = stop_desktop_steam("[Gamescope]")) {
          _reopen_desktop_steam = true;
          _desktop_steam_flatpak = stopped->flatpak;
        }
      }
    }

    // Detached commands outlive the process Hermes starts (Steam's first
    // process updates itself and exits), so a process group cannot hold them.
    // A scope of the user's systemd manager does, however they fork, setsid or
    // enter containers, and ending the app stops it (terminate()).
    _detached_units.clear();
    const auto systemd_run = find_program("systemd-run");
    const bool scoped = _app.stop_detached && !_app.elevated && !systemd_run.empty() &&
                        std::filesystem::exists("/run/user/" + std::to_string(::getuid()) + "/bus");
    static std::atomic<unsigned> detached_launches {0};
    const unsigned launch = ++detached_launches;
    for (auto &cmd : _app.detached) {
      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      BOOST_LOG(info) << "Spawning ["sv << cmd << "] in ["sv << working_dir << ']';
      std::string spawn = cmd;
      std::string unit;
      if (scoped) {
        unit = platf::detached_scope::unit_name(::getpid(), launch, _detached_units.size());
        spawn = platf::detached_scope::wrap(systemd_run, unit, std::max(_app.exit_timeout, std::chrono::seconds {15}), cmd);
      }
      auto child = platf::run_command(_app.elevated, true, spawn, working_dir, _env, _pipe.get(), ec, nullptr);
      if (ec) {
        BOOST_LOG(warning) << "Couldn't spawn ["sv << cmd << "]: System: "sv << ec.message();
      } else {
        const auto arguments = placement_arguments(cmd);
        place_steam = place_steam || platf::window_placement::opens_big_picture(arguments);
        if (!gamescope_session && platf::window_placement::launches_gamescope(arguments)) {
          gamescope_pids.push_back(static_cast<std::uint32_t>(child.id()));
        }
        if (!unit.empty()) {
          _detached_units.push_back(unit);
        }
        child.detach();
      }
    }

    if (_app.cmd.empty()) {
      BOOST_LOG(info) << "No commands configured, showing desktop..."sv;
      placebo = true;
    } else {
      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(_app.cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      std::string launch_command = _app.cmd;
      if (launch_session->launch_mode == "gamescope") {
        if (gamescope_session) {
          // We are already inside a standalone Gamescope session (SteamOS Game
          // Mode). Nesting another Gamescope here would be redundant, so run the
          // application directly in the existing session.
          BOOST_LOG(info) << "Gamescope launch mode requested inside an existing Gamescope session; "
                             "running the application directly.";
        } else if (boost::process::v1::search_path("gamescope").empty()) {
          BOOST_LOG(error) << "Gamescope launch mode was requested, but gamescope is not available in PATH";
          return -1;
        } else {
          const int gamescope_fps = std::max(1, (launch_session->fps ? launch_session->fps : 60000) / 1000);
          // This path is only used when a client explicitly requested Gamescope
          // on a desktop session. The primary session path above has already
          // created/activated the virtual display, and Gamescope is nested in
          // the desktop compositor instead of taking a DRM card of its own.
          // A nested Gamescope is a window like any other: the compositor places
          // it, normally on the primary monitor, and it only lands on the
          // virtual display when that output is the one the compositor chooses
          // (e.g. with the exclusive virtual display option enabled). The
          // backend defaults to wayland (nesting in the desktop compositor);
          // override with the gamescope_backend setting when a different
          // backend is needed.
          const std::string &configured_backend = config::video.gamescope_backend;
          const std::string gamescope_backend = (configured_backend.empty() || configured_backend == "auto") ?
                                                   "wayland" :
                                                   configured_backend;
          launch_command = std::format("gamescope --backend={} -W {} -H {} -r {} -o {} -f -e -F fsr --fsr-sharpness 4 -- {}",
                                       gamescope_backend,
                                       launch_session->width,
                                       launch_session->height,
                                       gamescope_fps,
                                       gamescope_fps,
                                       _app.cmd);
        }
      }

      BOOST_LOG(info) << "Executing: ["sv << launch_command << "] in ["sv << working_dir << ']';
      _process = platf::run_command(_app.elevated, true, launch_command, working_dir, _env, _pipe.get(), ec, &_process_group);
      if (ec) {
        BOOST_LOG(warning) << "Couldn't run ["sv << launch_command << "]: System: "sv << ec.message();
        return -1;
      }
    }

    if (!this->display_name.empty()) {
      if (app_gamescope && _process.valid()) {
        gamescope_pids.push_back(static_cast<std::uint32_t>(_process.id()));
      }
      // Install after spawning: exact PIDs are now known. The script visits
      // existing windows too, so a fast launch cannot miss its placement.
      if (!gamescope_pids.empty()) {
        VDISPLAY::placeWindowsOnVirtualDisplay(this->display_name, {"gamescope"}, gamescope_pids);
      } else if (place_steam) {
        VDISPLAY::placeWindowsOnVirtualDisplay(this->display_name, {"steam"});
      }
    }

    _app_launch_time = std::chrono::steady_clock::now();


    fg.disable();

#if defined HERMES_TRAY && HERMES_TRAY >= 1
    system_tray::update_tray_playing(_app.name);
#endif

    return 0;
  }

  int proc_t::running() {
    // On POSIX OSes, we must periodically wait for our children to avoid
    // them becoming zombies. This must be synchronized carefully with
    // calls to bp::wait() and platf::process_group_running() which both
    // invoke waitpid() under the hood.
    auto reaper = util::fail_guard([]() {
      // A bounded command (kscreen-doctor and the like) reaps its own child.
      // Reaping it here would take its exit status, and its complete reply
      // would be thrown away. Skip this round while one runs; whatever exits
      // meanwhile is reaped on a later call.
      std::unique_lock lock {platf::bounded_command::reap_mutex(), std::try_to_lock};
      if (!lock) {
        return;
      }
      while (waitpid(-1, nullptr, WNOHANG) > 0);
    });

    if (placebo) {
      return _app_id;
    } else if (_app.wait_all && _process_group && platf::process_group_running((std::uintptr_t) _process_group.native_handle())) {
      // The app is still running if any process in the group is still running
      return _app_id;
    } else if (_process.running()) {
      // The app is still running only if the initial process launched is still running
      return _app_id;
    } else if (_app.auto_detach && std::chrono::steady_clock::now() - _app_launch_time < 5s) {
      BOOST_LOG(info) << "App exited with code ["sv << _process.native_exit_code() << "] within 5 seconds of launch. Treating the app as a detached command."sv;
      BOOST_LOG(info) << "Adjust this behavior in the Applications tab or apps.json if this is not what you want."sv;
      placebo = true;

    #if defined HERMES_TRAY && HERMES_TRAY >= 1
      if (_process.native_exit_code() != 0) {
        system_tray::update_tray_launch_error(proc::proc.get_last_run_app_name(), _process.native_exit_code());
      }
    #endif

      return _app_id;
    }

    // Perform cleanup actions now if needed
    if (_process) {
      terminate();
    }

    return 0;
  }

  void proc_t::resume() {
    BOOST_LOG(info) << "Session resuming for app [" << _app_name << "].";

    if (!_app.state_cmds.empty()) {
      auto exec_thread = std::thread([cmd_list = _app.state_cmds, app_working_dir = _app.working_dir, _env = _env]() mutable {

        _env["APOLLO_APP_STATUS"] = "RESUMING";

        std::error_code ec;
        auto _state_resume_it = std::begin(cmd_list);

        for (; _state_resume_it != std::end(cmd_list); ++_state_resume_it) {
          auto &cmd = *_state_resume_it;

          // Skip empty commands
          if (cmd.do_cmd.empty()) {
            continue;
          }

          boost::filesystem::path working_dir = app_working_dir.empty() ?
                                                  find_working_directory(cmd.do_cmd, _env) :
                                                  boost::filesystem::path(app_working_dir);
          BOOST_LOG(info) << "Executing Resume Cmd: ["sv << cmd.do_cmd << "] elevated: " << cmd.elevated;
          auto child = platf::run_command(cmd.elevated, true, cmd.do_cmd, working_dir, _env, nullptr, ec, nullptr);

          if (ec) {
            BOOST_LOG(error) << "Couldn't run ["sv << cmd.do_cmd << "]: System: "sv << ec.message();
            break;
          }

          child.wait();

          auto ret = child.exit_code();
          if (ret != 0 && ec != std::errc::permission_denied) {
            BOOST_LOG(error) << '[' << cmd.do_cmd << "] failed with code ["sv << ret << ']';
            break;
          }
        }
      });

      exec_thread.detach();
    }
  }

  void proc_t::pause() {
    if (!running()) {
      BOOST_LOG(info) << "Session already stopped, do not run pause commands.";
      return;
    }

    if (_app.terminate_on_pause) {
      BOOST_LOG(info) << "Terminating app [" << _app_name << "] when all clients are disconnected. Pause commands are skipped.";
      terminate();
      return;
    }

    BOOST_LOG(info) << "Session pausing for app [" << _app_name << "].";

    if (!_app.state_cmds.empty()) {
      auto exec_thread = std::thread([cmd_list = _app.state_cmds, app_working_dir = _app.working_dir, _env = _env]() mutable {
        _env["APOLLO_APP_STATUS"] = "PAUSING";

        std::error_code ec;
        auto _state_pause_it = std::begin(cmd_list);

        for (; _state_pause_it != std::end(cmd_list); ++_state_pause_it) {
          auto &cmd = *_state_pause_it;

          // Skip empty commands
          if (cmd.undo_cmd.empty()) {
            continue;
          }

          boost::filesystem::path working_dir = app_working_dir.empty() ?
                                                  find_working_directory(cmd.undo_cmd, _env) :
                                                  boost::filesystem::path(app_working_dir);
          BOOST_LOG(info) << "Executing Pause Cmd: ["sv << cmd.undo_cmd << "] elevated: " << cmd.elevated;
          auto child = platf::run_command(cmd.elevated, true, cmd.undo_cmd, working_dir, _env, nullptr, ec, nullptr);

          if (ec) {
            BOOST_LOG(error) << "Couldn't run ["sv << cmd.undo_cmd << "]: System: "sv << ec.message();
            break;
          }

          child.wait();

          auto ret = child.exit_code();
          if (ret != 0 && ec != std::errc::permission_denied) {
            BOOST_LOG(error) << '[' << cmd.undo_cmd << "] failed with code ["sv << ret << ']';
            break;
          }
        }
      });

      exec_thread.detach();
    }

#if defined HERMES_TRAY && HERMES_TRAY >= 1
    system_tray::update_tray_pausing(proc::proc.get_last_run_app_name());
#endif
  }

  void proc_t::terminate(bool immediate, bool needs_refresh) {
    std::error_code ec;
    placebo = false;

    // Put back the touch and pen binding a physical-monitor session made.
    VDISPLAY::endPhysicalOutputSession();

    if (!immediate) {
      terminate_process_group(_process, _process_group, _app.exit_timeout);
    }

    _process = boost::process::v1::child();
    _process_group = boost::process::v1::group();

    _env["APOLLO_APP_STATUS"] = "TERMINATING";

    for (; _app_prep_it != _app_prep_begin; --_app_prep_it) {
      auto &cmd = *(_app_prep_it - 1);

      if (cmd.undo_cmd.empty()) {
        continue;
      }

      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(cmd.undo_cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      BOOST_LOG(info) << "Executing Undo Cmd: ["sv << cmd.undo_cmd << ']';
      boost::process::v1::group undo_group;
      auto child = platf::run_command(cmd.elevated, true, cmd.undo_cmd, working_dir, _env, _pipe.get(), ec, &undo_group);

      if (ec) {
        BOOST_LOG(warning) << "Undo command could not start: "sv << ec.message();
        continue;
      }

      finish_undo_command(child, undo_group, _app.exit_timeout);
    }

    // After the undo commands, which may still talk to them (Steam's
    // steam://close/bigpicture). A command that handed its work to a program
    // already running, such as a Steam the user opened, has left its scope
    // empty and gone; only what Hermes started is stopped.
    if (!_detached_units.empty()) {
      if (const auto systemctl = find_program("systemctl"); !systemctl.empty()) {
        const auto timeout = std::max(_app.exit_timeout, std::chrono::seconds {15});
        for (const auto &unit : _detached_units) {
          BOOST_LOG(info) << "Stopping "sv << unit << ", what this app's detached commands started"sv;
          run_program({systemctl, "--user", "--quiet", "stop", unit}, timeout + 10s);
        }
      }
      _detached_units.clear();
    }

    _pipe.reset();

    // Undo this app's frame limit, newest first, so a variable set twice ends
    // with the value it had before either.
    for (auto it = _frame_limit_restore.rbegin(); it != _frame_limit_restore.rend(); ++it) {
      if (it->second) {
        _env[it->first] = *it->second;
      } else {
        _env.erase(it->first);
      }
    }
    _frame_limit_restore.clear();

    if (std::exchange(_reopen_desktop_steam, false)) {
      std::vector<std::string> environment;
      for (const char *name : {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS"}) {
        if (const auto variable = _env.find(name); variable != _env.end()) {
          environment.push_back(std::string {name} + '=' + variable->to_string());
        }
      }
      reopen_desktop_steam(std::move(environment), _desktop_steam_flatpak);
    }

    bool has_run = _app_id > 0;

    // Revert HDR state
    if (has_run && !mode_changed_display.empty()) {
      if (VDISPLAY::setDisplayHDRByName(mode_changed_display.c_str(), initial_hdr)) {
        BOOST_LOG(info) << "HDR reverted for display " << mode_changed_display;
      } else {
        BOOST_LOG(info) << "HDR revert failed for display " << mode_changed_display;
      }
    }

    bool used_virtual_display = vDisplayDriverStatus == VDISPLAY::DRIVER_STATUS::OK && _launch_session && _launch_session->virtual_display;
    const bool session_scoped_virtual_display =
      used_virtual_display && _launch_session->session_scoped_virtual_display;
    if (used_virtual_display && !session_scoped_virtual_display) {
      // Unconditionally: exclusive mode is also reachable per app, through the
      // app's virtual-display-layout, and those sessions have to give the
      // monitors back too. The call knows whether it took them.
      VDISPLAY::restoreExclusiveVirtualDisplay();
      if (VDISPLAY::removeVirtualDisplay(_launch_session->display_guid)) {
        BOOST_LOG(info) << "Virtual Display removed successfully";
      } else if (this->virtual_display) {
        BOOST_LOG(warning) << "Virtual Display remove failed";
      } else {
        BOOST_LOG(warning) << "Virtual Display remove failed, but it seems it was not created correctly either.";
      }
    } else if (session_scoped_virtual_display) {
      BOOST_LOG(debug) << "Session-scoped virtual display cleanup is owned by the streaming session.";
    }

    // Only now are the monitors on their way back - on KWin it is removing the
    // virtual display that re-enables them - so this is the earliest the sink
    // that left with them can be restored. The release does the waiting itself
    // and returns straight away; a no-op when nothing was held.
    audio::release_host_sink();

    // Only show the Stopped notification if we actually have an app to stop
    // Since terminate() is always run when a new app has started
    if (proc::proc.get_last_run_app_name().length() > 0 && has_run) {
      if (used_virtual_display) {
        display_device::reset_persistence();
      } else {
        display_device::revert_configuration();
      }

#if defined HERMES_TRAY && HERMES_TRAY >= 1
      system_tray::update_tray_stopped(proc::proc.get_last_run_app_name());
#endif
    }

    // Load the configured output_name first
    // to prevent the value being write to empty when the initial terminate happens
    if (!has_run && initial_display.empty()) {
      initial_display = config::video.output_name;
    } else {
      // Restore output name to its original value
      config::video.output_name = initial_display;
    }

    _app_id = -1;
    _app_name.clear();
    _app = {};
    display_name.clear();
    initial_display.clear();
    mode_changed_display.clear();
    _env.erase("HERMES_INPUT_STATE_FILE");
    _launch_session.reset();
    virtual_display = false;
    allow_client_commands = false;

    if (_saved_input_config) {
      config::input = *_saved_input_config;
      _saved_input_config.reset();
    }

    if (needs_refresh) {
      refresh(config::stream.file_apps, false);
    }
  }

  const std::vector<ctx_t> &proc_t::get_apps() const {
    return _apps;
  }

  std::vector<ctx_t> &proc_t::get_apps() {
    return _apps;
  }

  // Gets application image from application list.
  // Returns image from assets directory if found there.
  // Returns default image if image configuration is not set.
  // Returns http content-type header compatible image type.
  std::string proc_t::get_app_image(int app_id) {
    auto iter = std::find_if(_apps.begin(), _apps.end(), [&app_id](const auto app) {
      return app.id == std::to_string(app_id);
    });
    auto app_image_path = iter == _apps.end() ? std::string() : iter->image_path;

    return validate_app_image_path(app_image_path);
  }

  std::string proc_t::get_last_run_app_name() {
    return _app_name;
  }

  std::string proc_t::get_running_app_uuid() {
    return _app.uuid;
  }

  boost::process::environment proc_t::get_env() {
    return _env;
  }

  proc_t::~proc_t() {
    // It's not safe to call terminate() here because our proc_t is a static variable
    // that may be destroyed after the Boost loggers have been destroyed. Instead,
    // we return a deinit_t to main() to handle termination when we're exiting.
    // Once we reach this point here, termination must have already happened.
    assert(!placebo);
    assert(!_process.running());
  }

  std::string_view::iterator find_match(std::string_view::iterator begin, std::string_view::iterator end) {
    int stack = 0;

    --begin;
    do {
      ++begin;
      switch (*begin) {
        case '(':
          ++stack;
          break;
        case ')':
          --stack;
      }
    } while (begin != end && stack != 0);

    if (begin == end) {
      throw std::out_of_range("Missing closing bracket \')\'");
    }
    return begin;
  }

  std::string parse_env_val(boost::process::v1::native_environment &env, const std::string_view &val_raw) {
    auto pos = std::begin(val_raw);
    auto dollar = std::find(pos, std::end(val_raw), '$');

    std::stringstream ss;

    while (dollar != std::end(val_raw)) {
      auto next = dollar + 1;
      if (next != std::end(val_raw)) {
        switch (*next) {
          case '(':
            {
              ss.write(pos, (dollar - pos));
              auto var_begin = next + 1;
              auto var_end = find_match(next, std::end(val_raw));
              auto var_name = std::string {var_begin, var_end};


              ss << env[var_name].to_string();

              pos = var_end + 1;
              next = var_end;

              break;
            }
          case '$':
            ss.write(pos, (next - pos));
            pos = next + 1;
            ++next;
            break;
        }

        dollar = std::find(next, std::end(val_raw), '$');
      } else {
        dollar = next;
      }
    }

    ss.write(pos, (dollar - pos));

    return ss.str();
  }

  std::string validate_app_image_path(std::string app_image_path) {
    if (app_image_path.empty()) {
      return DEFAULT_APP_IMAGE_PATH;
    }

    // get the image extension and convert it to lowercase
    auto image_extension = std::filesystem::path(app_image_path).extension().string();
    boost::to_lower(image_extension);

    // return the default box image if extension is not "png"
    if (image_extension != ".png") {
      return DEFAULT_APP_IMAGE_PATH;
    }

    // check if image is in assets directory
    // An unreadable path falls through to the checks below instead of throwing.
    std::error_code code;
    auto full_image_path = std::filesystem::path(HERMES_ASSETS_DIR) / app_image_path;
    if (std::filesystem::exists(full_image_path, code)) {
      return full_image_path.string();
    } else if (app_image_path == "./assets/steam.png") {
      // handle old default steam image definition
      return HERMES_ASSETS_DIR "/steam.png";
    }

    // check if specified image exists
    if (!std::filesystem::exists(app_image_path, code)) {
      // return default box image if image does not exist
      BOOST_LOG(warning) << "Couldn't find app image at path ["sv << app_image_path << ']';
      return DEFAULT_APP_IMAGE_PATH;
    }

    // image is a png, and not in assets directory
    // return only "content-type" http header compatible image type
    return app_image_path;
  }

  std::optional<std::string> calculate_sha256(const std::string &filename) {
    crypto::md_ctx_t ctx {EVP_MD_CTX_create()};
    if (!ctx) {
      return std::nullopt;
    }

    if (!EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr)) {
      return std::nullopt;
    }

    // Read file and update calculated SHA
    char buf[1024 * 16];
    std::ifstream file(filename, std::ifstream::binary);
    while (file.good()) {
      file.read(buf, sizeof(buf));
      if (!EVP_DigestUpdate(ctx.get(), buf, file.gcount())) {
        return std::nullopt;
      }
    }
    file.close();

    unsigned char result[SHA256_DIGEST_LENGTH];
    if (!EVP_DigestFinal_ex(ctx.get(), result, nullptr)) {
      return std::nullopt;
    }

    // Transform byte-array to string
    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    for (const auto &byte : result) {
      ss << std::setw(2) << (int) byte;
    }
    return ss.str();
  }

  uint32_t calculate_crc32(const std::string &input) {
    boost::crc_32_type result;
    result.process_bytes(input.data(), input.length());
    return result.checksum();
  }

  std::tuple<std::string, std::string> calculate_app_id(const std::string &app_name, std::string app_image_path, int index) {
    // Generate id by hashing name with image data if present
    std::vector<std::string> to_hash;
    to_hash.push_back(app_name);
    auto file_path = validate_app_image_path(app_image_path);
    if (file_path != DEFAULT_APP_IMAGE_PATH) {
      auto file_hash = calculate_sha256(file_path);
      if (file_hash) {
        to_hash.push_back(file_hash.value());
      } else {
        // Fallback to just hashing image path
        to_hash.push_back(file_path);
      }
    }

    // Create combined strings for hash
    std::stringstream ss;
    for_each(to_hash.begin(), to_hash.end(), [&ss](const std::string &s) {
      ss << s;
    });
    auto input_no_index = ss.str();
    ss << index;
    auto input_with_index = ss.str();

    // CRC32 then truncate to signed 32-bit range due to client limitations
    auto id_no_index = std::to_string(abs((int32_t) calculate_crc32(input_no_index)));
    auto id_with_index = std::to_string(abs((int32_t) calculate_crc32(input_with_index)));

    return std::make_tuple(id_no_index, id_with_index);
  }

  /**
   * @brief Migrate the applications stored in the file tree by merging in a new app.
   *
   * This function updates the application entries in *fileTree_p* using the data in *inputTree_p*.
   * If an app in the file tree does not have a UUID, one is generated and inserted.
   * If an app with the same UUID as the new app is found, it is replaced.
   * Additionally, empty keys (such as "prep-cmd" or "detached") and keys no longer needed ("launching", "index")
   * are removed from the input.
   *
   * Legacy versions of Sunshine/Apollo stored boolean and integer values as strings.
   * The following keys are converted:
   *   - Boolean keys: "exclude-global-prep-cmd", "elevated", "auto-detach", "wait-all",
   *                     "use-app-identity", "per-client-app-identity", "virtual-display"
   *   - Integer keys: "exit-timeout"
   *
   * A migration version is stored in the file tree (under "version") so that future changes can be applied.
   *
   * @param fileTree_p Pointer to the JSON object representing the file tree.
   * @param inputTree_p Pointer to the JSON object representing the new app.
   */
  void migrate_apps(nlohmann::json* fileTree_p, nlohmann::json* inputTree_p) {
    std::string new_app_uuid;

    if (inputTree_p) {
      // If the input contains a non-empty "uuid", use it; otherwise generate one.
      if (inputTree_p->contains("uuid") && !(*inputTree_p)["uuid"].get<std::string>().empty()) {
        new_app_uuid = (*inputTree_p)["uuid"].get<std::string>();
      } else {
        new_app_uuid = uuid_util::uuid_t::generate().string();
        (*inputTree_p)["uuid"] = new_app_uuid;
      }

      // Remove "prep-cmd" if empty.
      if (inputTree_p->contains("prep-cmd") && (*inputTree_p)["prep-cmd"].empty()) {
        inputTree_p->erase("prep-cmd");
      }

      // Remove "detached" if empty.
      if (inputTree_p->contains("detached") && (*inputTree_p)["detached"].empty()) {
        inputTree_p->erase("detached");
      }

      // Remove keys that are no longer needed.
      inputTree_p->erase("launching");
      inputTree_p->erase("index");
    }

    // Get the current apps array; if it doesn't exist, create one.
    nlohmann::json newApps = nlohmann::json::array();
    if (fileTree_p->contains("apps") && (*fileTree_p)["apps"].is_array()) {
      for (auto &app : (*fileTree_p)["apps"]) {
        // For apps without a UUID, generate one and remove "launching".
        if (!app.contains("uuid") || app["uuid"].get<std::string>().empty()) {
          app["uuid"] = uuid_util::uuid_t::generate().string();
          app.erase("launching");
          newApps.push_back(std::move(app));
        } else {
          // If an app with the same UUID as the new app is found, replace it.
          if (!new_app_uuid.empty() && app["uuid"].get<std::string>() == new_app_uuid) {
            newApps.push_back(*inputTree_p);
            new_app_uuid.clear();
          } else {
            newApps.push_back(std::move(app));
          }
        }
      }
    }
    // If the new app's UUID has not been merged yet, add it.
    if (!new_app_uuid.empty() && inputTree_p) {
      newApps.push_back(*inputTree_p);
    }
    (*fileTree_p)["apps"] = newApps;
  }

  void migration_v2(nlohmann::json& fileTree) {
    static const int this_version = 2;
    // Determine the current migration version (default to 1 if not present).
    int file_version = 1;
    if (fileTree.contains("version")) {
      try {
        file_version = fileTree["version"].get<int>();
      } catch (const std::exception& e) {
        BOOST_LOG(info) << "Cannot parse apps.json version, treating as v1: " << e.what();
      }
    }

    // If the version is less than this_version, perform legacy conversion.
    if (file_version < this_version) {
      BOOST_LOG(info) << "Migrating app list from v1 to v2...";
      migrate_apps(&fileTree, nullptr);

      // List of keys to convert to booleans.
      std::vector<std::string> boolean_keys = {
        "allow-client-commands",
        "exclude-global-prep-cmd",
        "elevated",
        "auto-detach",
        "wait-all",
        "use-app-identity",
        "per-client-app-identity",
        "virtual-display",
        "force-virtual-display",
        "force-scale-factor"
      };

      // List of keys to convert to integers.
      std::vector<std::string> integer_keys = {
        "exit-timeout",
        "scale-factor"
      };

      // Walk through each app and convert legacy string values.
      for (auto &app : fileTree["apps"]) {
        for (const auto &key : boolean_keys) {
          if (app.contains(key)) {
            auto& _key = app[key];
            if (_key.is_string()) {
              std::string s = _key.get<std::string>();
              std::transform(s.begin(), s.end(), s.begin(), ::tolower);  // Normalize to lowercase for comparison
              _key = (s == "true" || s == "on" || s == "yes");
            } else if (_key.is_array()) {
              // Check if the array contains at least one item and interpret the first element
              if (!_key.empty() && _key[0].is_string()) {
                std::string first = _key[0].get<std::string>();
                std::transform(first.begin(), first.end(), first.begin(), ::tolower);  // Normalize
                if (first == "on" || first == "true" || first == "yes") {
                  _key = true;
                } else if (first == "off" || first == "false" || first == "no") {
                  _key = false;
                } else {
                  _key = false;  // Default for unknown values
                }
              } else {
                _key = false;  // Treat empty arrays or non-string first elements as false
              }
            } else {
              // Fallback: Treat truthy/falsey cases
              if (_key.is_boolean()) {
                // Leave booleans as they are
              } else if (_key.is_number()) {
                _key = (_key.get<double>() != 0);  // Non-zero numbers are truthy
              } else if (_key.is_null()) {
                _key = false;  // Null is false
              } else {
                _key = !_key.empty();  // Non-empty objects/arrays are truthy, empty ones are falsey
              }
            }
          }
        }

        for (const auto &key : integer_keys) {
          if (app.contains(key) && app[key].is_string()) {
            std::string s = app[key].get<std::string>();
            app[key] = std::stoi(s);
          }
        }

        // For each entry in the "prep-cmd" array, convert "elevated" if necessary.
        if (app.contains("prep-cmd") && app["prep-cmd"].is_array()) {
          for (auto &prep : app["prep-cmd"]) {
            if (prep.contains("elevated") && prep["elevated"].is_string()) {
              std::string s = prep["elevated"].get<std::string>();
              prep["elevated"] = (s == "true");
            }
          }
        }
      }

      // Update migration version to this_version.
      fileTree["version"] = this_version;

      BOOST_LOG(info) << "Migrated app list from v1 to v2.";
    }
  }

  /**
   * v3: gamescope launcher entries now carry an explicit
   * virtual-display-layout. Entries created before the field existed ran with
   * the v0.5.0 "extend" placement, which left a nested Gamescope on the
   * physical monitor and an empty virtual display in the stream. Pin existing
   * launcher entries to "mirror" (the pre-0.5.0 clone behaviour) unless the
   * user already set a layout themselves.
   */
  void migration_v3(nlohmann::json& fileTree) {
    static const int this_version = 3;

    if (fileTree.contains("apps") && fileTree["apps"].is_array()) {
      for (auto &app : fileTree["apps"]) {
        if (!app.is_object() || app.contains("virtual-display-layout")) {
          continue;
        }

        const std::string cmd = app.value("cmd", "");
        std::string first_token;
        std::istringstream tokens {cmd};
        tokens >> first_token;

        bool is_launcher = first_token == "hermes-gamescope-launch" ||
                           first_token == "apollo-gamescope-launch";
        if (!is_launcher &&
            app.value("name", "") == "Gamescope Steam Session" &&
            cmd.find("gamescope-launch") != std::string::npos) {
          is_launcher = true;
        }

        if (is_launcher) {
          app["virtual-display-layout"] = "mirror";
          BOOST_LOG(info) << "Migrating app '" << app.value("name", cmd)
                          << "': gamescope launcher now uses the mirror virtual-display layout.";
        }
      }
    }

    fileTree["version"] = this_version;
  }

  /**
   * v5: the Detached Desktop and Detached Steam entries, added once to an
   * existing list as they are to a new one: each after the host entry it is
   * the detached counterpart of, or at the end. An entry the user deleted
   * stays deleted, since this runs once.
   */
  void migration_v5(nlohmann::json& fileTree) {
    static const int this_version = 5;
    if (!fileTree.contains("apps") || !fileTree["apps"].is_array()) {
      fileTree["apps"] = nlohmann::json::array();
    }
    auto &apps = fileTree["apps"];
    const auto add = [&](const char *uuid, const char *after, nlohmann::json entry) {
      for (const auto &app : apps) {
        if (app.is_object() && app.value("uuid", "") == uuid) {
          return;
        }
      }
      entry["uuid"] = uuid;
      auto position = apps.end();
      for (auto it = apps.begin(); it != apps.end(); ++it) {
        if (it->is_object() && it->value("name", "") == after) {
          position = std::next(it);
          break;
        }
      }
      BOOST_LOG(info) << "Adding app '" << entry.value("name", "") << "'.";
      apps.insert(position, std::move(entry));
    };
    add(DETACHED_DESKTOP_UUID, "Desktop", {
      {"name", "Detached Desktop"},
      {"image-path", "detached-desktop.png"},
      {"session-type", "desktop"},
      {"allow-client-commands", false},
    });
    add(DETACHED_STEAM_UUID, "Steam Big Picture", {
      {"name", "Detached Steam"},
      {"image-path", "detached-steam.png"},
      {"session-type", "desktop"},
      {"cmd", "steam steam://open/bigpicture"},
      {"allow-client-commands", false},
    });
    fileTree["version"] = this_version;
  }

  /**
   * v6: covers that tell Hermes' default apps apart. Desktop and Low Res
   * Desktop, or Steam Big Picture and the Gamescope Steam Session, looked the
   * same in a client's app list. Only an entry still exactly as Hermes
   * shipped it - its name and the cover it came with - gets the new cover.
   */
  void migration_v6(nlohmann::json& fileTree) {
    static const int this_version = 6;
    if (fileTree.contains("apps") && fileTree["apps"].is_array()) {
      static const std::array<std::array<const char *, 3>, 3> covers {{
        {"Low Res Desktop", "desktop.png", "desktop-low-res.png"},
        {"Steam Big Picture", "steam.png", "steam-big-picture.png"},
        {"Gamescope Steam Session", "steam.png", "steam-gamescope.png"},
      }};
      for (auto &app : fileTree["apps"]) {
        if (!app.is_object()) {
          continue;
        }
        for (const auto &[name, old_cover, cover] : covers) {
          if (app.value("name", "") == name && app.value("image-path", "") == old_cover) {
            app["image-path"] = cover;
            BOOST_LOG(info) << "Giving app '" << name << "' the cover " << cover << '.';
          }
        }
      }
    }
    fileTree["version"] = this_version;
  }

  /**
   * v7: session-type became isolation-method, named after what each value runs;
   * "shared" never was a way to isolate, so it became the host-session flag.
   * Hermes' own entries lose "Detached" from their names unless the user renamed them.
   */
  void migration_v7(nlohmann::json& fileTree) {
    static const int this_version = 7;

    if (fileTree.contains("apps") && fileTree["apps"].is_array()) {
      static const std::map<std::string, std::string> methods {
        {"application", "gamescope"},
        {"desktop", "kwin_virtual"},
      };
      static const std::map<std::string, std::string> names {
        {"Detached Desktop", "Desktop (KWin virtual)"},
        {"Detached Steam", "Steam (KWin virtual)"},
      };
      for (auto &app : fileTree["apps"]) {
        if (!app.is_object()) {
          continue;
        }
        const auto method = methods.find(app.value("session-type", ""));
        if (method != methods.end() && !app.contains("isolation-method")) {
          app["isolation-method"] = method->second;
        }
        if (app.value("session-type", "") == "shared") {
          app["host-session"] = true;
        }
        app.erase("session-type");

        const auto name = names.find(app.value("name", ""));
        const auto uuid = app.value("uuid", "");
        if (name != names.end() && (uuid == DETACHED_DESKTOP_UUID || uuid == DETACHED_STEAM_UUID)) {
          app["name"] = name->second;
        }
      }
    }

    fileTree["version"] = this_version;
  }

  void migrate(nlohmann::json& fileTree, const std::string& fileName, bool persist = true) {
    int file_version = 0;
    if (fileTree.contains("version")) {
      file_version = fileTree["version"].get<int>();
    }

    bool changed = false;
    if (file_version < 2) {
      migration_v2(fileTree);
      changed = true;
    }
    if (file_version < 3) {
      migration_v3(fileTree);
      changed = true;
    }
    if (file_version < 5) {
      migration_v5(fileTree);
      changed = true;
    }
    if (file_version < 6) {
      migration_v6(fileTree);
      changed = true;
    }
    if (file_version < 7) {
      migration_v7(fileTree);
      changed = true;
    }
    if (changed && persist) {
      file_handler::write_file(fileName.c_str(), fileTree.dump(4));
    }
  }

  std::optional<proc::proc_t> parse(const std::string &file_name, bool fallback_on_failure) {

    // Prepare environment variables.
    auto this_env = boost::this_process::environment();

    std::set<std::string> ids;
    std::vector<proc::ctx_t> apps;
    int i = 0;

    size_t fail_count = 0;
    // Whether every app in the file was loaded. A retry re-migrates from
    // scratch in memory only and never writes the file: a from-scratch
    // migration can add back entries the user removed (migration_v5 inserts
    // the detached apps when they're missing).
    bool loaded = false;
    do {
      // Read the JSON file into a tree.
      nlohmann::json tree;
      try {
        std::string content = file_handler::read_file(file_name.c_str());
        tree = nlohmann::json::parse(content);
      } catch (const std::exception& e) {
        BOOST_LOG(warning) << "Couldn't read apps.json properly! Apps will not be loaded."sv;
        break;
      }

      try {
        migrate(tree, file_name);

        if (tree.contains("env") && tree["env"].is_object()) {
          for (auto &item : tree["env"].items()) {
            this_env[item.key()] = parse_env_val(this_env, item.value().get<std::string>());
          }
        }

        // Ensure the "apps" array exists.
        if (!tree.contains("apps") || !tree["apps"].is_array()) {
          BOOST_LOG(warning) << "No apps were defined in apps.json!!!"sv;
          break;
        }

        // Iterate over each application in the "apps" array.
        for (auto &app_node : tree["apps"]) {
          proc::ctx_t ctx;
          ctx.idx = std::to_string(i);
          ctx.uuid = app_node.at("uuid");
          // Hermes' own detached entries exist only with independent sessions,
          // which are what makes a desktop detached.
          if ((ctx.uuid == DETACHED_DESKTOP_UUID || ctx.uuid == DETACHED_STEAM_UUID) &&
              (!config::video.hermes_kms_isolated_sessions || config::video.virtual_display_backend != "hermes_kms")) {
            continue;
          }

          // Build the list of preparation commands.
          std::vector<proc::cmd_t> prep_cmds;
          bool exclude_global_prep = app_node.value("exclude-global-prep-cmd", false);
          if (!exclude_global_prep) {
            prep_cmds.reserve(config::sunshine.prep_cmds.size());
            for (auto &prep_cmd : config::sunshine.prep_cmds) {
              auto do_cmd = parse_env_val(this_env, prep_cmd.do_cmd);
              auto undo_cmd = parse_env_val(this_env, prep_cmd.undo_cmd);
              prep_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(prep_cmd.elevated)
              );
            }
          }
          if (app_node.contains("prep-cmd") && app_node["prep-cmd"].is_array()) {
            for (auto &prep_node : app_node["prep-cmd"]) {
              std::string do_cmd = parse_env_val(this_env, prep_node.value("do", ""));
              std::string undo_cmd = parse_env_val(this_env, prep_node.value("undo", ""));
              bool elevated = prep_node.value("elevated", false);
              prep_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(elevated)
              );
            }
          }

          // Build the list of pause/resume commands.
          std::vector<proc::cmd_t> state_cmds;
          bool exclude_global_state_cmds = app_node.value("exclude-global-state-cmd", false);
          if (!exclude_global_state_cmds) {
            state_cmds.reserve(config::sunshine.state_cmds.size());
            for (auto &state_cmd : config::sunshine.state_cmds) {
              auto do_cmd = parse_env_val(this_env, state_cmd.do_cmd);
              auto undo_cmd = parse_env_val(this_env, state_cmd.undo_cmd);
              state_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(state_cmd.elevated)
              );
            }
          }
          if (app_node.contains("state-cmd") && app_node["state-cmd"].is_array()) {
            for (auto &prep_node : app_node["state-cmd"]) {
              std::string do_cmd = parse_env_val(this_env, prep_node.value("do", ""));
              std::string undo_cmd = parse_env_val(this_env, prep_node.value("undo", ""));
              bool elevated = prep_node.value("elevated", false);
              state_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(elevated)
              );
            }
          }

          // Build the list of detached commands.
          std::vector<std::string> detached;
          if (app_node.contains("detached") && app_node["detached"].is_array()) {
            for (auto &detached_val : app_node["detached"]) {
              detached.emplace_back(parse_env_val(this_env, detached_val.get<std::string>()));
            }
          }

          // Process other fields.
          if (app_node.contains("output"))
            ctx.output = parse_env_val(this_env, app_node.value("output", ""));
          std::string name = parse_env_val(this_env, app_node.value("name", ""));
          if (app_node.contains("cmd"))
            ctx.cmd = parse_env_val(this_env, app_node.value("cmd", ""));
          if (app_node.contains("working-dir")) {
            ctx.working_dir = parse_env_val(this_env, app_node.value("working-dir", ""));
          }
          if (app_node.contains("image-path"))
            ctx.image_path = parse_env_val(this_env, app_node.value("image-path", ""));

          ctx.elevated = app_node.value("elevated", false);
          ctx.auto_detach = app_node.value("auto-detach", true);
          ctx.wait_all = app_node.value("wait-all", true);
          ctx.exit_timeout = std::chrono::seconds { app_node.value("exit-timeout", 5) };
          ctx.virtual_display = app_node.value("virtual-display", false);
          ctx.force_virtual_display = app_node.value("force-virtual-display", false);
          ctx.force_scale_factor = app_node.value("force-scale-factor", false);
          ctx.scale_factor = app_node.value("scale-factor", 100);
          ctx.use_app_identity = app_node.value("use-app-identity", false);
          ctx.per_client_app_identity = app_node.value("per-client-app-identity", false);
          ctx.allow_client_commands = app_node.value("allow-client-commands", true);
          ctx.terminate_on_pause = app_node.value("terminate-on-pause", false);
          ctx.unlock_host_session = app_node.value("unlock-host-session", false);
          ctx.stop_detached = app_node.value("stop-detached", true);
          ctx.limit_fps = app_node.value("limit-fps", false);
          ctx.dolby_vision_game = app_node.value("dolby-vision-game", false);
          ctx.game_hdr_mapping = app_node.value("game-hdr-mapping", false);
          ctx.isolation_method = app_node.value("isolation-method", "default");
          if (ctx.isolation_method != "default" &&
              ctx.isolation_method != "gamescope" &&
              ctx.isolation_method != "kwin_virtual") {
            BOOST_LOG(warning) << "Unknown isolation-method '" << ctx.isolation_method
                               << "' for app " << name << "; using the global setting.";
            ctx.isolation_method = "default";
          }
          ctx.host_session = app_node.value("host-session", false);
          {
            // Accepted as a number or a numeric string, the way an edited
            // apps.json tends to hold it; anything else means the default.
            int first_frame_timeout = 0;
            if (const auto it = app_node.find("first-frame-timeout"); it != app_node.end()) {
              if (it->is_number_integer()) {
                first_frame_timeout = it->get<int>();
              } else if (it->is_string()) {
                try {
                  first_frame_timeout = std::stoi(it->get<std::string>());
                } catch (const std::exception &) {
                  first_frame_timeout = 0;
                }
              }
            }
            if (first_frame_timeout < 0) {
              BOOST_LOG(warning) << "Negative first-frame-timeout for app " << name << "; using the default.";
            }
            ctx.first_frame_timeout = std::chrono::seconds {std::clamp(first_frame_timeout, 0, 600)};
          }
          ctx.virtual_display_layout = app_node.value("virtual-display-layout", "auto");
          if (ctx.virtual_display_layout != "auto" &&
              ctx.virtual_display_layout != "extend" &&
              ctx.virtual_display_layout != "primary" &&
              ctx.virtual_display_layout != "detached" &&
              ctx.virtual_display_layout != "mirror" &&
              ctx.virtual_display_layout != "exclusive") {
            BOOST_LOG(warning) << "Unknown virtual-display-layout '" << ctx.virtual_display_layout
                               << "' for app " << name << "; using auto.";
            ctx.virtual_display_layout = "auto";
          }
          auto mode = [&](const char *key) {
            std::string value = "auto";
            if (const auto it = app_node.find(key); it != app_node.end()) {
              // A boolean is how an earlier build of this branch stored
              // gamescope-steam-mode.
              value = it->is_boolean() ? (it->get<bool>() ? "on" : "off") :
                      it->is_string()  ? it->get<std::string>() :
                                         std::string {"auto"};
            }
            if (value != "auto" && value != "on" && value != "off") {
              BOOST_LOG(warning) << "Unknown " << key << " '" << value << "' for app " << name << "; using auto.";
              value = "auto";
            }
            return value;
          };
          ctx.gamescope_steam_mode = mode("gamescope-steam-mode");
          ctx.isolate_devices = mode("isolate-devices");
          ctx.isolate_sound = mode("isolate-sound");
          ctx.stop_desktop_steam = mode("stop-desktop-steam");
          ctx.gamescope_args = parse_env_val(this_env, app_node.value("gamescope-args", ""));
          ctx.gamepad = app_node.value("gamepad", "");

          // Calculate a unique application id.
          auto possible_ids = calculate_app_id(name, ctx.image_path, i++);
          if (ids.count(std::get<0>(possible_ids)) == 0) {
            ctx.id = std::get<0>(possible_ids);
          } else {
            ctx.id = std::get<1>(possible_ids);
          }
          ids.insert(ctx.id);

          ctx.name = std::move(name);
          ctx.prep_cmds = std::move(prep_cmds);
          ctx.state_cmds = std::move(state_cmds);
          ctx.detached = std::move(detached);

          apps.emplace_back(std::move(ctx));
        }

        fail_count = 0;
        loaded = true;
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Error happened during app loading: "sv << e.what();

        fail_count += 1;

        if (fail_count >= 3) {
          // No hope for recovering
          BOOST_LOG(warning) << "Couldn't parse/migrate apps.json properly! Apps will not be loaded."sv;
          break;
        }

        BOOST_LOG(warning) << "App format is still invalid! Trying to re-migrate the app list..."sv;

        // Always try migrating from scratch when error happened
        tree["version"] = 0;

        try {
          migrate(tree, file_name, false);
        } catch (std::exception &e) {
          BOOST_LOG(error) << "Error happened during migration: "sv << e.what();
          break;
        }

        this_env = boost::this_process::environment();
        ids.clear();
        apps.clear();
        i = 0;

        continue;
      }

      break;
    } while (fail_count < 3);

    if (!loaded && !fallback_on_failure) {
      // A reload that fails must not replace a working list with a fallback
      // (or with nothing but the built-in entries).
      BOOST_LOG(warning) << "Keeping the current application list: "sv << file_name << " could not be loaded"sv;
      return std::nullopt;
    }

    if (fail_count > 0) {
      BOOST_LOG(warning) << "No applications configured, adding fallback Desktop entry.";
      proc::ctx_t ctx;
      ctx.idx = std::to_string(i);
      ctx.uuid = FALLBACK_DESKTOP_UUID; // Placeholder UUID
      ctx.name = "Desktop (fallback)";
      ctx.image_path = parse_env_val(this_env, "desktop-alt.png");
      ctx.virtual_display = false;
      ctx.scale_factor = 100;
      ctx.use_app_identity = false;
      ctx.per_client_app_identity = false;
      ctx.allow_client_commands = false;
      ctx.terminate_on_pause = false;
      ctx.unlock_host_session = false;
      ctx.isolation_method = "default";

      ctx.elevated = false;
      ctx.auto_detach = true;
      ctx.wait_all = false; // Desktop doesn't have a specific command to wait for
      ctx.exit_timeout = 5s;

      // Calculate unique ID
      auto possible_ids = calculate_app_id(ctx.name, ctx.image_path, i++);
      if (ids.count(std::get<0>(possible_ids)) == 0) {
        // Avoid using index to generate id if possible
        ctx.id = std::get<0>(possible_ids);
      } else {
        // Fallback to include index on collision
        ctx.id = std::get<1>(possible_ids);
      }
      ids.insert(ctx.id);

      apps.emplace_back(std::move(ctx));
    }

    // Virtual Display entry

    if (config::input.enable_input_only_mode) {
      // Input Only entry
      {
        proc::ctx_t ctx;
        ctx.idx = std::to_string(i);
        ctx.uuid = REMOTE_INPUT_UUID;
        ctx.name = "Remote Input";
        ctx.image_path = parse_env_val(this_env, "input_only.png");
        ctx.virtual_display = false;
        ctx.scale_factor = 100;
        ctx.use_app_identity = false;
        ctx.per_client_app_identity = false;
        ctx.allow_client_commands = false;
        ctx.terminate_on_pause = true; // There's no need to keep an active input only session ongoing
        ctx.unlock_host_session = false;
        ctx.host_session = true;

        ctx.elevated = false;
        ctx.auto_detach = true;
        ctx.wait_all = true;
        ctx.exit_timeout = 5s;

        auto possible_ids = calculate_app_id(ctx.name, ctx.image_path, i++);
        if (ids.count(std::get<0>(possible_ids)) == 0) {
          // Avoid using index to generate id if possible
          ctx.id = std::get<0>(possible_ids);
        }
        else {
          // Fallback to include index on collision
          ctx.id = std::get<1>(possible_ids);
        }
        ids.insert(ctx.id);

        input_only_app_id_str = ctx.id;
        input_only_app_id = util::from_view(ctx.id);

        apps.emplace_back(std::move(ctx));
      }

      // Terminate entry
      {
        proc::ctx_t ctx;
        ctx.idx = std::to_string(i);
        ctx.uuid = TERMINATE_APP_UUID;
        ctx.name = "Terminate";
        ctx.image_path = parse_env_val(this_env, "terminate.png");
        ctx.virtual_display = false;
        ctx.scale_factor = 100;
        ctx.use_app_identity = false;
        ctx.per_client_app_identity = false;
        ctx.allow_client_commands = false;
        ctx.terminate_on_pause = false;
        ctx.unlock_host_session = false;
        ctx.host_session = true;

        ctx.elevated = false;
        ctx.auto_detach = true;
        ctx.wait_all = true;
        ctx.exit_timeout = 5s;

        auto possible_ids = calculate_app_id(ctx.name, ctx.image_path, i++);
        if (ids.count(std::get<0>(possible_ids)) == 0) {
          // Avoid using index to generate id if possible
          ctx.id = std::get<0>(possible_ids);
        }
        else {
          // Fallback to include index on collision
          ctx.id = std::get<1>(possible_ids);
        }
        // ids.insert(ctx.id);

        terminate_app_id_str = ctx.id;
        terminate_app_id = util::from_view(ctx.id);

        apps.emplace_back(std::move(ctx));
      }
    }

    return proc::proc_t {
      std::move(this_env),
      std::move(apps)
    };
  }

  void refresh(const std::string &file_name, bool needs_terminate) {
    if (needs_terminate) {
      proc.terminate_all_isolated();
      proc.terminate(false, false);
    }


    // At startup there is no list to keep, so a file that can't be loaded
    // still gives the fallback Desktop entry.
    auto proc_opt = proc::parse(file_name, proc.get_apps().empty());

    if (proc_opt) {
      proc = std::move(*proc_opt);
    }
  }

#ifdef HERMES_TESTS
  /**
   * @brief Load a session compositor profile from an explicit path and expand it.
   *
   * Exists so a test can prove the profiles Hermes ships expand to the command
   * and environment they document, against the real files rather than a copy of
   * them. Reading the file by path rather than by name keeps the test
   * independent of where a build happens to install its assets.
   */
  bool expand_compositor_profile_for_test(
    const std::string &path,
    const std::string &name,
    const std::vector<std::pair<std::string, std::string>> &values,
    std::string &command,
    std::vector<std::pair<std::string, std::string>> &env,
    std::string &config_template,
    std::string &config_target,
    bool &discover_socket,
    std::string &required_binary
  ) {
    const auto profile = read_compositor_profile(std::filesystem::path {path}, name);
    if (!profile) {
      return false;
    }

    command = expand_profile_template(profile->command, values);
    env.clear();
    for (const auto &[key, value] : profile->env) {
      env.emplace_back(key, expand_profile_template(value, values));
    }
    config_template = profile->config_template.empty() ?
                        std::string {} :
                        (profile->profile_dir / profile->config_template).string();
    config_target = expand_profile_template(profile->config_target, values);
    discover_socket = profile->discover_socket;
    required_binary = profile->required_binary;
    return true;
  }
#endif

}  // namespace proc

