/**
 * @file tools/hermes-tray.cpp
 * @brief Hermes' system tray icon, drawn outside the streaming host.
 *
 * Hermes holds CAP_SYS_ADMIN for capture. A tray is a GUI toolkit, and a GUI
 * toolkit loads what the user's session tells it to: Qt picks a platform
 * theme, the GTK theme initializes GTK, and GTK loads the modules that
 * XSETTINGS or settings.ini name, by absolute path. Any process of this user
 * can name one. Inside Hermes, that module would run with Hermes'
 * capabilities; here it runs with none.
 *
 * So the tray is this program, started by Hermes after it has given up its
 * capabilities, and it works the way the Game Mode console does: it reads
 * what to show from the local API (/api/tray/status) with the token Hermes
 * publishes in the runtime directory, and its menu calls the same API. A
 * crash here costs the icon, never a stream; Hermes starts it again.
 */

// standard includes
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

// platform includes
#include <linux/capability.h>
#include <sys/auxv.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

// lib includes
#include <QDesktopServices>
#include <QString>
#include <QUrl>
#include <tray.h>

// local includes
#include "hermes-local-api.h"

#define HERMES_TRAY_ICON_DIR "/usr/share/icons/hicolor/scalable/status/"
#define HERMES_TRAY_ICON HERMES_TRAY_ICON_DIR "hermes-tray.svg"
#define HERMES_TRAY_ICON_PLAYING HERMES_TRAY_ICON_DIR "hermes-playing.svg"
#define HERMES_TRAY_ICON_PAUSING HERMES_TRAY_ICON_DIR "hermes-pausing.svg"
#define HERMES_TRAY_ICON_LOCKED HERMES_TRAY_ICON_DIR "hermes-locked.svg"

using namespace std::literals;

namespace {
  namespace api = hermes::local_api;

  /// Exit statuses Hermes reads: starting the tray again would only repeat them.
  constexpr int exit_no_display = 3;
  constexpr int exit_no_runtime_dir = 4;
  /// No system tray yet: the desktop's panel may still be starting.
  constexpr int exit_no_tray_host = 5;

  constexpr auto poll_interval = 1500ms;
  /// Hermes removes its token when it stops, and publishes it shortly after it
  /// starts; this long without one means there is no Hermes to show.
  constexpr auto token_grace = 10s;

  constexpr std::string_view no_app_label = "Reload Apps";

  void log(std::string_view message) {
    std::cerr << "hermes-tray: " << message << std::endl;
  }

