/**
 * @file src/system_tray.cpp
 * @brief Definitions for the tray's state and the hermes-tray process that draws it.
 */
// standard includes
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// platform includes
#include <linux/capability.h>
#include <linux/securebits.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

// local includes
#include "config.h"
#include "confighttp.h"
#include "crypto.h"
#include "logging.h"
#include "network.h"
#include "system_tray.h"
#include "utility.h"

extern char **environ;

using namespace std::literals;

namespace system_tray {
  namespace {
    // -- what the tray shows ---------------------------------------------------

    /// Notifications kept for a tray that has not read them yet. It reads them
    /// every couple of seconds, so this is many reads' worth.
    constexpr std::size_t max_notifications = 32;

    /// Names come from clients; a notification needs a line, not a document.
    constexpr std::size_t max_name_size = 128;
    /// Hermes' own explanations run longer than a name.
    constexpr std::size_t max_reason_size = 512;

    /// waitid()'s P_PIDFD, which older C libraries do not name.
    constexpr auto p_pidfd = static_cast<idtype_t>(3);

    struct notification_t {
      std::uint64_t seq;
      std::string title;
      std::string text;
      std::string icon;  ///< idle, playing, pausing or locked
      std::string action;  ///< What a click does: nothing, close_app or open_ui.
      std::string path;  ///< The Web UI page open_ui opens.
    };

    std::mutex state_mutex;
    std::string tray_icon = "idle";
    std::string running_app;
    std::deque<notification_t> notifications;
    std::uint64_t next_seq = 1;

    const std::string &instance() {
      static const std::string id = util::hex_vec(crypto::rand(8));
      return id;
    }

    /**
     * @brief A client's string, shortened and made valid UTF-8.
     *
     * The status is JSON, and serializing a string that is not UTF-8 throws:
     * one device named with stray bytes would otherwise break the tray for
     * everyone.
     */
    std::string displayable(std::string value, std::size_t max_size = max_name_size) {
      if (value.size() > max_size) {
        value.resize(max_size);
      }
      const auto replaced = nlohmann::json(value).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
      return nlohmann::json::parse(replaced).get<std::string>();
    }

    /// Record a notification; state_mutex must be held.
    void notify(std::string title, std::string text, std::string icon, std::string action = {}, std::string path = {}) {
      notifications.push_back({next_seq++, std::move(title), std::move(text), std::move(icon), std::move(action), std::move(path)});
      while (notifications.size() > max_notifications) {
        notifications.pop_front();
      }
    }

    // -- the hermes-tray process -----------------------------------------------

    /// hermes-tray's exit statuses that starting it again would only repeat.
    constexpr int exit_no_display = 3;
    constexpr int exit_no_runtime_dir = 4;
    constexpr int exit_no_tray_host = 5;
    /// The child could not give up its capabilities, or could not run hermes-tray.
    constexpr int exit_child_setup = 126;
    constexpr int exit_exec_failed = 127;

    /// The desktop's panel can come up after Hermes; this many tries, with the
    /// delays doubling from the first, cover a slow one.
    constexpr int max_tray_host_attempts = 6;

    constexpr auto first_respawn_delay = 5s;
    constexpr auto max_respawn_delay = 300s;
    /// A tray that ran this long before it crashed starts over at the first delay.
    constexpr auto healthy_run = 60s;

    // Touched only from the main thread.
    bool helper_wanted = false;
    pid_t helper_pid = -1;
    int helper_pidfd = -1;
    std::chrono::steady_clock::time_point helper_started_at;
    std::chrono::steady_clock::time_point respawn_at;
    std::chrono::seconds respawn_delay = first_respawn_delay;
    int tray_host_attempts = 0;

