/**
 * @file src/platform/linux/virtual_display.h
 * @brief Virtual display declarations for Linux.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <sys/types.h>

// local includes
#include "src/uuid.h"
#include "hermes_kms_color.h"
#include "monitor_restore.h"

namespace VDISPLAY {

  /**
   * @brief Status of the virtual display driver.
   */
  enum class DRIVER_STATUS {
    UNKNOWN = 1,  ///< Driver status unknown
    OK = 0,  ///< Driver is operational
    FAILED = -1,  ///< Driver failed to initialize
    VERSION_INCOMPATIBLE = -2,  ///< Driver version incompatible
    WATCHDOG_FAILED = -3,  ///< Driver watchdog failed
    NOT_SUPPORTED = -4  ///< Virtual display not supported on this system
  };

  /**
   * @brief Actionable EVDI state exposed to the Web UI.
   *
   * The generic driver status only tells callers that virtual displays are
   * unavailable. This enum identifies the host-side condition a user can fix.
   */
  enum class EVDI_DIAGNOSTIC {
    READY,
    INITIAL_DEVICE_CONFIGURATION_REQUIRED,
    LIBRARY_MISSING,
    MODULE_NOT_INSTALLED,
    MODULE_NOT_LOADED,
    DKMS_BUILD_FAILED,
  };

  struct EvdiVirtualDisplayStatus {
    std::string name;
    std::string client_name;
    int device_index;
    int output_index;  ///< 0-based Hermes-KMS output, or -1 for EVDI.
    int drm_card_index;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint64_t frame_updates;
  };

  /**
   * @brief Actionable Hermes-KMS state exposed to the Web UI.
   *
   * Mirrors EVDI_DIAGNOSTIC for the hermes_kms backend. `open_device` already
   * distinguishes these failure modes internally; this surfaces the reason so
   * the UI can offer the matching install/repair guidance instead of a generic
   * "unavailable".
   */
  enum class HERMES_KMS_DIAGNOSTIC {
    READY,
    MODULE_NOT_LOADED,
    MODULE_NOT_INSTALLED,
    DKMS_BUILD_FAILED,
    UAPI_TOO_OLD,
    MISSING_CAPABILITIES,
    DEVICE_NODE_MISSING,
    NO_ACCESS,  ///< The driver's desktop render node exists but this user may not open it.
  };

  struct HermesKmsStatus {
    HERMES_KMS_DIAGNOSTIC diagnostic;
    bool module_loaded;
    bool module_installed;
    bool device_present;  ///< A hermes-kms DRM card node was found and opened.
    int card_index;  ///< DRM card index of the Hermes-KMS device, or -1.
    uint32_t uapi_version;  ///< UAPI version reported by the device, or 0.
    uint32_t required_uapi_version;  ///< Minimum UAPI version Hermes needs.
    bool experimental_multi_output_enabled;
    bool multi_output_capable;
    bool experimental_isolated_sessions_enabled;
    bool multi_device_capable;
    uint32_t device_count;
    uint32_t output_count;
    uint32_t private_seat_broker_count;
    std::vector<uint32_t> missing_private_seat_brokers;
    std::string driver_version;  ///< "major.minor.patch" from the device, if present.
    std::string running_kernel;
    std::vector<std::string> dkms_kernels;
    std::vector<EvdiVirtualDisplayStatus> active_displays;
    std::string inaccessible_node;  ///< The render node behind NO_ACCESS, e.g. /dev/dri/renderD130.
    /// The version DKMS installed for the running kernel, empty when the
    /// module was not installed through DKMS or DKMS's records are unreadable.
    std::string installed_version;
    /// installed_version is a different release from the loaded driver, so the
    /// driver in use is not the one installed until the module is reloaded.
    bool reload_needed {false};
    /// The newest UAPI this Hermes knows. A driver above it is newer than this
    /// release of Hermes, which usually works but has not been tried with it.
    uint32_t newest_known_uapi_version {0};
  };

  struct EvdiStatus {
    EVDI_DIAGNOSTIC diagnostic;
    bool library_installed;
    bool library_loaded;
    bool module_loaded;
    bool module_installed;
    int device_count;
    std::string session_type;
    bool exclusive_layout_supported;
    std::string output_layout_backend;
    std::string library_version;
    std::string running_kernel;
    std::vector<std::string> dkms_kernels;
    std::vector<EvdiVirtualDisplayStatus> active_displays;
  };

  /**
   * @brief Output-lifetime counters read from the Hermes-KMS GET_METRICS ioctl.
   *
   * These are cumulative since the driver created the output (not per-session)
   * and are exposed by the diagnostics endpoint while Apollo owns an active
   * Hermes-KMS session. `available` is false when there is no active authorized
   * output or the device does not advertise the metrics capability.
   */
  struct HermesKmsMetrics {
    bool available = false;
    int output_index = -1;  ///< 0-based output selected for this snapshot.
    std::string output_name;
    uint64_t frame_sequence = 0;  ///< Latest frame sequence number.
    uint64_t frame_update_count = 0;  ///< Total framebuffer updates seen.
    uint64_t acquire_count = 0;  ///< ACQUIRE_FRAME ioctls served.
    uint64_t acquire_no_frame_count = 0;  ///< Acquires that found no new frame.
    uint64_t dmabuf_export_count = 0;  ///< DMA-BUFs exported to the consumer.
    uint64_t dmabuf_export_fail_count = 0;  ///< Failed DMA-BUF exports.
    uint64_t wait_count = 0;  ///< WAIT_FRAME ioctls served.
    uint64_t wait_ready_count = 0;  ///< Waits that returned a ready frame.
    uint64_t wait_timeout_count = 0;  ///< Waits that timed out.
    uint64_t output_enable_count = 0;  ///< Times the virtual output was enabled.
    uint64_t output_disable_count = 0;  ///< Times the virtual output was disabled.
    uint64_t hotplug_event_count = 0;  ///< Hotplug uevents emitted.
    uint64_t last_update_ns = 0;  ///< Timestamp of the last framebuffer update.
    uint64_t last_wait_duration_ns = 0;  ///< Duration of the last frame wait.
    /// True when the driver reports the session-capability lifecycle counters
    /// below (uapi >= 13); they read as zero on older drivers, which is why
    /// they are reported only when this is set.
    bool session_lifecycle = false;
    /// Descriptors bound to the live session, including the short-lived one
    /// this snapshot binds to read the counters. Streaming with a single
    /// capture worker therefore reads 2; more than that is a leaked capability.
    uint64_t bound_fd_count = 0;
    uint64_t bind_count = 0;  ///< Bindings granted over the output's lifetime.
    uint64_t bind_reject_count = 0;  ///< Binds refused: bad token, wrong session, revoked.
    uint64_t unbind_count = 0;  ///< Bindings given up by their holder.
    uint64_t binding_revoke_count = 0;  ///< Bindings dropped by an owner's revocation.
    /// Frames exported while the same buffer was another session's scanout.
    /// Legitimate when a compositor mirrors one buffer onto two outputs, but
    /// those consumers are not isolated from each other.
    uint64_t cross_session_buffer_export_count = 0;
  };

  /**
   * @brief Read the Hermes-KMS device metrics, if a metrics-capable device is
   *        present. It opens a short-lived render fd and binds the active
   *        generic session capability before reading protected counters.
   * @return Metrics with `available=true` on success; a default (`available=false`)
   *         value when no metrics-capable Hermes-KMS device is found.
   */
  HermesKmsMetrics getHermesKmsMetrics();

  /**
   * @brief Initialize the virtual display driver.
   * @return DRIVER_STATUS indicating the result of initialization.
   */
  DRIVER_STATUS openVDisplayDevice();

  /**
   * @brief Whether EVDI needs a device pre-created at module load time.
   *
   * This occurs when the loaded module has no devices and the current Apollo
   * process cannot write to EVDI's root-only sysfs add endpoint.
   */
  bool needsInitialDeviceConfiguration();

  /** Return the most specific available EVDI diagnostic for the current host. */
  EVDI_DIAGNOSTIC getEvdiDiagnostic();

  /** Return runtime, DKMS, and frame-update details for the Audio/Video UI. */
  EvdiStatus getEvdiStatus();

  /** Return the most specific available Hermes-KMS diagnostic for the current host. */
  HERMES_KMS_DIAGNOSTIC getHermesKmsDiagnostic();

  /** Return module, DKMS, and device details for the Audio/Video UI. */
  HermesKmsStatus getHermesKmsStatus();

  /**
   * @brief Close the virtual display driver.
   */
  void closeVDisplayDevice();

  /**
   * @brief Start a ping thread to keep the virtual display alive.
   * @param failCb Callback to invoke if the watchdog fails.
   * @return true if the ping thread was started successfully, false otherwise.
   */
  bool startPingThread(std::function<void()> failCb);

  /**
   * @brief Set the render adapter by name.
   * @param adapterName The name of the adapter to use for rendering.
   * @return true if the adapter was set successfully, false otherwise.
   */
  bool setRenderAdapterByName(const std::string &adapterName);

  /**
   * @brief Where the host compositor places a newly created virtual output.
   *
   * The KScreen path either appends the output beside the physical monitors
   * (extend) or overlaps the primary output (mirror). Mirror reproduces the
   * pre-0.5.0 behaviour, where KWin adopted the hotplugged connector at the
   * primary's position and cloned the desktop onto it - which is also what
   * makes windows the compositor places on the physical monitor (such as a
   * nested Gamescope) visible in the captured stream.
   */
  enum class virtual_display_layout_e {
    extend,    ///< Side-by-side, reasserting the pre-session physical layout.
    detached,  ///< Side-by-side while preserving physical-output state where possible.
    mirror,    ///< Overlapped with the primary output, so the desktop is cloned.
    primary,   ///< Side-by-side like extend, with the virtual output as the primary one.
  };

  /**
   * @brief Create a virtual display.
   * @param s_client_uid The unique identifier of the client.
   * @param s_client_name The name of the client.
   * @param width The width of the virtual display.
   * @param height The height of the virtual display.
   * @param fps The refresh rate of the virtual display (in mHz).
   * @param guid The GUID for the virtual display.
   * @param session_owner_uid When set, a Hermes-KMS card the broker creates
   *        for this display belongs to this uid (an isolated session's
   *        account) rather than to Hermes itself.
   * @param layout Where the compositor should place the output. Honoured by
   *        the KScreen (KWin) and Mutter (GNOME) activation paths; other
   *        backends keep their own behaviour. The two compositors clone
   *        differently: KWin overlaps the virtual output with the primary,
   *        while Mutter refuses overlapping monitors and clones by putting
   *        both connectors in one logical monitor - which it only accepts when
   *        they advertise the same mode size, so mirroring there runs the
   *        stream at the physical monitor's resolution.
   * @param hdr Whether the client requested HDR. For an SDR stream, a
   *        Hermes-KMS output managed by the greeter or an isolated
   *        compositor is connected SDR-only when the driver supports it.
   * @return The name of the created virtual display, or empty string on failure.
   */
  std::string createVirtualDisplay(
    const char *s_client_uid,
    const char *s_client_name,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    const uuid_util::uuid_t &guid,
    std::optional<uid_t> session_owner_uid = std::nullopt,
    virtual_display_layout_e layout = virtual_display_layout_e::extend,
    bool isolated_session = false,
    bool hdr = false
  );

  /**
   * @brief Remove a virtual display.
   * @param guid The GUID of the virtual display to remove.
   * @return true if the virtual display was removed successfully, false otherwise.
   */
  bool removeVirtualDisplay(const uuid_util::uuid_t &guid);

  /**
   * @brief Change the display settings of a virtual display.
   * @param deviceName The name of the virtual display.
   * @param width The new width.
   * @param height The new height.
   * @param refresh_rate The new refresh rate (in mHz).
   * @param deadline_ms How long the compositor-side mode apply may poll before
   *        giving up. A hot path answering a waiting client - `/resume` - passes
   *        a shorter budget than a launch does.
   * @return 0 on success, -1 on failure, and 1 when the driver accepted the
   *         mode but the compositor kept the previously active one. That last
   *         case is not fatal: capture reads the real scanout geometry, so the
   *         stream follows the display rather than the request.
   */
  int changeDisplaySettings(const char *deviceName, int width, int height, int refresh_rate, int deadline_ms = 4000);

  /**
   * @brief Change the display settings with isolated display option.
   * @param deviceName The name of the virtual display.
   * @param width The new width.
   * @param height The new height.
   * @param refresh_rate The new refresh rate (in mHz).
   * @param bApplyIsolated Whether to apply isolated display settings.
   * @return 0 on success, non-zero on failure.
   */
  int changeDisplaySettings2(const char *deviceName, int width, int height, int refresh_rate, bool bApplyIsolated = false);

  /** Return the compositor-facing connector name for an EVDI display. */
  std::string getEvdiConnectorName(const std::string &displayName);

  /** Return the compositor-facing connector name for a Hermes-KMS display. */
  std::string getHermesKmsConnectorName(const std::string &displayName);

  /**
   * @brief The Wayland compositor driving this session.
   *
   * Hermes' virtual-display strategy differs per compositor in kind, not in
   * detail: KWin is configured through kscreen-doctor, Mutter only through
   * org.gnome.Mutter.DisplayConfig, and Hyprland accepts the output through
   * wlr-output-management and then cannot composite onto it. Treating
   * "wayland" as a single case hides those differences until someone reports a
   * black stream, so the session is classified once and dispatched on.
   *
   * The wlroots family is named rather than left unknown because "unknown" is
   * the answer for a session Hermes cannot advise at all, while sway, wayfire,
   * river and labwc are a case it *can* advise: they take the plain
   * wlr-output-management path with no per-compositor workaround. Reporting
   * them as unknown means the diagnostics cannot tell a user their session is
   * expected to work from one where nobody knows.
   */
  enum class compositor_e {
    unknown,   ///< X11, no session, or a compositor Hermes cannot name.
    kwin,      ///< KDE Plasma.
    mutter,    ///< GNOME.
    hyprland,  ///< Hyprland - aquamarine, not wlroots, and it does not behave like it.
    wlroots,   ///< sway, wayfire, river, labwc: the plain wlr-output-management path.
    cosmic,    ///< COSMIC: wlr-output-management, but no wlr-screencopy for capture.
  };

  /** Human-readable name for a compositor class, for logs and diagnostics. */
  std::string compositorName(compositor_e compositor);

  /**
   * @brief A thing Hermes does that a session either supports or does not.
   *
   * These are the promises a user reads on the box, and each one rests on a
   * different mechanism: driving a mode is wlr-output-management or
   * kscreen-doctor, blanking the physical monitor is the same protocols used
   * differently, and isolating a session does not involve the session
   * compositor at all. Reporting "virtual displays: unsupported" for a session
   * that can do four of the five is what makes the failures unactionable.
   */
  enum class feature_e {
    virtual_display,  ///< Create a virtual display and have it composited onto.
    client_requested_mode,  ///< Drive it at the geometry the client asked for.
    exclusive_mode,  ///< Blank the physical monitors for the duration of a session.
    multiple_displays,  ///< More than one virtual display in the same session.
    isolated_sessions,  ///< One seat and one compositor per client.
    zero_copy_capture,  ///< Capture over DMA-BUF rather than through a CPU copy.
  };

  /**
   * @brief How well a session supports one feature.
   *
   * `degraded` and `unknown` are deliberately distinct from `unavailable`:
   * "works, but not the way you asked" and "could not be determined" are
   * different messages to a user, and collapsing either into "unsupported" is
   * how a fixable configuration ends up read as a missing capability.
   */
  enum class readiness_e {
    ready,  ///< Verified available in this session.
    degraded,  ///< Usable, but not as asked for - the detail says how.
    unavailable,  ///< Cannot work here; remediation says what would change that.
    unknown,  ///< Could not be probed - never assume this means broken.
  };

  struct FeatureReport {
    feature_e feature;
    readiness_e readiness;
    std::string detail;  ///< Why this verdict, in terms of what was observed.
    std::string remediation;  ///< What the user can do; empty when nothing can be.
  };

  /**
   * @brief What was observed about the session, before any verdict is drawn.
   *
   * Separated from the assessment so the rules that turn observations into
   * advice are a pure function: every combination a user can present - COSMIC
   * without screencopy, Hyprland with the isolation rule missing, an
   * unrecognised compositor that nonetheless speaks wlr-output-management - is
   * then a table row in a test rather than a machine somebody has to own.
   */
  struct SessionFacts {
    compositor_e compositor {compositor_e::unknown};
    // Deliberately two flags rather than one: "not Wayland" and "X11" are
    // different claims, and a session that is neither - a headless service, a
    // daemon started before any window system - must not inherit X11's answers.
    // Reporting such a session as a working X11 one is the failure mode a
    // diagnostic can least afford.
    bool wayland {false};  ///< A Wayland session Hermes will capture from.
    bool x11 {false};  ///< An X11 session, which has its own xrandr layout path.
    bool output_management {false};  ///< zwlr_output_manager_v1 is advertised.
    bool screencopy {false};  ///< zwlr_screencopy_manager_v1 is advertised.
    bool image_copy_capture {false};  ///< ext_image_copy_capture_manager_v1 is advertised.
    bool linux_dmabuf {false};  ///< zwp_linux_dmabuf_v1 is advertised.
    bool kscreen {false};  ///< kscreen-doctor is usable.
    bool mutter {false};  ///< org.gnome.Mutter.DisplayConfig answers.
    bool hermes_kms_present {false};  ///< A Hermes-KMS device was opened.
    bool hermes_kms_multi_output {false};  ///< The device advertises more than one output.
    bool hermes_kms_multi_device {false};  ///< The driver exposes a session-device pool.
    bool drm_seat_isolation {false};  ///< Session DRM cards carry a private ID_SEAT.
    bool isolated_sessions_requested {false};  ///< The user turned isolation on.
    /// Hyprland's control socket is reachable, so Hermes can create a headless
    /// output. Recorded separately from the compositor because a service
    /// started outside the session sees Hyprland running and still cannot
    /// reach it - and that is a fixable configuration, not a missing feature.
    bool hyprland_control {false};
  };

  /** Human-readable names, for logs, diagnostics and the Web UI. */
  std::string featureName(feature_e feature);
  std::string readinessName(readiness_e readiness);

  /**
   * @brief Turn observations into a per-feature verdict with remediation.
   *
   * Pure: it reads @p facts and nothing else, so it is the whole of Hermes'
   * advice and can be tested for every session shape without one existing.
   */
  std::vector<FeatureReport> assessSession(const SessionFacts &facts);

  /** Observe the running session. Safe to call while a stream is running. */
  SessionFacts probeSessionFacts();

  /**
   * @brief Probe, assess and log what this session can and cannot do.
   *
   * Written for the user who only ever sees the log: a working feature is one
   * line, and one that is not carries both the reason and the fix.
   */
  void logSessionAssessment();

  /**
   * @brief Whether Hermes-KMS session cards carry a private DRM seat.
   *
   * Isolation has two halves and they are installed separately: Hermes' own
   * udev rules place a session's input devices on a private seat, while the
   * driver's `72-hermes-kms-session-seats.rules` does the same for its DRM
   * cards. With only the first installed a session still starts, still gets its
   * own input, and shares the host compositor's screen - and every check Hermes
   * performs today passes. This is the missing check: a card with no ID_SEAT is
   * on seat0, where the host compositor claims it.
   */
  bool hermesKmsSeatIsolationActive();

  /**
   * @brief Whether any DRM connector is lighting a monitor right now.
   *
   * A connector counts once something is attached to it and the compositor has
   * bound it to a CRTC - the kernel's own `status` and `enabled` attributes, so
   * the answer does not depend on which compositor is running or whether there
   * is one. A monitor that is unplugged, switched off far enough to drop the
   * link, or disabled in the display settings does not count.
   *
   * @param drm_class The sysfs DRM class directory; tests point it at a fake tree.
   * @param ignored_connector A connector ("Virtual-1") to leave out of the
   *        answer, for asking whether anything *else* is lit.
   * @return std::nullopt when sysfs cannot answer: the directory is unreadable
   *         or lists no card, or nothing is lit and some card exposes no
   *         connector at all - a GPU driven without kernel modesetting, such as
   *         NVIDIA with modeset=0 under X11, lights monitors sysfs never sees.
   */
  std::optional<bool> displayConnectorLit(
    const std::filesystem::path &drm_class = "/sys/class/drm",
    const std::string &ignored_connector = {}
  );

  /**
   * @brief Whether Hermes runs inside a graphical session (Wayland or X11).
   *
   * False when it was started before anyone logged in - by a lingering user
   * manager at boot - or under a session that publishes no display variables,
   * such as gamescope-session.
   */
  bool windowSystemAttached();

  /**
   * @brief Run a shell command and collect its standard output, waiting no
   *        longer than @p timeout for it.
   *
   * For the desktop's own tools, which Hermes calls while holding locks a
   * session cannot start without: one that never answers must cost a feature,
   * not the host.
   *
   * @param timed_out Set to whether the command was stopped for running over.
   * @return The output when the command exited with status 0; std::nullopt
   *         when it failed, could not be started, or ran over - in which case
   *         it and everything it started have been killed.
   */
  std::optional<std::string> boundedCommandOutput(
    const std::string &command,
    std::chrono::milliseconds timeout,
    bool *timed_out = nullptr
  );

  /**
   * @brief Whether a display server is listening where these variables point.
   *
   * Asked of the socket itself, so it holds for any compositor and any way a
   * session was started. A Wayland name is tried first, then a local X
   * display; an X display on another host counts as reachable untested.
   *
   * @param wayland_display WAYLAND_DISPLAY: a socket name under @p runtime_dir, or a path.
   * @param x_display DISPLAY.
   * @param runtime_dir XDG_RUNTIME_DIR.
   */
  bool displayServerReachable(const std::string &wayland_display, const std::string &x_display, const std::string &runtime_dir);

  /**
   * @brief Whether this user has a session of their own, as logind sees it -
   *        graphical or not, so a "yes" does not mean a desktop is up.
   * @return std::nullopt when logind could not be asked.
   */
  std::optional<bool> graphicalSessionPresent();

  /**
   * @brief Whether the session in front on seat0 is a display manager's greeter.
   * @return std::nullopt when logind could not be asked.
   */
  std::optional<bool> greeterHoldsSeat();

  /**
   * @brief Whether Hermes itself runs inside a login session - started from a
   *        terminal or over SSH - rather than as a service of the user manager.
   */
  bool inLoginSession();

  /**
   * @brief The environment the systemd user manager hands to the units it
   *        starts, as "NAME=value" strings.
   *
   * A desktop publishes its display variables there at login, so this is what
   * a Hermes started before that login would have been given had it started
   * after it. std::nullopt when the manager could not be asked.
   */
  std::optional<std::vector<std::string>> userManagerEnvironment();

  /**
   * @brief Wait until some compositor has bound @p connector to a CRTC.
   *
   * @param connector DRM connector name as the driver reports it ("Virtual-1").
   * @param drm_class The sysfs DRM class directory; tests point it at a fake tree.
   * @return true once its `enabled` attribute reads "enabled", false on timeout.
   */
  bool waitForConnectorEnabled(
    const std::string &connector,
    std::chrono::milliseconds timeout,
    const std::filesystem::path &drm_class = "/sys/class/drm"
  );

  /**
   * @brief Whether removing a virtual display would leave the login greeter
   *        with nothing to draw on.
   *
   * SDDM's greeter exits when its last output goes away and is not started
   * again, so a display removed before login takes the login prompt with it.
   * When this says yes the display's Hermes-KMS output is kept connected
   * instead, for the next session to reuse.
   *
   * @param greeter_on_seat A display manager's greeter is the session in front.
   * @param output_lit The output being removed is one a compositor drives.
   * @param another_connector_lit displayConnectorLit() with that output left out.
   */
  bool removalStrandsGreeter(bool greeter_on_seat, bool output_lit, std::optional<bool> another_connector_lit);

  /**
   * @brief The connector of the output being kept for the login greeter, or
   *        empty. It is lit, but it is not a monitor the host has.
   */
  std::string parkedConnector();

  /**
   * @brief Classify a compositor from an XDG_CURRENT_DESKTOP-style value.
   *
   * The variable holds a colon-separated list whose case is not guaranteed
   * ("KDE", "Hyprland", "ubuntu:GNOME"), so it is matched token by token: a
   * substring test would classify a desktop merely *mentioning* another one.
   * A token is accepted when it equals the compositor's desktop name or is a
   * variant of it ("GNOME-Classic").
   *
   * Exposed so the classification can be tested without a session.
   */
  compositor_e compositorFromDesktopNames(const std::string &desktop_names);

  /**
   * @brief Classify the compositor of the running session.
   *
   * Reads XDG_CURRENT_DESKTOP, falls back to XDG_SESSION_DESKTOP, and finally
   * to the sockets a compositor exports whether or not a session file named it:
   * HYPRLAND_INSTANCE_SIGNATURE, SWAYSOCK and WAYFIRE_SOCKET. A session started
   * from a TTY or a bare `exec sway` frequently leaves both desktop variables
   * empty, which is the case that used to reach the generic path unnamed.
   */
  compositor_e sessionCompositor();

  /**
   * @brief Build the Mutter ApplyMonitorsConfig payload that drops a connector.
   *
   * Pure text transformation over an org.gnome.Mutter.DisplayConfig
   * GetCurrentState reply: it keeps every logical monitor except
   * @p virtual_connector, moving the primary flag to the first survivor when the
   * dropped monitor held it. Exposed so the payload - which is submitted to a
   * compositor as an all-or-nothing config - can be validated without GNOME.
   *
   * @param current_state The GetCurrentState reply, as printed by `gdbus call`.
   * @param virtual_connector The connector to remove, e.g. "Virtual-1".
   * @param serial Receives the config serial the payload must be applied with.
   * @param argument Receives the a(iiduba(ssa{sv})) argument.
   * @return true when a repair config was built; false when the connector is
   *         absent from the layout, the reply is unusable, or dropping it would
   *         leave Mutter with no monitor.
   */
  bool buildMutterLayoutWithoutConnector(
    const std::string &current_state,
    const std::string &virtual_connector,
    std::string &serial,
    std::string &argument
  );

  /**
   * @brief Build the Mutter ApplyMonitorsConfig payload that drives a connector
   *        at a requested geometry.
   *
   * Mutter adopts a hotplugged virtual connector on its own, but at whichever
   * mode it prefers. If that is not the mode the streaming client asked for,
   * the compositor scans out one resolution while Hermes captures another and
   * the client receives a black image. This selects the advertised mode that
   * matches @p width x @p height with the closest refresh rate (@p refresh_mhz
   * is in mHz, as Hermes carries it internally; Mutter reports Hz), keeping every
   * other logical monitor as Mutter has it, and appending a logical monitor at
   * the current right edge when Mutter adopted the connector without placing it
   * (Mutter rejects layouts with gaps between logical monitors).
   *
   * Exposed so the payload can be validated without a running GNOME session.
   *
   * @return true when a config was built; false when the reply is unusable, the
   *         connector is absent or does not advertise the geometry, or Mutter
   *         already drives it at that mode (nothing to apply).
   */
  bool buildMutterLayoutWithMode(
    const std::string &current_state,
    const std::string &connector,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    std::string &serial,
    std::string &argument
  );

  /**
   * @brief Build the ApplyMonitorsConfig payload that hands the desktop to
   *        @p connector alone, which is how a monitor is turned off on GNOME:
   *        Mutter disables every connected monitor absent from the config.
   *
   * Exposed so an all-or-nothing payload can be checked without a GNOME
   * session.
   *
   * @return true when a config was built; false when the reply is unusable, the
   *         connector is not being driven, or it already has the desktop to
   *         itself (nothing to apply).
   */
  bool buildMutterExclusiveLayout(
    const std::string &current_state,
    const std::string &connector,
    std::string &serial,
    std::string &argument
  );

  /**
   * @brief Build the payload that clones the primary output onto @p connector.
   *
   * Mutter refuses overlapping logical monitors, so cloning means one logical
   * monitor holding both connectors - and it refuses that unless their modes
   * have identical dimensions. The payload therefore exists only at a
   * resolution the virtual output advertises.
   *
   * @return true when a config was built; false when the reply is unusable, no
   *         shared mode size exists, or the outputs are already mirrored.
   */
  bool buildMutterMirrorLayout(
    const std::string &current_state,
    const std::string &connector,
    std::string &serial,
    std::string &argument
  );

  /**
   * @brief Build the payload that reproduces the layout in @p current_state.
   *
   * This is what a session captures before changing the layout, and submits
   * again when it ends.
   */
  bool buildMutterRestoreLayout(
    const std::string &current_state,
    std::string &serial,
    std::string &argument
  );

  /**
   * @brief A counter bumped whenever the desktop layout changes underneath a
   *        running session.
   *
   * The offsets a capture resolves at start-up are a snapshot: the compositor
   * can move outputs, change their modes or replace a temporary configuration
   * at any time, and the geometry absolute input is measured against then goes
   * quietly wrong. A capture records this value when it starts and reinitialises
   * when it no longer matches, which re-resolves the geometry through the path
   * that already exists for a resolution change.
   *
   * Only the GNOME backend moves it today, and only when built with sd-bus;
   * everywhere else it is constant and the comparison costs nothing.
   */
  uint64_t displayLayoutGeneration();

  /**
   * @brief The ids GNOME's per-device settings path is built from.
   *
   * GNOME binds a touchscreen or tablet to a monitor through a key whose path
   * it derives from the device's vendor and product. These must be the ids
   * libvirtualhid gives Hermes' virtual devices, or the binding addresses a device
   * that does not exist - which fails silently, since nothing errors and touch
   * input simply goes on being placed by guesswork.
   * `platf::VIRTUAL_INPUT_VENDOR_ID` is checked against these at compile time.
   */
  constexpr uint16_t VIRTUAL_INPUT_SETTINGS_VENDOR_ID = 0xBEEF;
  constexpr uint16_t VIRTUAL_INPUT_SETTINGS_PRODUCT_ID = 0xDEAD;

  /**
   * @brief The GNOME `output` value that binds an input device to @p connector.
   *
   * GNOME binds a touchscreen or tablet to one monitor, matching a list of at
   * least three strings against the monitor's EDID vendor, product and serial.
   * The connector is appended as a fourth element, which Mutter uses to
   * disambiguate two monitors sharing an EDID.
   *
   * @return the value to write, or an empty string when the monitor is unknown,
   *         carries no identity at all, or spells one that cannot be put on a
   *         command line safely.
   */
  std::string mutterInputDeviceOutputValue(
    const std::string &current_state,
    const std::string &connector
  );

  /**
   * @brief The relocatable-schema targets whose `output` key binds Hermes' own
   *        touch and pen devices, as `<schema>:<path>`.
   *
   * Mutter derives the path from the device's vendor and product ids, so these
   * only reach Hermes' devices while they match the ids libvirtualhid is given.
   */
  void mutterInputDeviceSettingsTargets(std::string &touch, std::string &pen);

  /**
   * @brief The standard systemd user-bus address for @p uid.
   *
   * Kept independent of the process environment because libsystemd suppresses
   * environment-based bus discovery when Hermes' file capability sets
   * AT_SECURE.
   */
  std::string systemdUserBusAddress(uint32_t uid);

  /**
   * @brief Unlock the active graphical login session for the Hermes user when locked.
   *
   * Uses systemd-logind directly over D-Bus. The graphical session is selected
   * with sd-login rather than from Hermes' own PID because Hermes normally runs
   * as a systemd user service outside the desktop session's process tree.
   *
   * @return true when the session was already unlocked or an unlock request was
   *         accepted; false when no graphical session could be identified or
   *         logind could not be reached.
   */
  bool unlockHostSessionIfLocked();

  /**
   * @brief The names Hermes gives its per-client touch and pen devices.
   *
   * KWin keeps a device's settings, the output it is bound to among them, in a
   * kcminputrc group named after the device's vendor, product and name. The
   * display code has to address that group, so these are named here and
   * libvirtualhid is given the same constants.
   */
  constexpr const char *VIRTUAL_TOUCH_DEVICE_NAME = "Touch passthrough";
  constexpr const char *VIRTUAL_PEN_DEVICE_NAME = "Pen passthrough";

  /**
   * @brief Whether a device KWin reports is one of Hermes' touch or pen devices.
   *
   * Name, vendor and product together, so that neither a real touchscreen nor
   * another program's device that happens to share a name is ever rebound.
   */
  bool isHermesKWinInputDevice(const std::string &name, uint32_t vendor, uint32_t product);

  /**
   * @brief The kreadconfig6 command that prints the output UUID a KWin input
   *        device is bound to. It prints nothing when there is none.
   *
   * @return the command, or an empty string for a device name that cannot be
   *         put on a command line safely.
   */
  std::string buildKWinInputBindingReadCommand(const std::string &device_name);

  /**
   * @brief The kwriteconfig6 command that puts a KWin input device's binding
   *        back to @p previous_uuid, deleting the key when it is empty.
   *
   * The command notifies KWin, which otherwise keeps serving the value it has
   * cached to every device it adds.
   *
   * @return the command, or an empty string when @p previous_uuid is not
   *         spelled like a UUID or the device name is unsafe: a value read
   *         back from the file never reaches a command line unchecked.
   */
  std::string buildKWinInputBindingRestoreCommand(const std::string &device_name, const std::string &previous_uuid);

  /**
   * @brief Where a connector sits on a GNOME desktop, for absolute input.
   *
   * Mutter feeds an absolute pointing device the extents of the whole stage, so
   * a client's coordinates only land on the streamed output once they carry
   * that output's offset within the desktop envelope. Both are read from the
   * logical monitor layout - the space the stage is measured in - which means
   * scale and rotation, not the mode size.
   *
   * The values come back in the connector's own pixel space rather than in
   * logical pixels, so a consumer holding coordinates in the captured mode's
   * pixels can use them unchanged; at scale 1 the two are the same thing.
   *
   * Exposed so the arithmetic can be checked against a captured
   * GetCurrentState reply, without a running GNOME session.
   *
   * @param current_state The GetCurrentState reply, as printed by `gdbus call`.
   * @param connector The connector to locate, e.g. "Virtual-1".
   * @return true when the connector is in the layout and the envelope could be
   *         measured; false leaves the outputs untouched.
   */
  bool mutterDisplayGeometry(
    const std::string &current_state,
    const std::string &connector,
    int &offset_x,
    int &offset_y,
    int &environment_width,
    int &environment_height
  );

  /** @brief A point in KScreen's logical coordinate space. */
  struct kscreen_point_t {
    int x {0};  ///< Logical x.
    int y {0};  ///< Logical y.
  };


  /**
   * @brief Decide where the virtual output goes, in KScreen's logical space.
   *
   * The layout to place against is the one the session is about to restore -
   * @p before, sampled before the connector was hotplugged - and not the one
   * KWin happens to be showing in @p current. KWin keeps a saved setup per
   * output combination and replays it when a connector appears: a combination
   * last used by an exclusive session comes back with the physical monitor
   * disabled and the virtual connector at the origin. Placing against that
   * transient state put the virtual output at 0,0 too, and re-enabling the
   * monitor in the same transaction left both there, so the client received
   * the physical desktop cropped to the mode it had asked for.
   *
   * @p current is still consulted for presence: an output that has since been
   * unplugged reserves no space. When it is empty - kscreen-doctor gave no
   * answer - every output in @p before is taken as present, and when @p before
   * itself yields no anchor the same rule is applied to @p current so a session
   * that started without a usable snapshot still lands beside the desktop.
   *
   * Exposed so the placement can be checked without a running KDE session.
   *
   * @return the position for @p virtual_output.
   */
  kscreen_point_t kscreenVirtualOutputPosition(
    const std::string &virtual_output,
    const std::vector<kscreen_output_t> &before,
    const std::vector<kscreen_output_t> &current,
    virtual_display_layout_e layout
  );

  /**
   * @brief Resolve one KScreen output inside the live desktop envelope.
   *
   * Only connected, enabled outputs form the desktop. KScreen retains an
   * output's old position when its neighbours are disabled, so the envelope
   * has to start at the first live pixel rather than unconditionally at 0,0.
   * Otherwise an exclusive session whose sole output remains at x=3440 is
   * reported as 3440 pixels into a 6000-pixel desktop, and absolute input is
   * shifted when KWin maps it over that sole output.
   *
   * Exposed so layouts captured from kscreen-doctor can be checked without a
   * running KDE session.
   *
   * @return true when @p output_name names an enabled output with a usable
   *         geometry; false leaves the output arguments untouched.
   */
  bool kscreenDisplayGeometry(
    const std::vector<kscreen_output_t> &outputs,
    const std::string &output_name,
    int &offset_x,
    int &offset_y,
    int &environment_width,
    int &environment_height
  );

  /**
   * @brief Build the kscreen-doctor invocation that enables a virtual output,
   *        places it, and drives it at a requested mode.
   *
   * KWin adopts a hotplugged connector at whichever mode it prefers rather than
   * the one the streaming client negotiated: Hermes-KMS marks the client's
   * exact CVT mode preferred but still exposes the standard mode ladder, and
   * KWin has been seen taking 1920x1080 from that ladder for an 854x480
   * session. Because the capture path reports the real scanout, the client then
   * receives a full-resolution stream of a display it asked to be small, so the
   * mode has to be pushed rather than assumed.
   *
   * Every output in @p enabled_before is re-enabled at its own priority and the
   * virtual output takes the next one, keeping the local displays lit. Passing
   * a non-positive component in @p mode_width, @p mode_height or
   * @p mode_refresh_hz omits the mode, which is also how the caller retries a
   * layout that KWin rejected for the mode alone.
   *
   * An output named in @p positions_before is also placed back where it was
   * before the hotplug. Enabling one without saying where it goes leaves KWin
   * free to keep the position from the setup it replayed for the new output
   * combination, which is how a monitor came back on top of the virtual output
   * rather than beside it.
   *
   * Exposed so the invocation can be checked without a running KDE session.
   *
   * @return the complete command line.
   */
  std::string buildKScreenLayoutCommand(
    const std::string &virtual_output,
    const std::map<std::string, int> &enabled_before,
    int target_x,
    int target_y,
    int mode_width,
    int mode_height,
    int mode_refresh_hz,
    const std::map<std::string, kscreen_point_t> &positions_before = {},
    virtual_display_layout_e layout = virtual_display_layout_e::extend
  );

  /** @brief What `kscreen-doctor -j` says about a mode on one output. */
  enum class kscreen_mode_state_e {
    unknown_output,  ///< KWin does not report that output at all.
    not_advertised,  ///< The output exists but offers no such mode.
    advertised,      ///< The mode exists and is not the one being driven.
    current,         ///< KWin already drives the output at that mode.
  };

  /**
   * @brief Find a mode on one output in a `kscreen-doctor -j` reply.
   *
   * Pushing a mode blind gives the same generic failure whether KWin refused a
   * valid request, the connector never advertised the geometry, or it was
   * already being driven at it. Reading the reply first separates those, and
   * the last case removes a needless kscreen-doctor call per session.
   *
   * Refresh rates are compared rounded to whole Hz, which is how kscreen-doctor
   * itself matches a `WxH@R` argument against the mode list: a connector
   * advertising 89.991 Hz is driven by asking for 90.
   *
   * Exposed so the reply can be interpreted without a running KDE session.
   */
  kscreen_mode_state_e kscreenModeState(
    const std::string &json_text,
    const std::string &output,
    int width,
    int height,
    int refresh_hz
  );

  /** KScreen exposes hdr/wcg keys only when the output supports them. */
  struct kscreen_hdr_state_t {
    bool hdr_supported;
    bool hdr;
    bool wcg_supported;
    bool wcg;
  };
  std::optional<kscreen_hdr_state_t> kscreenHdrState(const std::string &json_text, const std::string &output);

  /**
   * @brief What went wrong with a kscreen-doctor layout command, read from its output.
   *
   * kscreen-doctor exits 0 whatever happened: on an error it calls
   * qApp->exit() with a code, then applies the configuration anyway and calls
   * qApp->exit(0) (libkscreen src/doctor/doctor.cpp). Only its output tells.
   * It stops reading the command at the first option it cannot use (an
   * output or mode it cannot find, an invalid value) and applies the options
   * before it, so the layout may be only partly applied; and KWin may refuse
   * the whole configuration ("applying config failed!" and KWin's reason).
   *
   * @param output What kscreen-doctor printed, stdout and stderr together.
   * @return The first line reporting a failure, or nothing when there was none.
   */
  std::optional<std::string> kscreenLayoutFailure(std::string_view output);

  /** What a virtual output streams for a client's HDR request. */
  struct hdr_launch_mode_t {
    bool hdr;
    /// Why an HDR request streams SDR instead; null when nothing fell back.
    const char *sdr_reason;
  };

  /**
   * Stream HDR only when the output offers it and the driver reports each
   * frame's colour, which is how capture tells PQ pixels from SDR ones.
   * Otherwise an HDR request streams SDR, as it did before HDR capture
   * existed, rather than refusing the session.
   */
  hdr_launch_mode_t virtualDisplayHdrMode(bool requested, const kscreen_hdr_state_t &state, bool driver_reports_frame_color);

  /** Match only the owned KDE virtual output to the connecting client's HDR request. */
  bool configureVirtualDisplayHdr(const std::string &displayName, bool hdr);

  /** Activate a virtual output using the current session's display protocol. */
  bool activateVirtualDisplayOutput(const std::string &displayName);

  /**
   * @brief The desktop's primary physical output ("DP-2"), or empty.
   * @details KWin on Wayland only: the connected, enabled output KScreen gives
   * priority 1, unless it is a virtual output. Empty when there is no such
   * output or it can't be determined.
   */
  std::string primaryPhysicalOutputName();

  /**
   * Touch and pen binding for sessions that stream an existing monitor rather
   * than a virtual display. begin/end bracket the session; the KMS capture
   * reports the connector it streams (e.g. "DP-2"), and on KWin the touch and
   * pen devices are bound to that output until the session ends.
   */
  void beginPhysicalOutputSession();
  void endPhysicalOutputSession();
  void notePhysicalCaptureOutput(const std::string &connector_name);

  /**
   * @brief Wake a monitor the compositor has put to sleep.
   * @details KWin on Wayland only. Screens in power saving read as unlit, the
   * same as no monitor at all. A DisplayPort monitor in deep sleep is woken
   * with one read on its AUX channel and waited for, at most 8 seconds, until
   * the compositor has lit it. Otherwise, if KScreen still lists a connected,
   * enabled physical output, the screens are turned back on and the primary
   * one is waited for, at most 3 seconds, until it shows a frame.
   * @return True once that output is scanning out; false if there was nothing
   * to wake or it did not come back.
   */
  bool wakeSleepingMonitor();

  /**
   * Put windows of these classes on the session's virtual output, now and as
   * they appear, until the display is removed. KWin only; elsewhere nothing
   * happens. For an application that reuses a window already open on a
   * physical monitor, such as Steam switching to Big Picture. Gamescope windows
   * must also match a launched PID; other local instances are left alone.
   */
  void placeWindowsOnVirtualDisplay(const std::string &displayName, const std::vector<std::string> &windowClasses, const std::vector<std::uint32_t> &gamescopePids = {});
  /** Enable/restore exclusive layout for an EVDI virtual display. */
  bool enableExclusiveVirtualDisplay(const std::string &displayName);
  void restoreExclusiveVirtualDisplay();

  /**
   * @brief Get the primary display name.
   * @return The name of the primary display.
   */
  std::string getPrimaryDisplay();

  /**
   * @brief Set the primary display by name.
   * @param primaryDeviceName The name of the display to set as primary.
   * @return true if the primary display was set successfully, false otherwise.
   */
  bool setPrimaryDisplay(const char *primaryDeviceName);

  /**
   * @brief Get the HDR status of a display by name.
   * @param displayName The name of the display.
   * @return true if HDR is enabled, false otherwise.
   */
  bool getDisplayHDRByName(const char *displayName);

  /**
   * @brief Set the HDR status of a display by name.
   * @param displayName The name of the display.
   * @param enableAdvancedColor Whether to enable HDR.
   * @return true if the HDR status was set successfully, false otherwise.
   */
  bool setDisplayHDRByName(const char *displayName, bool enableAdvancedColor);

  /**
   * @brief Match displays by a given pattern.
   * @param sMatch The pattern to match.
   * @return A vector of matching display names.
   */
  std::vector<std::string> matchDisplay(const std::string &sMatch);

  /**
   * @brief Check if a display is an EVDI virtual display.
   * @param displayName The name of the display to check.
   * @return true if the display is an EVDI virtual display, false otherwise.
   */
  bool isEvdiDisplay(const std::string &displayName);

  /** Check if a display is a Hermes-KMS virtual display. */
  bool isHermesKmsDisplay(const std::string &displayName);

  /**
   * @brief The Hyprland output name backing a virtual display, or empty.
   *
   * Non-empty only for a display Hyprland created as a headless output, which
   * is also the test for "this display works on this session": a Hermes-KMS or
   * EVDI display in a Hyprland session cannot be composited onto.
   */
  std::string getHyprlandOutputName(const std::string &displayName);

  /**
   * @brief Get the DRM card index for an EVDI display.
   * @param displayName The name of the EVDI display.
   * @return The card index, or -1 if not found or not an EVDI display.
   */
  int getEvdiCardIndex(const std::string &displayName);

  /** Get the DRM card index for a Hermes-KMS display. */
  int getHermesKmsCardIndex(const std::string &displayName);

  /** Check whether a usable Hermes-KMS DRM device exists on this host. */
  bool isHermesKmsDriverPresent();

  /** List the display names of all registered Hermes-KMS virtual displays. */
  std::vector<std::string> listHermesKmsDisplayNames();

  /** Get the primary DRM node path assigned to a Hermes-KMS display. */
  std::string getHermesKmsDevicePath(const std::string &displayName);

  /** Get the stable udev/libseat name assigned to an independent DRM card. */
  std::string getHermesKmsSeatName(const std::string &displayName);

  /**
   * CPU-side BGRA buffer filled directly by libevdi. EVDI is a virtual DRM
   * device rather than a render GPU, so this avoids sending its card through
   * GBM/EGL, which can crash in Mesa when no render node exists.
   */
  class EvdiBuffer {
  public:
    EvdiBuffer(uint32_t width, uint32_t height);
    EvdiBuffer(const EvdiBuffer &) = delete;
    EvdiBuffer &operator=(const EvdiBuffer &) = delete;

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint32_t stride() const { return width_ * 4; }
    uint64_t frame_number() const { return frame_number_.load(std::memory_order_acquire); }
    void *raw_buffer() { return data_.data(); }
    uint64_t copy_to(uint8_t *dst, uint32_t dst_stride) const;
    uint64_t wait_for_update(uint64_t last_frame, std::chrono::milliseconds timeout);
    void begin_write();
    void end_write();
    void mark_updated();

  private:
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::vector<uint8_t> data_;
    uint32_t width_;
    uint32_t height_;
    std::atomic<uint64_t> frame_number_ {0};
  };

  /** Return the active CPU capture buffer for an EVDI virtual display. */
  std::shared_ptr<EvdiBuffer> getEvdiBuffer(const std::string &display_name);

  /**
   * Zero-copy capture of a Hermes-KMS virtual display.
   *
   * The compositor (KWin/GNOME) owns the primary card node and scans out the
   * desktop; this side opens the render node and pulls the current scanout
   * framebuffer as DMA-BUFs via DRM_IOCTL_HERMES_KMS_ACQUIRE_FRAME. No DRM
   * master and no KMS access are required, so it coexists with the compositor.
   */
  struct HermesKmsFrame {
    hermes_kms::color_t color;
    int width {0};
    int height {0};
    uint32_t fourcc {0};
    uint64_t modifier {0};
    uint32_t plane_count {0};
    int dma_buf_fd[4] {-1, -1, -1, -1};
    uint32_t pitch[4] {0, 0, 0, 0};
    uint32_t offset[4] {0, 0, 0, 0};
    int sync_file_fd {-1};
    uint64_t sequence {0};
    long long acquire_ns {0};  ///< Time spent in the ACQUIRE_FRAME ioctl only.

    void close();  ///< Close all owned fds (dma_buf_fd[] and sync_file_fd).
  };

  /** Result of waiting for either independently captured plane to advance. */
  struct HermesKmsUpdate {
    bool frame_ready {false};
    bool cursor_ready {false};
    uint64_t frame_sequence {0};
    uint64_t cursor_sequence {0};
  };

  /** Latest cursor-plane state exported by the generic Hermes-KMS UAPI. */
  struct HermesKmsCursor {
    bool visible {false};
    bool position_valid {false};
    bool geometry_valid {false};
    bool buffer_valid {false};
    int32_t position_x {0};
    int32_t position_y {0};
    int32_t crtc_x {0};
    int32_t crtc_y {0};
    uint32_t crtc_w {0};
    uint32_t crtc_h {0};
    uint32_t src_x {0};  ///< DRM 16.16 fixed point.
    uint32_t src_y {0};  ///< DRM 16.16 fixed point.
    uint32_t src_w {0};  ///< DRM 16.16 fixed point.
    uint32_t src_h {0};  ///< DRM 16.16 fixed point.
    int32_t hotspot_x {0};
    int32_t hotspot_y {0};
    uint32_t width {0};
    uint32_t height {0};
    uint32_t fourcc {0};
    uint64_t modifier {0};
    uint32_t plane_count {0};
    int dma_buf_fd[4] {-1, -1, -1, -1};
    uint32_t pitch[4] {0, 0, 0, 0};
    uint32_t offset[4] {0, 0, 0, 0};
    int sync_file_fd {-1};
    uint64_t sequence {0};
    uint64_t image_sequence {0};

    void close();  ///< Close all owned fds (dma_buf_fd[] and sync_file_fd).
  };

  /**
   * Open the render node of the Hermes-KMS card behind @p display_name.
   * @return a render-node fd >= 0 on success, or -1 on failure.
   */
  int hermesKmsOpenCapture(const std::string &display_name);

  /**
   * Resolve the compositor position of a Hermes-KMS output for absolute input.
   * Returns false when the desktop integration cannot expose a geometry.
   */
  bool getHermesKmsDisplayGeometry(const std::string &display_name,
                                   int &offset_x, int &offset_y,
                                   int &environment_width, int &environment_height);

  /**
   * Query a live scanout with an available framebuffer, optionally waiting up to
   * timeout_ms for the compositor. Never substitute the requested mode for an
   * unready scanout. A zero timeout performs a single query. On failure dimensions
   * are cleared and errno distinguishes EAGAIN (not ready), ETIMEDOUT, and driver
   * errors such as EACCES (unauthorized capture).
   */
  bool hermesKmsCaptureSize(int render_fd, int &width, int &height, uint32_t timeout_ms = 0);

  /**
   * Acquire the current scanout frame as DMA-BUFs. Blocks up to @p timeout_ms
   * for a frame newer than @p after_sequence (pass 0 to take whatever is
   * current). On success @p out owns the returned fds; the caller must call
   * out.close() when done. @return true on success.
   */
  // Query one coherent initial frame/colour snapshot without exporting fds.
  // A legacy driver returns unknown colour state; never infer HDR from fourcc.
  bool hermesKmsCaptureColor(int render_fd, hermes_kms::color_t &color, uint32_t &fourcc);

  /** Whether the driver behind a capture descriptor reports frame colour (UAPI 14). */
  bool hermesKmsReportsFrameColor(int render_fd);

  bool hermesKmsAcquireFrame(int render_fd, uint64_t after_sequence,
                             uint32_t timeout_ms, HermesKmsFrame &out, bool capture_color = false);

  /** Wait until the primary frame or cursor stream advances. */
  bool hermesKmsWaitUpdate(int render_fd, uint64_t after_frame_sequence,
                           uint64_t after_cursor_sequence, uint32_t timeout_ms,
                           HermesKmsUpdate &out);

  /** Acquire current cursor metadata and, when requested, its DMA-BUF. */
  bool hermesKmsAcquireCursor(int render_fd, bool request_buffer,
                              HermesKmsCursor &out);

}  // namespace VDISPLAY