  /**
   * @brief Hold no capabilities before any toolkit code runs.
   *
   * Hermes starts this with none, but this program must stay harmless however
   * it is started: installed with file capabilities or set-id by mistake, it
   * would be back to loading the session's modules with privileges.
   */
  bool unprivileged() {
    if (::getauxval(AT_SECURE) != 0) {
      return false;
    }
    __user_cap_header_struct header {_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2] {};
    if (::syscall(SYS_capset, &header, none) != 0) {
      return false;
    }
    ::prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0L, 0L, 0L);
    __user_cap_data_struct held[2] {};
    if (::syscall(SYS_capget, &header, held) != 0) {
      return false;
    }
    for (const auto &set : held) {
      if (set.permitted || set.effective || set.inheritable) {
        return false;
      }
    }
    return true;
  }

  // -- between the menu and the API ------------------------------------------

  enum class action_e {
    close_app,
    restart,
    quit,
  };

  /**
   * @brief What the GUI thread and the API thread hand each other.
   *
   * Requests can take seconds when Hermes is busy or restarting, and the tray
   * must keep answering clicks meanwhile, so they run on their own thread.
   */
  struct shared_t {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<action_e> actions;
    bool stopping = false;
    std::optional<nlohmann::json> update;  ///< The newest status, not yet applied.
    bool hermes_gone = false;
  } shared;

  void request(action_e action) {
    {
      std::lock_guard lock {shared.mutex};
      shared.actions.push_back(action);
    }
    shared.wake.notify_one();
  }

  void perform(const api::Api &hermes, action_e action) {
    std::string path;
    nlohmann::json body = nlohmann::json::object();
    switch (action) {
      case action_e::close_app:
        path = "/api/apps/close";
        break;
      case action_e::restart:
        path = "/api/restart";
        break;
      case action_e::quit:
        path = "/api/quit";
        body["stop_service"] = true;
        break;
    }
    const auto result = api::with_fresh_token([&](const std::string &token) {
      return hermes.post(path, body, token);
    });
    // Restarting and quitting end the connection before Hermes answers.
    if (!result.ok && action == action_e::close_app) {
      log("closing the app failed: " + result.error);
    }
  }

  /**
   * @brief Read the tray's status from Hermes until it is gone or the tray closes.
   *
   * The first answer sets where notifications start: what happened before the
   * tray was there is not news. A different `instance` means another Hermes,
   * which starts a tray of its own.
   */
  void follow_hermes(api::Api hermes) {
    std::uint64_t cursor = 0;
    std::optional<std::string> instance;
    auto token_seen_at = std::chrono::steady_clock::now();

    std::unique_lock lock {shared.mutex};
    while (!shared.stopping) {
      while (!shared.actions.empty()) {
        const auto action = shared.actions.front();
        shared.actions.pop_front();
        lock.unlock();
        perform(hermes, action);
        lock.lock();
      }
      lock.unlock();

      const auto now = std::chrono::steady_clock::now();
      std::optional<nlohmann::json> update;
      bool gone = false;
      if (api::read_token()) {
        token_seen_at = now;
        const auto result = api::with_fresh_token([&](const std::string &token) {
          return hermes.get("/api/tray/status?after=" + std::to_string(cursor), token);
        });
        if (result.ok && result.body.is_object()) {
          auto body = result.body;
          const auto seen = body.value("instance", std::string {});
          if (!instance) {
            instance = seen;
            cursor = body.value("next", std::uint64_t {1}) - 1;
            body["notifications"] = nlohmann::json::array();
            update = std::move(body);
          } else if (seen != *instance) {
            gone = true;
          } else {
            for (const auto &notification : body.value("notifications", nlohmann::json::array())) {
              cursor = std::max(cursor, notification.value("seq", cursor));
            }
            update = std::move(body);
          }
        }
      } else if (now - token_seen_at > token_grace) {
        gone = true;
      }

      lock.lock();
      if (update) {
        if (shared.update && update->contains("notifications")) {
          // The GUI has not applied the previous answer yet; keep its notifications.
          auto &pending = (*shared.update)["notifications"];
          for (const auto &notification : (*update)["notifications"]) {
            pending.push_back(notification);
          }
          (*update)["notifications"] = pending;
        }
        shared.update = std::move(update);
      }
      if (gone) {
        shared.hermes_gone = true;
        return;
      }
      shared.wake.wait_for(lock, poll_interval, [] {
        return shared.stopping || !shared.actions.empty();
      });
    }
  }

  // -- the tray ----------------------------------------------------------------

  int web_port = api::DEFAULT_BASE_PORT + api::WEB_UI_PORT_OFFSET;
  std::string open_label = "Open Hermes";
  std::string app_label {no_app_label};
  std::string notification_title;
  std::string notification_text;
  /// What clicking the notification shown last does.
  std::string click_action;
  std::string click_path;

  void open_ui(const std::string &path) {
    QDesktopServices::openUrl(QUrl(QString::fromStdString("https://localhost:" + std::to_string(web_port) + path)));
  }

  void on_open([[maybe_unused]] struct tray_menu *item) {
    open_ui({});
  }

  void on_close_app([[maybe_unused]] struct tray_menu *item) {
    request(action_e::close_app);
  }

  void on_restart([[maybe_unused]] struct tray_menu *item) {
    request(action_e::restart);
  }

  void on_quit([[maybe_unused]] struct tray_menu *item) {
    request(action_e::quit);
  }

  void on_notification_click() {
    if (click_action == "close_app") {
      request(action_e::close_app);
    } else if (click_action == "open_ui") {
      open_ui(click_path);
    }
  }

  struct tray_menu menu[] = {
    {.text = "Open Hermes", .cb = on_open},
    {.text = "-"},
    {.text = "Reload Apps", .cb = on_close_app},
    {.text = "Restart", .cb = on_restart},
    {.text = "Quit", .cb = on_quit},
    {.text = nullptr},
  };

  struct tray tray_state = {
    .icon = HERMES_TRAY_ICON,
    .tooltip = "Hermes",
    .menu = menu,
    .iconPathCount = 4,
    .allIconPaths = {HERMES_TRAY_ICON, HERMES_TRAY_ICON_LOCKED, HERMES_TRAY_ICON_PLAYING, HERMES_TRAY_ICON_PAUSING},
  };

  const char *icon_path(std::string_view name) {
    if (name == "playing") {
      return HERMES_TRAY_ICON_PLAYING;
    }
    if (name == "pausing") {
      return HERMES_TRAY_ICON_PAUSING;
    }
    if (name == "locked") {
      return HERMES_TRAY_ICON_LOCKED;
    }
    return HERMES_TRAY_ICON;
  }

  void clear_notification() {
    tray_state.notification_title = nullptr;
    tray_state.notification_text = nullptr;
    tray_state.notification_icon = nullptr;
    tray_state.notification_cb = nullptr;
  }

  /// Show a status from Hermes: the icon and menu first, then each notification in order.
  void apply(const nlohmann::json &status) {
    const char *icon = icon_path(status.value("icon", std::string {"idle"}));
    const auto app = status.value("app", std::string {});
    std::string label = app.empty() ? std::string {no_app_label} : "Force close [" + app + "]";
    if (icon != tray_state.icon || label != app_label) {
      app_label = std::move(label);
      menu[2].text = app_label.c_str();
      tray_state.icon = icon;
      clear_notification();
      tray_update(&tray_state);
    }

    for (const auto &notification : status.value("notifications", nlohmann::json::array())) {
      notification_title = notification.value("title", std::string {});
      notification_text = notification.value("text", std::string {});
      click_action = notification.value("action", std::string {});
      click_path = notification.value("path", std::string {});
      tray_state.notification_title = notification_title.c_str();
      tray_state.notification_text = notification_text.c_str();
      tray_state.notification_icon = icon_path(notification.value("icon", std::string {"idle"}));
      tray_state.notification_cb = click_action.empty() ? nullptr : on_notification_click;
      tray_update(&tray_state);
    }
    // Shown once: a later icon change must not show it again.
    clear_notification();
  }

  struct options_t {
    std::optional<int> port;
    std::string name;
    bool hide_controls = false;
  };

  std::optional<options_t> parse(int argc, char *argv[]) {
    options_t options;
    for (int index = 1; index < argc; ++index) {
      const std::string_view argument {argv[index]};
      if (argument == "--hide-controls") {
        options.hide_controls = true;
      } else if (argument == "--port" && index + 1 < argc) {
        try {
          options.port = std::stoi(argv[++index]);
        } catch (const std::exception &) {
          return std::nullopt;
        }
      } else if (argument == "--name" && index + 1 < argc) {
        options.name = argv[++index];
      } else {
        return std::nullopt;
      }
    }
    return options;
  }
}  // namespace