    /// hermes-tray is installed beside Hermes, and only that copy is run.
    std::filesystem::path helper_path() {
      std::error_code ec;
      const auto self = std::filesystem::canonical("/proc/self/exe", ec);
      if (ec) {
        return {};
      }
      auto sibling = self.parent_path() / "hermes-tray";
      if (::access(sibling.c_str(), X_OK) != 0) {
        return {};
      }
      return sibling;
    }

    /**
     * @brief Start hermes-tray with none of Hermes' capabilities.
     *
     * The child gives up every capability before exec: hermes-tray has no file
     * capabilities, so it then starts as an ordinary process of this user, not
     * in secure-execution mode, and whatever its toolkit loads runs with no
     * more than the user already has. It also gets none of Hermes' descriptors
     * (DRM devices, broker sockets, listening sockets), and the parent-death
     * signal ends it if Hermes dies without stopping it.
     */
    bool spawn_helper() {
      const auto path = helper_path();
      if (path.empty()) {
        BOOST_LOG(warning) << "System tray: hermes-tray is not installed beside Hermes, so there is no tray icon"sv;
        helper_wanted = false;
        return false;
      }

      std::vector<std::string> arguments {
        path.string(),
        "--port",
        std::to_string(net::map_port(confighttp::PORT_HTTPS)),
        "--name",
        config::nvhttp.sunshine_name,
      };
      if (config::sunshine.hide_tray_controls) {
        arguments.emplace_back("--hide-controls");
      }
      std::vector<char *> argv;
      for (auto &argument : arguments) {
        argv.push_back(argument.data());
      }
      argv.push_back(nullptr);
      const long max_fd = ::sysconf(_SC_OPEN_MAX);
      const pid_t parent = ::getpid();

      const pid_t pid = ::fork();
      if (pid == 0) {
        // Hermes is multithreaded: only async-signal-safe calls until execve.
        // Run as root, exec would hand every capability back (and drop the
        // parent-death signal with them); NOROOT keeps it from doing so.
        if ((::getuid() == 0 || ::geteuid() == 0) &&
            ::prctl(PR_SET_SECUREBITS, SECBIT_NOROOT | SECBIT_NOROOT_LOCKED, 0L, 0L, 0L) != 0) {
          _exit(126);
        }
        __user_cap_header_struct header {_LINUX_CAPABILITY_VERSION_3, 0};
        __user_cap_data_struct no_capabilities[2] {};
        if (::syscall(SYS_capset, &header, no_capabilities) != 0 ||
            ::prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0L, 0L, 0L) != 0) {
          _exit(126);
        }
        // Set after the capabilities change, which could otherwise clear it.
        if (::prctl(PR_SET_PDEATHSIG, SIGTERM, 0L, 0L, 0L) != 0 || ::getppid() != parent) {
          _exit(126);
        }
        // An ignored signal stays ignored across exec, and a blocked one stays
        // blocked; the tray must be stoppable.
        struct sigaction default_action {};
        default_action.sa_handler = SIG_DFL;
        for (const int number : {SIGTERM, SIGINT, SIGHUP, SIGPIPE, SIGCHLD}) {
          ::sigaction(number, &default_action, nullptr);
        }
        sigset_t unblocked;
        ::sigemptyset(&unblocked);
        ::sigprocmask(SIG_SETMASK, &unblocked, nullptr);
#ifdef SYS_close_range
        if (::syscall(SYS_close_range, 3U, ~0U, 0U) != 0)
#endif
        {
          for (long fd = 3; fd < max_fd; ++fd) {
            ::close(static_cast<int>(fd));
          }
        }
        ::execve(argv[0], argv.data(), environ);
        _exit(127);
      }

      if (pid < 0) {
        BOOST_LOG(warning) << "System tray: could not start hermes-tray: "sv << std::strerror(errno);
        return false;
      }

      helper_pid = pid;
      // A pidfd names this process even after something else reaps it, so a
      // signal can never reach a process that reused its pid.
      helper_pidfd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
      helper_started_at = std::chrono::steady_clock::now();
      BOOST_LOG(info) << "System tray: started hermes-tray ["sv << pid << ']';
      return true;
    }

