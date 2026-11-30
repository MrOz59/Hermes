/**
 * @file src/system_tray.h
 * @brief Declarations for the system tray icon and notification system.
 */
#pragma once

// standard includes
#include <cstdint>
#include <string>

// lib includes
#include <nlohmann/json.hpp>

/**
 * @brief Handles the system tray icon and notification system.
 *
 * The tray is drawn by hermes-tray, a program of its own that Hermes starts
 * without its capabilities: a GUI toolkit loads plugins, themes and GTK
 * modules that the user's session names, and none of that may run with
 * CAP_SYS_ADMIN. Hermes only records what the tray shows - the icon, the
 * running app, and the notifications - and hermes-tray reads it through the
 * local API (/api/tray/status), the way the Game Mode console does.
 */
namespace system_tray {
  /**
   * @brief Start hermes-tray, from the main thread.
   *
   * It is started from the main thread because the parent-death signal that
   * ends it with Hermes fires when the thread that forked it exits.
   * @return 0 if it started, non-zero otherwise.
   */
  int init_tray();

  /**
   * @brief Notice that hermes-tray ended and start it again if it crashed, from the main thread.
   * @return 0.
   */
  int process_tray_events();

  /**
   * @brief Stop hermes-tray, from the main thread.
   * @return 0.
   */
  int end_tray();

  /**
   * @brief Sets the tray icon in playing mode and spawns the appropriate notification
   * @param app_name The started application name
   */
  void update_tray_playing(std::string app_name);

  /**
   * @brief Sets the tray icon in pausing mode (stream stopped but app running) and spawns the appropriate notification
   * @param app_name The paused application name
   */
  void update_tray_pausing(std::string app_name);

  /**
   * @brief Sets the tray icon in stopped mode (app and stream stopped) and spawns the appropriate notification
   * @param app_name The started application name
   */
  void update_tray_stopped(std::string app_name);

  /**
   * @brief Spawns a notification for an app that exited too soon. Clicking it ends the stream.
   * @param app_name The application name.
   * @param exit_code Its exit code.
   */
  void update_tray_launch_error(std::string app_name, int exit_code);

  /**
   * @brief Spawns a notification for a session that could not start at all.
   *
   * A stream that fails before it begins is felt as "it just does not work":
   * the client shows a generic error and the host shows nothing. This puts the
   * reason where someone will actually see it.
   *
   * @param reason Plain-language reason, shown as the notification body.
   */
  void update_tray_session_error(std::string reason);

  /**
   * @brief Spawns a notification for PIN Pairing. Clicking it opens the PIN Web UI Page
   */
  void update_tray_require_pin();

  /**
   * @brief Spawns a notification for a device that just paired.
   * @param device_name The device's name.
   */
  void update_tray_paired(std::string device_name);

  /**
   * @brief Spawns a notification for a client that connected.
   * @param client_name The client's name.
   */
  void update_tray_client_connected(std::string client_name);

  /**
   * @brief What the tray shows, for /api/tray/status.
   *
   * The state (`icon`: idle, playing or pausing; `app`: the app the menu can
   * force close, if any) and the notifications recorded after `after`, oldest
   * first, each with its `seq`. `next` is the sequence number the next
   * notification will get, and `instance` changes whenever Hermes starts.
   * @param after The last notification the tray has already shown.
   * @return The status object.
   */
  nlohmann::json status(std::uint64_t after);
}  // namespace system_tray