int main(int argc, char *argv[]) {
  if (!unprivileged()) {
    log("refusing to run with privileges; hermes-tray must not be installed with capabilities or set-id");
    return 1;
  }

  const auto options = parse(argc, argv);
  if (!options) {
    log("usage: hermes-tray [--port WEB_UI_PORT] [--name HOST_NAME] [--hide-controls]");
    return 2;
  }
  if (const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR"); !runtime_dir || !*runtime_dir) {
    return exit_no_runtime_dir;
  }
  // Qt aborts the process when it cannot reach a display; say so instead.
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  const char *x11 = std::getenv("DISPLAY");
  if ((!wayland || !*wayland) && (!x11 || !*x11)) {
    return exit_no_display;
  }

  web_port = options->port.value_or(api::web_ui_port());
  if (!options->name.empty()) {
    open_label = "Open Hermes (" + options->name + ":" + std::to_string(web_port) + ")";
  }
  menu[0].text = open_label.c_str();
  if (options->hide_controls) {
    // The menu ends at the first item without text.
    menu[1].text = nullptr;
  }

  curl_global_init(CURL_GLOBAL_DEFAULT);
  // The only way it fails here is a desktop with no system tray (yet).
  if (tray_init(&tray_state) < 0) {
    curl_global_cleanup();
    return exit_no_tray_host;
  }

  std::thread follower {follow_hermes, api::Api {web_port}};
  while (tray_loop(0) == 0) {
    std::optional<nlohmann::json> update;
    bool gone;
    {
      std::lock_guard lock {shared.mutex};
      update.swap(shared.update);
      gone = shared.hermes_gone;
    }
    if (update) {
      apply(*update);
    }
    if (gone) {
      break;
    }
    std::this_thread::sleep_for(50ms);
  }

  {
    std::lock_guard lock {shared.mutex};
    shared.stopping = true;
  }
  shared.wake.notify_one();
  follower.join();
  tray_exit();
  curl_global_cleanup();
  return 0;
}