    /**
     * @brief Whether hermes-tray has ended.
     * @param status Its exit status, a negative signal number, or nullopt
     *        when another waiter (proc_t's stray-child reaper) collected it.
     */
    bool helper_ended(std::optional<int> &status) {
      siginfo_t info {};
      int result;
      if (helper_pidfd >= 0) {
        result = ::waitid(p_pidfd, static_cast<id_t>(helper_pidfd), &info, WEXITED | WNOHANG);
      } else {
        result = ::waitid(P_PID, static_cast<id_t>(helper_pid), &info, WEXITED | WNOHANG);
      }
      if (result != 0) {
        if (errno == ECHILD) {
          status.reset();
          return true;
        }
        return false;
      }
      if (info.si_pid == 0) {
        return false;
      }
      status = info.si_code == CLD_EXITED ? info.si_status : -info.si_status;
      return true;
    }

    void forget_helper() {
      if (helper_pidfd >= 0) {
        ::close(helper_pidfd);
      }
      helper_pidfd = -1;
      helper_pid = -1;
    }

    void signal_helper(int signal) {
      if (helper_pidfd >= 0) {
        ::syscall(SYS_pidfd_send_signal, helper_pidfd, signal, nullptr, 0U);
      } else {
        ::kill(helper_pid, signal);
      }
    }

