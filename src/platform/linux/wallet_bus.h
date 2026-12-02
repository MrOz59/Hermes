/**
 * @file src/platform/linux/wallet_bus.h
 * @brief Keep a detached desktop on the host's wallet daemon.
 *
 * A detached desktop has a session bus of its own. Without help, the first
 * app there that asks for a password D-Bus-activates a second KDE wallet
 * daemon on that bus. It opens the same wallet files as the host's daemon,
 * which pam_kwallet unlocked at login, but locked, so the app gets a password
 * prompt. Two daemons then write one wallet file and the last save wins, and
 * an app told that its secret is empty can store a new one: Chromium-based
 * browsers replace the key that encrypts their saved passwords and cookies,
 * which the host's browser can then no longer read.
 *
 * Hermes starts the desktop's bus with service files of its own ahead of the
 * system's, for the wallet's names. Each starts hermes-detached-session as a
 * bridge that forwards that name to the host's daemon when one is running,
 * and otherwise starts the daemon the system's own service file names, as
 * the bus would have.
 */
#pragma once

#include <array>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace platf::wallet_bus {

  /**
   * @brief The names KWallet's daemons own: kwalletd6, the KWallet API (which
   * KDE 6 serves from a shim over the Secret Service), and ksecretd, the
   * daemon that holds the wallet files. org.freedesktop.secrets is also what
   * gnome-keyring owns on hosts that use it.
   */
  inline constexpr std::array<std::string_view, 6> names {
    "org.kde.kwalletd6",
    "org.kde.kwalletd5",
    "org.kde.ksecretd",
    "org.kde.secretservicecompat",
    "org.freedesktop.secrets",
    "org.freedesktop.impl.portal.desktop.kwallet",
  };

  inline bool is_wallet_name(std::string_view name) {
    for (const auto known : names) {
      if (known == name) {
        return true;
      }
    }
    return false;
  }

  /**
   * @brief Whether a value can go in a service file's Exec line and the bus
   * configuration as it is: the bus splits Exec on whitespace and unquotes,
   * and the configuration is XML.
   */
  inline bool plain(std::string_view value) {
    return !value.empty() && value.find_first_of(" \t\r\n\"'\\<>&;$`") == std::string_view::npos;
  }

  /**
   * @brief The bus configuration: the system's session configuration, with
   * Hermes' service directory searched first. The bus uses the first service
   * file it finds for a name.
   */
  inline std::optional<std::string> bus_config(std::string_view service_dir, std::string_view base_config) {
    if (!plain(service_dir) || !plain(base_config) || service_dir.front() != '/' || base_config.front() != '/') {
      return std::nullopt;
    }
    std::string config =
      "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\"\n"
      " \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
      "<busconfig>\n"
      "  <servicedir>";
    config += service_dir;
    config += "</servicedir>\n  <include>";
    config += base_config;
    config += "</include>\n</busconfig>\n";
    return config;
  }

  /**
   * @brief The service file that starts the bridge for one wallet name.
   */
  inline std::optional<std::string> service_file(std::string_view name, std::string_view tool, std::string_view host_bus) {
    if (!is_wallet_name(name) || !plain(tool) || tool.front() != '/' || !plain(host_bus)) {
      return std::nullopt;
    }
    std::string file = "[D-BUS Service]\nName=";
    file += name;
    file += "\nExec=";
    file += tool;
    file += " --wallet-bridge ";
    file += name;
    file += ' ';
    file += host_bus;
    file += '\n';
    return file;
  }

  /**
   * @brief The command a system service file starts for a name, or nothing
   * when the file is for another name or its Exec line is not a plain
   * absolute command.
   *
   * KWallet's and gnome-keyring's are a program path, sometimes with plain
   * options; anything quoted or relative is refused rather than guessed.
   */
  inline std::optional<std::vector<std::string>> service_exec(std::string_view contents, std::string_view name) {
    std::istringstream stream {std::string {contents}};
    std::string line;
    bool section = false;
    std::string found_name;
    std::string exec;
    while (std::getline(stream, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.empty() || line.front() == '#') {
        continue;
      }
      if (line.front() == '[') {
        section = line == "[D-BUS Service]";
        continue;
      }
      if (!section) {
        continue;
      }
      if (line.starts_with("Name=")) {
        found_name = line.substr(5);
      } else if (line.starts_with("Exec=")) {
        exec = line.substr(5);
      }
    }
    if (found_name != name || exec.empty() || exec.front() != '/' ||
        exec.find_first_of("\"'\\$`;&|<>") != std::string::npos) {
      return std::nullopt;
    }
    std::vector<std::string> words;
    std::istringstream split {exec};
    for (std::string word; split >> word;) {
      words.push_back(word);
    }
    return words;
  }

}  // namespace platf::wallet_bus