    std::string describe(const std::optional<int> &status) {
      if (!status) {
        return "ended";
      }
      if (*status < 0) {
        return std::format("was killed by signal {}", -*status);
      }
      return std::format("exited with status {}", *status);
    }
  }  // namespace

  int init_tray() {
    helper_wanted = true;
    respawn_delay = first_respawn_delay;
    tray_host_attempts = 0;
    if (helper_pid >= 0) {
      return 0;
    }
    return spawn_helper() ? 0 : 1;
  }

  int process_tray_events() {
    const auto now = std::chrono::steady_clock::now();
    if (helper_pid >= 0) {
      std::optional<int> status;
      if (!helper_ended(status)) {
        return 0;
      }
      forget_helper();

      if (status == exit_no_display) {
        BOOST_LOG(info) << "System tray: no graphical session to show a tray icon in"sv;
        helper_wanted = false;
      } else if (status == exit_no_runtime_dir) {
        BOOST_LOG(warning) << "System tray: no XDG_RUNTIME_DIR, so hermes-tray cannot reach Hermes"sv;
        helper_wanted = false;
      } else if (status == 0) {
        BOOST_LOG(info) << "System tray: hermes-tray exited"sv;
        helper_wanted = false;
      } else if (status == exit_child_setup || status == exit_exec_failed) {
        BOOST_LOG(warning) << "System tray: hermes-tray could not be started without Hermes' capabilities ("sv
                           << describe(status) << "); there is no tray icon"sv;
        helper_wanted = false;
      } else if (status == exit_no_tray_host && helper_wanted) {
        if (++tray_host_attempts >= max_tray_host_attempts) {
          BOOST_LOG(info) << "System tray: the desktop has no system tray to show an icon in"sv;
          helper_wanted = false;
        } else {
          BOOST_LOG(debug) << "System tray: no system tray yet; trying again in "sv << respawn_delay.count() << " s"sv;
          respawn_at = now + respawn_delay;
          respawn_delay = std::min<std::chrono::seconds>(respawn_delay * 2, max_respawn_delay);
        }
      } else if (helper_wanted) {
        if (now - helper_started_at >= healthy_run) {
          respawn_delay = first_respawn_delay;
        }
        BOOST_LOG(warning) << "System tray: hermes-tray "sv << describe(status) << "; starting it again in "sv
                           << respawn_delay.count() << " s"sv;
        respawn_at = now + respawn_delay;
        respawn_delay = std::min<std::chrono::seconds>(respawn_delay * 2, max_respawn_delay);
      }
      return 0;
    }

    if (helper_wanted && now >= respawn_at) {
      if (!spawn_helper()) {
        respawn_at = now + respawn_delay;
      }
    }
    return 0;
  }

  int end_tray() {
    helper_wanted = false;
    if (helper_pid < 0) {
      return 0;
    }

    std::optional<int> status;
    if (!helper_ended(status)) {
      signal_helper(SIGTERM);
      const auto deadline = std::chrono::steady_clock::now() + 2s;
      bool ended = false;
      while (!(ended = helper_ended(status)) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(20ms);
      }
      if (!ended) {
        BOOST_LOG(warning) << "System tray: hermes-tray did not stop; killing it"sv;
        signal_helper(SIGKILL);
        const auto kill_deadline = std::chrono::steady_clock::now() + 1s;
        while (!helper_ended(status) && std::chrono::steady_clock::now() < kill_deadline) {
          std::this_thread::sleep_for(20ms);
        }
      }
    }
    forget_helper();
    return 0;
  }

  void update_tray_playing(std::string app_name) {
    std::lock_guard lock {state_mutex};
    app_name = displayable(std::move(app_name));
    tray_icon = "playing";
    running_app = app_name;
    notify("App launched", std::format("{} launched.", app_name), "playing");
  }

  void update_tray_pausing(std::string app_name) {
    std::lock_guard lock {state_mutex};
    tray_icon = "pausing";
    notify("Stream Paused", std::format("Streaming paused for {}", displayable(std::move(app_name))), "pausing");
  }

  void update_tray_stopped(std::string app_name) {
    std::lock_guard lock {state_mutex};
    tray_icon = "idle";
    running_app.clear();
    notify("Application Stopped", std::format("Streaming stopped for {}", displayable(std::move(app_name))), "idle");
  }

  void update_tray_launch_error(std::string app_name, int exit_code) {
    std::lock_guard lock {state_mutex};
    tray_icon = "idle";
    notify(
      "Launch Error",
      std::format("Application {} exited too fast with code {}. Click here to terminate the stream.", displayable(std::move(app_name)), exit_code),
      "idle",
      "close_app"
    );
  }

  void update_tray_session_error(std::string reason) {
    std::lock_guard lock {state_mutex};
    tray_icon = "idle";
    auto text = displayable(std::move(reason), max_reason_size);
    notify("Stream could not start", std::move(text), "idle", "open_ui");
  }

  void update_tray_require_pin() {
    std::lock_guard lock {state_mutex};
    tray_icon = "idle";
    notify("Incoming Pairing Request", "Click here to complete the pairing process", "locked", "open_ui", "/pin#PIN");
  }

  void update_tray_paired(std::string device_name) {
    std::lock_guard lock {state_mutex};
    notify(
      "Device Paired Successfully",
      std::format("Device {} paired successfully. Please make sure you have access to the device.", displayable(std::move(device_name))),
      "idle"
    );
  }

  void update_tray_client_connected(std::string client_name) {
    std::lock_guard lock {state_mutex};
    tray_icon = "idle";
    notify("Client Connected", std::format("{} has connected to the session.", displayable(std::move(client_name))), "idle");
  }

  nlohmann::json status(std::uint64_t after) {
    std::lock_guard lock {state_mutex};
    nlohmann::json output;
    output["instance"] = instance();
    output["icon"] = tray_icon;
    output["app"] = running_app;
    output["next"] = next_seq;
    auto list = nlohmann::json::array();
    for (const auto &notification : notifications) {
      if (notification.seq > after) {
        list.push_back({
          {"seq", notification.seq},
          {"title", notification.title},
          {"text", notification.text},
          {"icon", notification.icon},
          {"action", notification.action},
          {"path", notification.path},
        });
      }
    }
    output["notifications"] = std::move(list);
    return output;
  }
}  // namespace system_tray
