/**
 * @file src/confighttp.cpp
 * @brief Definitions for the Web UI Config HTTPS server.
 *
 * @todo Authentication, better handling of routes common to nvhttp, cleanup
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <deque>
#include <map>
#include <limits>
#include <optional>
#include <iterator>
#include <cctype>
#include <mutex>
  #include <sys/utsname.h>
  #include <unistd.h>
  #include <cerrno>
  #include <cstring>
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>

// lib includes
#include <boost/algorithm/string.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/filesystem.hpp>
#include <boost/process/v1/search_path.hpp>
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/crypto.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include "audio.h"
#include "config.h"
#include "confighttp.h"
#include "crypto.h"
#include "media_probe.h"
#include "display_device.h"
#include "file_handler.h"
#include "globals.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "stream.h"
#include "stream_history.h"
#include "system_tray.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"
  #include "platform/linux/bounded_command.h"
  #include "platform/linux/game_library.h"
  #include "platform/linux/misc.h"

  #include "platform/linux/prelogin.h"
  #include "platform/linux/stream_power_inhibitors.h"

using namespace std::literals;

namespace confighttp {
  namespace fs = std::filesystem;

  // Defined later; declared here so the web-UI metrics handler can reuse it.
  nlohmann::json hestia_runtime_status_json();

  bool local_api_token_origin_allowed(std::string_view address) {
    try {
      // The fixed ranges only: sharing a subnet with this host does not make a
      // public address private (a PC on a cable modem shares a public /22 with
      // its neighbours), and the console the token is for never runs there.
      return net::from_address_ranges(address) <= net::LAN;
    } catch (const std::exception &) {
      // Authentication policy must fail closed if it is ever handed an address
      // that the network classifier cannot parse.
      return false;
    }
  }

  class HestiaHTTPSServer: public SimpleWeb::ServerBase<SimpleWeb::HTTPS> {
  public:
    HestiaHTTPSServer(const std::string &certification_file, const std::string &private_key_file):
        ServerBase<SimpleWeb::HTTPS>::ServerBase(443),
        context(boost::asio::ssl::context::tls_server) {
      context.set_options(boost::asio::ssl::context::no_tlsv1);
      context.set_options(boost::asio::ssl::context::no_tlsv1_1);
      context.use_certificate_chain_file(certification_file);
      context.use_private_key_file(private_key_file, boost::asio::ssl::context::pem);
    }

    std::function<void(std::shared_ptr<Request>, SSL *)> authenticate_client;

  protected:
    boost::asio::ssl::context context;

    void after_bind() override {
      // Request a client certificate but permit clients that do not have one so
      // the read-only capabilities probe remains available before pairing.
      context.set_verify_mode(boost::asio::ssl::verify_peer | boost::asio::ssl::verify_client_once);
      context.set_verify_callback([](int, boost::asio::ssl::verify_context &) {
        return true;
      });

      // This listener serves both the Hestia API, which identifies callers by their paired
      // certificate, and the config UI, which browsers load. Advertising no acceptable CAs
      // means "any certificate will do", so a browser holding any client certificate at all
      // opens a selection dialog on the config UI — and dismissing it aborts the connection,
      // which surfaces as "Failed to fetch" on the login page. Advertising our own
      // certificate instead gives browsers something to filter their store against; nothing
      // matches, so they send an empty certificate without prompting. Paired Hestia clients
      // present their certificate regardless of what is advertised.
      if (X509 *certificate = SSL_CTX_get0_certificate(context.native_handle())) {
        SSL_CTX_add_client_CA(context.native_handle(), certificate);
      }

      // OpenSSL requires a session id context on any server that authenticates
      // clients and also allows resumption. Without one, resuming a session is a
      // fatal error — "session id context uninitialized" — instead of falling
      // back to a full handshake, and the connection dies mid-request.
      //
      // The first request of a page load negotiates a fresh session and works,
      // so the page renders. The next request tries to resume and is killed,
      // which Chromium reports as ERR_SSL_PROTOCOL_ERROR and fetch() as a bare
      // "Failed to fetch". That is why logging in worked in Firefox but not in
      // Brave, and why only requests made after the page had loaded ever broke.
      static const unsigned char session_id_context[] = "hermes-confighttp";
      SSL_CTX_set_session_id_context(
        context.native_handle(),
        session_id_context,
        sizeof(session_id_context) - 1
      );
    }

    void accept() override {
      auto connection = create_connection(*io_service, context);

      acceptor->async_accept(connection->socket->lowest_layer(), [this, connection](const SimpleWeb::error_code &ec) {
        auto lock = connection->handler_runner->continue_lock();
        if (!lock) {
          return;
        }

        if (ec != SimpleWeb::error::operation_aborted) {
          this->accept();
        }

        auto session = std::make_shared<Session>(config.max_request_streambuf_size, connection);
        if (!ec) {
          boost::asio::ip::tcp::no_delay option(true);
          SimpleWeb::error_code socket_error;
          session->connection->socket->lowest_layer().set_option(option, socket_error);

          session->connection->set_timeout(config.timeout_request);
          session->connection->socket->async_handshake(boost::asio::ssl::stream_base::server, [this, session](const SimpleWeb::error_code &handshake_error) {
            session->connection->cancel_timeout();
            auto lock = session->connection->handler_runner->continue_lock();
            if (!lock) {
              return;
            }

            if (!handshake_error) {
              if (authenticate_client) {
                authenticate_client(session->request, session->connection->socket->native_handle());
              }
              this->read(session);
            } else if (this->on_error) {
              this->on_error(session->request, handshake_error);
            }
          });
        } else if (this->on_error) {
          this->on_error(session->request, ec);
        }
      });
    }
  };

  using https_server_t = HestiaHTTPSServer;
  using args_t = SimpleWeb::CaseInsensitiveMultimap;
  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Response>;
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Request>;

  // Keep the base enum for client operations.
  enum class op_e {
    ADD,    ///< Add client
    REMOVE  ///< Remove client
  };

  // SESSION COOKIE
  std::string sessionCookie;
  static std::chrono::time_point<std::chrono::steady_clock> cookie_creation_time;

  /**
   * @brief A bearer token any local process of this user may present.
   *
   * The Game Mode console has no keyboard to log in with, and a controller is
   * the wrong instrument for a password. It does not need one: it runs as the
   * same user as Hermes, on the same machine, and that user can already read
   * Hermes' credentials file, write its config and ptrace the process. A token
   * readable only by that uid therefore grants nothing that was not already
   * available - it is a convenience over a boundary that does not exist, not a
   * hole in one that does.
   *
   * It lives in the runtime directory, which is tmpfs and mode 0700, so it is
   * gone at reboot and unreadable by other users. It is not a substitute for
   * logging in from a browser: a request carrying it still has to come from this
   * machine or a private/local network, and it is never handed out over HTTP.
   * WAN token authentication stays disabled even when password/cookie login is
   * explicitly enabled from WAN.
   */
  std::string localApiToken;
  std::filesystem::path localApiTokenPath;

  std::filesystem::path local_api_token_path() {
    const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime_dir || !*runtime_dir) {
      return {};
    }
    return std::filesystem::path {runtime_dir} / "hermes" / "local-api.token";
  }

  /** Compare in constant time, so a wrong token cannot be found byte by byte. */
  bool token_matches(std::string_view presented, std::string_view expected) {
    if (expected.empty() || presented.size() != expected.size()) {
      return false;
    }
    unsigned char difference = 0;
    for (size_t index = 0; index < expected.size(); ++index) {
      difference |= static_cast<unsigned char>(presented[index] ^ expected[index]);
    }
    return difference == 0;
  }

  void write_local_api_token() {
    localApiTokenPath = local_api_token_path();
    if (localApiTokenPath.empty()) {
      BOOST_LOG(debug) << "No XDG_RUNTIME_DIR; the local API token is not published."sv;
      return;
    }

    std::error_code ec;
    std::filesystem::create_directories(localApiTokenPath.parent_path(), ec);
    if (ec) {
      BOOST_LOG(warning) << "Could not create "sv << localApiTokenPath.parent_path().string()
                         << ": "sv << ec.message();
      localApiTokenPath.clear();
      return;
    }

    localApiToken = crypto::rand_alphabet(64);

    // Created private and only then written: a token that is briefly
    // world-readable is a token that leaked, however short the window.
    const int fd = ::open(localApiTokenPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    if (fd < 0) {
      BOOST_LOG(warning) << "Could not write "sv << localApiTokenPath.string() << ": "sv << std::strerror(errno);
      localApiToken.clear();
      localApiTokenPath.clear();
      return;
    }
    const auto written = ::write(fd, localApiToken.data(), localApiToken.size());
    ::close(fd);
    if (written != static_cast<ssize_t>(localApiToken.size())) {
      BOOST_LOG(warning) << "Short write publishing the local API token"sv;
      std::filesystem::remove(localApiTokenPath, ec);
      localApiToken.clear();
      localApiTokenPath.clear();
      return;
    }

    BOOST_LOG(info) << "Local API token published at "sv << localApiTokenPath.string()
                    << " for the Game Mode console."sv;
  }

  void remove_local_api_token() {
    if (localApiTokenPath.empty()) {
      return;
    }
    std::error_code ec;
    std::filesystem::remove(localApiTokenPath, ec);
    localApiToken.clear();
    localApiTokenPath.clear();
  }

  /** Whether the request carries the local token in an Authorization header. */
  bool has_local_api_token(req_https_t request) {
    if (localApiToken.empty()) {
      return false;
    }
    const auto header = request->header.find("authorization");
    if (header == request->header.end()) {
      return false;
    }
    constexpr std::string_view prefix = "Bearer ";
    std::string_view value {header->second};
    if (value.size() <= prefix.size() ||
        !boost::algorithm::iequals(value.substr(0, prefix.size()), prefix)) {
      return false;
    }
    if (!token_matches(value.substr(prefix.size()), localApiToken)) {
      return false;
    }

    const auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    if (!local_api_token_origin_allowed(address)) {
      BOOST_LOG(warning) << "Web UI: ["sv << address
                         << "] -- rejected Game Mode token from WAN"sv;
      return false;
    }
    return true;
  }

  // 0 = idle, 1 = running, 2 = succeeded, 3 = failed/cancelled.
  static std::atomic<int> evdi_install_status {0};
  // 0 = idle, 1 = running, 2 = succeeded, 3 = failed/cancelled.
  static std::atomic<int> clipboard_install_status {0};

  static const char *evdi_diagnostic_name(VDISPLAY::EVDI_DIAGNOSTIC diagnostic) {
    switch (diagnostic) {
      case VDISPLAY::EVDI_DIAGNOSTIC::READY:
        return "ready";
      case VDISPLAY::EVDI_DIAGNOSTIC::INITIAL_DEVICE_CONFIGURATION_REQUIRED:
        return "setup_required";
      case VDISPLAY::EVDI_DIAGNOSTIC::LIBRARY_MISSING:
        return "library_missing";
      case VDISPLAY::EVDI_DIAGNOSTIC::MODULE_NOT_INSTALLED:
        return "module_not_installed";
      case VDISPLAY::EVDI_DIAGNOSTIC::MODULE_NOT_LOADED:
        return "module_not_loaded";
      case VDISPLAY::EVDI_DIAGNOSTIC::DKMS_BUILD_FAILED:
        return "dkms_build_failed";
    }

    return "module_not_loaded";
  }

  /**
   * Whether the ports a stream will need are still free.
   *
   * They are only bound when a session starts, so a port another program has
   * taken stays invisible until someone tries to play - and the failure is then
   * felt far away from its cause. Probing them here lets the home page say so
   * while nothing is at stake.
   *
   * While a session is streaming Hermes holds these itself, so the probe would
   * report every one as taken; the answer is empty then rather than wrong.
   */
  static nlohmann::json stream_ports_json() {
    nlohmann::json ports = nlohmann::json::array();
    if (rtsp_stream::session_count() > 0) {
      return ports;
    }

    const auto address_family = net::af_from_enum_string(config::sunshine.address_family);
    const std::pair<const char *, int> checks[] = {
      {"Video", stream::VIDEO_STREAM_PORT},
      {"Control", stream::CONTROL_PORT},
      {"Audio", stream::AUDIO_STREAM_PORT},
    };

    for (const auto &[name, offset] : checks) {
      const auto port = net::map_port(offset);
      ports.push_back({
        {"name", name},
        {"port", port},
        {"available", net::udp_port_available(address_family, port)},
      });
    }
    return ports;
  }


  static nlohmann::json evdi_status_json() {
    const auto status = VDISPLAY::getEvdiStatus();
    nlohmann::json output {
      {"diagnostic", evdi_diagnostic_name(status.diagnostic)},
      {"libraryInstalled", status.library_installed},
      {"libraryLoaded", status.library_loaded},
      {"moduleLoaded", status.module_loaded},
      {"moduleInstalled", status.module_installed},
      {"deviceCount", status.device_count},
      {"sessionType", status.session_type},
      {"exclusiveLayoutSupported", status.exclusive_layout_supported},
      {"outputLayoutBackend", status.output_layout_backend},
      {"libraryVersion", status.library_version},
      {"runningKernel", status.running_kernel},
      {"dkmsKernels", status.dkms_kernels},
      {"activeDisplays", nlohmann::json::array()},
    };

    for (const auto &display : status.active_displays) {
      output["activeDisplays"].push_back({
        {"name", display.name},
        {"clientName", display.client_name},
        {"deviceIndex", display.device_index},
        {"drmCardIndex", display.drm_card_index},
        {"width", display.width},
        {"height", display.height},
        {"fps", display.fps},
        {"frameUpdates", display.frame_updates},
        {"capturePath", "evdi_cpu_buffer"},
        {"zeroCopyCapture", false},
        {"hardwareEncodingAvailable", true},
      });
    }

    return output;
  }

  static const char *hermes_kms_diagnostic_name(VDISPLAY::HERMES_KMS_DIAGNOSTIC diagnostic) {
    switch (diagnostic) {
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::READY:
        return "ready";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::MODULE_NOT_LOADED:
        return "module_not_loaded";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::MODULE_NOT_INSTALLED:
        return "module_not_installed";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::DKMS_BUILD_FAILED:
        return "dkms_build_failed";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::UAPI_TOO_OLD:
        return "uapi_too_old";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::MISSING_CAPABILITIES:
        return "missing_capabilities";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::DEVICE_NODE_MISSING:
        return "device_node_missing";
      case VDISPLAY::HERMES_KMS_DIAGNOSTIC::NO_ACCESS:
        return "no_access";
    }

    return "module_not_loaded";
  }

  /**
   * What this session can and cannot do, feature by feature, with the reason
   * and the fix: the assessment Hermes logs at startup, for the Web UI and
   * the diagnostic report.
   */
  static nlohmann::json session_features_json() {
    auto features = nlohmann::json::array();
    for (const auto &report : VDISPLAY::assessSession(VDISPLAY::probeSessionFacts())) {
      features.push_back({
        {"feature", VDISPLAY::featureName(report.feature)},
        {"readiness", VDISPLAY::readinessName(report.readiness)},
        {"detail", report.detail},
        {"remediation", report.remediation},
      });
    }
    return features;
  }

  /**
   * What is wrong with the Hermes-KMS driver, in a sentence or two, for the
   * preflight and the report. Empty when the driver is ready.
   */
  static std::string hermes_kms_problem(const VDISPLAY::HermesKmsStatus &status) {
    using enum VDISPLAY::HERMES_KMS_DIAGNOSTIC;
    switch (status.diagnostic) {
      case READY:
        return {};
      case MODULE_NOT_INSTALLED:
        return "The Hermes-KMS driver is not installed for the running kernel (" + status.running_kernel + ").";
      case DKMS_BUILD_FAILED:
        return "The Hermes-KMS driver failed to build for the running kernel (" + status.running_kernel +
               "); DKMS's make.log for that kernel says why.";
      case MODULE_NOT_LOADED:
        return "The Hermes-KMS driver is installed but not loaded.";
      case UAPI_TOO_OLD:
        return "The loaded Hermes-KMS driver (" + status.driver_version + ", interface " +
               std::to_string(status.uapi_version) + ") is older than this Hermes needs (interface " +
               std::to_string(status.required_uapi_version) + "). Update the driver.";
      case MISSING_CAPABILITIES:
        return "The loaded Hermes-KMS driver (" + status.driver_version +
               ") lacks features this Hermes needs. Update the driver.";
      case DEVICE_NODE_MISSING:
        return "The Hermes-KMS driver is loaded but created no device.";
      case NO_ACCESS:
        return "The Hermes-KMS driver is loaded, but Hermes may not open " + status.inaccessible_node +
               ". The driver's udev rules give that node to the user logged in at the PC: check that "
               "they are installed and that Hermes runs as that user.";
    }
    return {};
  }

  /** The driver installed is not the one running; empty when they match. */
  static std::string hermes_kms_reload_note(const VDISPLAY::HermesKmsStatus &status) {
    if (!status.reload_needed) {
      return {};
    }
    return "Hermes-KMS " + status.installed_version + " is installed, but " + status.driver_version +
           " is still loaded. Restart the PC to use the installed driver.";
  }

  /** The driver is newer than this Hermes knows; empty otherwise. */
  static std::string hermes_kms_newer_note(const VDISPLAY::HermesKmsStatus &status) {
    if (status.uapi_version <= status.newest_known_uapi_version) {
      return {};
    }
    return "This driver (interface " + std::to_string(status.uapi_version) +
           ") is newer than this Hermes (interface " + std::to_string(status.newest_known_uapi_version) +
           "). That usually works; if virtual displays misbehave, update Hermes.";
  }

  /**
   * Whether the Plasma desktop running now has Hermes-KMS's GPU pairing
   * (hermes-kms-kwin --session), for the setting that turns it on and off.
   * An empty object when Hermes-KMS's launcher is not installed.
   *
   * state: "active", "active_until_login" (turned off, still on this desktop),
   * "needs_login" (turned on, this desktop started without it), "off",
   * "no_desktop" (turned on, nobody is logged into Plasma), or "fell_back"
   * (KWin crashed twice with it; "crashed" says when).
   */
  static nlohmann::json plasma_gpu_pairing_status_json() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists("/usr/lib/hermes-kms/hermes-kms-kwin", ec)) {
      return nlohmann::json::object();
    }
    const auto uid = std::to_string(::getuid());
    const char *runtime_env = std::getenv("XDG_RUNTIME_DIR");
    const fs::path runtime = runtime_env && runtime_env[0] == '/' ? fs::path {runtime_env} : fs::path {"/run/user"} / uid;
    const std::string staged_prefix = (runtime / "hermes-kms-kwin" / "real").string() + "/";

    // Written by the launcher when KWin crashed twice in a row with the pairing.
    std::string crashed;
    if (std::ifstream marker {runtime / "hermes-kms-kwin" / "crashed"}; marker) {
      std::getline(marker, crashed);
      if (crashed.empty()) {
        crashed = "KWin crashed with it";
      }
    }

    // Plasma's KWin is a process of the user service plasma-kwin_wayland.service,
    // in one of the user manager's slices. The paired one runs the staged copy;
    // the installed kwin_wayland carries file capabilities, which keep even its
    // own user from reading its exe link.
    std::optional<bool> desktop_paired;
    const fs::path manager = fs::path {"/sys/fs/cgroup/user.slice"} / ("user-" + uid + ".slice") / ("user@" + uid + ".service");
    fs::directory_iterator slice {manager, ec};
    for (; !ec && slice != fs::directory_iterator {} && !desktop_paired; slice.increment(ec)) {
      std::ifstream procs {slice->path() / "plasma-kwin_wayland.service" / "cgroup.procs"};
      for (std::string pid; !desktop_paired && std::getline(procs, pid);) {
        std::ifstream comm_file {"/proc/" + pid + "/comm"};
        std::string comm;
        std::getline(comm_file, comm);
        if (comm != "kwin_wayland") {
          continue;
        }
        std::error_code exe_ec;
        const auto exe = fs::read_symlink("/proc/" + pid + "/exe", exe_ec).string();
        desktop_paired = !exe_ec && exe.starts_with(staged_prefix);
      }
    }

    // What the launcher reads at the next Plasma login: the switch file Hermes
    // writes on save, not the running setting, which only changes on restart.
    const bool setting = config::plasma_gpu_pairing_switch().value_or(config::video.hermes_kms_plasma_gpu_pairing);
    std::string state;
    if (desktop_paired.value_or(false)) {
      state = setting ? "active" : "active_until_login";
    } else if (!setting) {
      state = "off";
    } else if (!crashed.empty()) {
      state = "fell_back";
    } else {
      state = desktop_paired ? "needs_login" : "no_desktop";
    }
    return {{"state", state}, {"crashed", crashed}, {"desktop", desktop_paired.has_value()}};
  }

  /**
   * Short notices for a client about to stream HDR from the Plasma desktop on a
   * Hermes-KMS virtual display, when that desktop can only send 8-bit frames.
   * The stream still starts; the client shows these briefly. Each is logged.
   */
  static std::vector<std::string> plasma_hdr_notices(bool virtual_display, bool hdr, const std::string &launch_mode) {
    std::vector<std::string> notices;
    if (!hdr) {
      return notices;
    }
    // Said in the log for every HDR prepare, so a missing notice can be traced.
    const char *skipped = nullptr;
    if (!virtual_display) {
      skipped = "the stream is not the Plasma desktop on a virtual display";
    } else if (launch_mode == "gamescope") {
      skipped = "the app runs in Gamescope";
    } else if (config::video.virtual_display_backend != "hermes_kms") {
      skipped = "the virtual display backend is not Hermes-KMS";
    }
    if (skipped) {
      BOOST_LOG(info) << "[HestiaAPI] No 10-bit desktop notice: "sv << skipped << '.';
      return notices;
    }
    const auto status = plasma_gpu_pairing_status_json();
    const auto state = status.value("state", std::string {});
    BOOST_LOG(info) << "[HestiaAPI] Plasma 10-bit desktop for this HDR stream: state="sv << state
                    << " desktop="sv << (status.value("desktop", false) ? "found"sv : "not found"sv);
    if (state == "fell_back" && status.value("desktop", false)) {
      notices.emplace_back("HDR is 8-bit for now: the 10-bit HDR desktop is paused after KWin crashed with it. It is tried again after the host restarts or you log out completely.");
    } else if (state == "needs_login") {
      notices.emplace_back("HDR is 8-bit for now: the 10-bit HDR desktop is on, but it starts at the next Plasma login.");
    } else if (state == "off" && status.value("desktop", false)) {
      notices.emplace_back("HDR is 8-bit: turn on \"10-bit HDR desktop on Hermes-KMS\" in Hermes for 10-bit HDR.");
    }
    for (const auto &notice : notices) {
      BOOST_LOG(warning) << "[HestiaAPI] Notice for the client: "sv << notice;
    }
    return notices;
  }

  static nlohmann::json hermes_kms_status_json() {
    const auto status = VDISPLAY::getHermesKmsStatus();
    nlohmann::json output {
      {"diagnostic", hermes_kms_diagnostic_name(status.diagnostic)},
      {"moduleLoaded", status.module_loaded},
      {"moduleInstalled", status.module_installed},
      {"devicePresent", status.device_present},
      {"cardIndex", status.card_index},
      {"uapiVersion", status.uapi_version},
      {"requiredUapiVersion", status.required_uapi_version},
      {"experimentalMultiOutputEnabled", status.experimental_multi_output_enabled},
      {"multiOutputCapable", status.multi_output_capable},
      {"experimentalIsolatedSessionsEnabled", status.experimental_isolated_sessions_enabled},
      {"multiDeviceCapable", status.multi_device_capable},
      {"deviceCount", status.device_count},
      {"outputCount", status.output_count},
      {"privateSeatBrokerCount", status.private_seat_broker_count},
      {"missingPrivateSeatBrokers", status.missing_private_seat_brokers},
      {"driverVersion", status.driver_version},
      {"runningKernel", status.running_kernel},
      {"dkmsKernels", status.dkms_kernels},
      {"activeDisplays", nlohmann::json::array()},
      {"inaccessibleNode", status.inaccessible_node},
      {"installedVersion", status.installed_version},
      {"reloadNeeded", status.reload_needed},
      {"newestKnownUapiVersion", status.newest_known_uapi_version},
      {"problem", hermes_kms_problem(status)},
      {"reloadNote", hermes_kms_reload_note(status)},
      {"newerNote", hermes_kms_newer_note(status)},
      {"plasmaGpuPairing", plasma_gpu_pairing_status_json()},
    };

    for (const auto &display : status.active_displays) {
      output["activeDisplays"].push_back({
        {"name", display.name},
        {"clientName", display.client_name},
        {"deviceIndex", display.device_index >= 0 ? display.device_index + 1 : 0},
        {"outputIndex", display.output_index >= 0 ? display.output_index + 1 : 0},
        {"drmCardIndex", display.drm_card_index},
        {"width", display.width},
        {"height", display.height},
        {"fps", display.fps},
        {"capturePath", "hermes_kms_dmabuf"},
        {"zeroCopyCapture", true},
        {"hardwareEncodingAvailable", true},
      });
    }

    return output;
  }

  /**
   * What it takes for this host to be reached before anyone logs in, for the
   * home page: silent unless Hermes is set to start at boot.
   */
  static nlohmann::json prelogin_status_json() {
    const auto report = platf::prelogin::report();
    auto checks = nlohmann::json::array();
    for (const auto &check : report.checks) {
      checks.push_back({
        {"id", check.id},
        {"state", platf::prelogin::state_name(check.state)},
        {"title", check.title},
        {"detail", check.detail},
        {"fix", check.fix},
      });
    }
    return {
      {"enabled", report.enabled},
      {"ready", report.ready},
      {"checks", std::move(checks)},
    };
  }

  static nlohmann::json clipboard_status_json() {
    const bool wl_copy_available = !boost::process::v1::search_path("wl-copy").empty();
    const bool wl_paste_available = !boost::process::v1::search_path("wl-paste").empty();
    const bool xclip_available = !boost::process::v1::search_path("xclip").empty();
    const bool wayland_display_available = std::getenv("WAYLAND_DISPLAY") != nullptr;
    const bool x11_display_available = std::getenv("DISPLAY") != nullptr;
    const char *diagnostic = platf::clipboard_available() ? "ready" :
                             wayland_display_available && (!wl_copy_available || !wl_paste_available) ? "wl_clipboard_missing" :
                             x11_display_available && !xclip_available ? "xclip_missing" :
                             (!wayland_display_available && !x11_display_available) ? "desktop_session_unavailable" : "clipboard_unavailable";
    return {
      {"available", platf::clipboard_available()},
      {"diagnostic", diagnostic},
      {"wlCopyAvailable", wl_copy_available},
      {"wlPasteAvailable", wl_paste_available},
      {"xclipAvailable", xclip_available},
      {"waylandDisplayAvailable", wayland_display_available},
      {"x11DisplayAvailable", x11_display_available},
      {"manualInstall", "Arch/CachyOS: sudo pacman -S --needed wl-clipboard xclip\nDebian/Ubuntu: sudo apt install wl-clipboard xclip\nFedora: sudo dnf install wl-clipboard xclip"},
    };
  }

  /**
   * @brief Log the request details.
   * @param request The HTTP request object.
   */
  void print_req(const req_https_t &request) {
    BOOST_LOG(debug) << "METHOD :: "sv << request->method;
    BOOST_LOG(debug) << "DESTINATION :: "sv << request->path;
    for (auto &[name, val] : request->header) {
      BOOST_LOG(debug) << name << " -- " << (name == "Authorization" ? "CREDENTIALS REDACTED" : val);
    }
    BOOST_LOG(debug) << " [--] "sv;
    for (auto &[name, val] : request->parse_query_string()) {
      BOOST_LOG(debug) << name << " -- " << val;
    }
    BOOST_LOG(debug) << " [--] "sv;
  }

  /**
   * @brief Send a response.
   * @param response The HTTP response object.
   * @param output_tree The JSON tree to send.
   * @param headers Additional response headers.
   */
  void send_response(resp_https_t response, const nlohmann::json &output_tree, SimpleWeb::CaseInsensitiveMultimap headers = {}) {
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(output_tree.dump(), headers);
  }

  /**
   * @brief Send a 401 Unauthorized response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void send_unauthorized(resp_https_t response, req_https_t request) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    BOOST_LOG(info) << "Web UI: ["sv << address << "] -- not authorized"sv;
    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_unauthorized;
    nlohmann::json tree;
    tree["status_code"] = code;
    tree["status"] = false;
    tree["error"] = "Unauthorized";
    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"}
    };
    response->write(code, tree.dump(), headers);
  }

  /**
   * @brief Send a redirect response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param path The path to redirect to.
   */
  void send_redirect(resp_https_t response, req_https_t request, const char *path) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    BOOST_LOG(info) << "Web UI: ["sv << address << "] -- redirecting"sv;
    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Location", path},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"}
    };
    response->write(SimpleWeb::StatusCode::redirection_temporary_redirect, headers);
  }

  /**
   * @brief Retrieve the value of a key from a cookie string.
   * @param cookieString The cookie header string.
   * @param key The key to search.
   * @return The value if found, empty string otherwise.
   */
  std::string getCookieValue(const std::string& cookieString, const std::string& key) {
    std::string keyWithEqual = key + "=";
    std::size_t startPos = cookieString.find(keyWithEqual);
    if (startPos == std::string::npos)
      return "";
    startPos += keyWithEqual.length();
    std::size_t endPos = cookieString.find(";", startPos);
    if (endPos == std::string::npos)
      return cookieString.substr(startPos);
    return cookieString.substr(startPos, endPos - startPos);
  }

  /**
   * @brief Check if the IP origin is allowed.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @return True if allowed, false otherwise.
   */
  bool checkIPOrigin(resp_https_t response, req_https_t request) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    auto ip_type = net::from_address(address);
    if (ip_type > http::origin_web_ui_allowed) {
      BOOST_LOG(info) << "Web UI: ["sv << address << "] -- denied"sv;
      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      return false;
    }
    return true;
  }

  /**
   * @brief Authenticate the request.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param needsRedirect Whether to redirect on failure.
   * @return True if authenticated, false otherwise.
   *
   * This function uses session cookies (if set) and ensures they have not expired.
   */
  bool authenticate(resp_https_t response, req_https_t request, bool needsRedirect = false) {
    if (!checkIPOrigin(response, request))
      return false;
    // If credentials not set, redirect to welcome.
    if (config::sunshine.username.empty()) {
      send_redirect(response, request, "/welcome");
      return false;
    }
    // Guard: on failure, redirect if requested.
    auto fg = util::fail_guard([&]() {
      if (needsRedirect) {
        std::string redir_path = "/login?redir=.";
        redir_path += request->path;
        send_redirect(response, request, redir_path.c_str());
      } else {
        send_unauthorized(response, request);
      }
    });
    // Checked after the origin and the first-run redirect, never before: the
    // token is a way for a local process to skip typing a password it already
    // effectively holds, not a way around either of those.
    if (has_local_api_token(request)) {
      fg.disable();
      return true;
    }
    if (sessionCookie.empty())
      return false;
    // Check for expiry
    if (std::chrono::steady_clock::now() - cookie_creation_time > SESSION_EXPIRE_DURATION) {
      sessionCookie.clear();
      return false;
    }
    auto cookies = request->header.find("cookie");
    if (cookies == request->header.end())
      return false;
    auto authCookie = getCookieValue(cookies->second, "auth");
    if (authCookie.empty() ||
        util::hex(crypto::hash(authCookie + config::sunshine.salt)).to_string() != sessionCookie)
      return false;
    fg.disable();
    return true;
  }

  /**
   * @brief Send a 404 Not Found response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void not_found(resp_https_t response, [[maybe_unused]] req_https_t request) {
    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_not_found;
    nlohmann::json tree;
    tree["status_code"] = static_cast<int>(code);
    tree["error"] = "Not Found";
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

    response->write(code, tree.dump(), headers);
  }

  /**
   * @brief Send a 400 Bad Request response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param error_message The error message.
   */
  void bad_request(resp_https_t response, [[maybe_unused]] req_https_t request, const std::string &error_message = "Bad Request") {
    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_bad_request;
    nlohmann::json tree;
    tree["status_code"] = static_cast<int>(code);
    tree["status"] = false;
    tree["error"] = error_message;
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

    response->write(code, tree.dump(), headers);
  }


  /**
   * @brief Validate the request content type and send bad request when mismatch.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param contentType The required content type.
   */
  bool validateContentType(resp_https_t response, req_https_t request, const std::string_view& contentType) {
    auto requestContentType = request->header.find("content-type");
    if (requestContentType == request->header.end()) {
      bad_request(response, request, "Content type not provided");
      return false;
    }

    // Extract the media type part before any parameters (e.g., charset)
    std::string actualContentType = requestContentType->second;
    size_t semicolonPos = actualContentType.find(';');
    if (semicolonPos != std::string::npos) {
      actualContentType = actualContentType.substr(0, semicolonPos);
    }

    // Trim whitespace and convert to lowercase for case-insensitive comparison
    boost::algorithm::trim(actualContentType);
    boost::algorithm::to_lower(actualContentType);

    std::string expectedContentType(contentType);
    boost::algorithm::to_lower(expectedContentType);

    if (actualContentType != expectedContentType) {
      bad_request(response, request, "Content type mismatch");
      return false;
    }
    return true;
  }

  /**
   * @brief Serve a page from the packaged web assets.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param page The file name under the web asset directory.
   * @param extra_headers Response headers to add on top of the common set.
   *
   * A missing asset used to be served as an empty 200: read_file() returns an
   * empty string and only says so at debug level, so the browser rendered a
   * blank page and the log held nothing to explain it. That is what a build or
   * package with the wrong HERMES_ASSETS_DIR looks like from the outside, and
   * it is indistinguishable from the UI itself being broken. Fail loudly with
   * the path we actually looked at instead.
   */
  void send_web_page(
    resp_https_t response,
    req_https_t request,
    const std::string &page,
    const SimpleWeb::CaseInsensitiveMultimap &extra_headers = {}
  ) {
    const std::string path = WEB_DIR + page;
    const std::string content = file_handler::read_file(path.c_str());
    if (content.empty()) {
      BOOST_LOG(error) << "Web UI asset missing or empty: ["sv << path << ']';
      BOOST_LOG(error) << "Hermes was built with assets in ["sv << HERMES_ASSETS_DIR
                       << "]; reinstall the package or rebuild with a matching HERMES_ASSETS_DIR."sv;
      response->write(
        SimpleWeb::StatusCode::server_error_internal_server_error,
        "Web UI assets are missing on the server. See the Hermes log for the expected path."
      );
      return;
    }

    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    headers.insert(extra_headers.begin(), extra_headers.end());
    response->write(content, headers);
  }

  /**
   * @brief Get the index page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getIndexPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "index.html");
  }

  /**
   * @brief Get the PIN page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getPinPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "pin.html");
  }

  /**
   * @brief Get the apps page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getAppsPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "apps.html", {{"Access-Control-Allow-Origin", "https://images.igdb.com/"}});
  }

  /**
   * @brief Get the clients page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getClientsPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "clients.html");
  }

  /**
   * @brief Get the configuration page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getConfigPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "config.html");
  }

  /**
   * @brief Get the password page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getPasswordPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "password.html");
  }

  /**
   * @brief Get the login page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @todo Combine this function with getWelcomePage if appropriate.
   */
  void getLoginPage(resp_https_t response, req_https_t request) {
    if (!checkIPOrigin(response, request)) {
      return;
    }

    if (config::sunshine.username.empty()) {
      send_redirect(response, request, "/welcome");
      return;
    }

    send_web_page(response, request, "login.html");
  }

  /**
   * @brief Get the welcome page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getWelcomePage(resp_https_t response, req_https_t request) {
    print_req(request);

    if (!config::sunshine.username.empty()) {
      send_redirect(response, request, "/");
      return;
    }

    send_web_page(response, request, "welcome.html");
  }

  /**
   * @brief Get the troubleshooting page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getTroubleshootingPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request, true)) {
      return;
    }

    print_req(request);

    send_web_page(response, request, "troubleshooting.html");
  }

  static void send_web_asset_error(resp_https_t response, const fs::path &path) {
    BOOST_LOG(error) << "Couldn't serve Web UI asset: " << path;
    response->write(
      SimpleWeb::StatusCode::server_error_internal_server_error,
      "Unable to read Web UI asset.",
      {{"Content-Type", "text/plain; charset=utf-8"}, {"X-Frame-Options", "DENY"}, {"Content-Security-Policy", "frame-ancestors 'none';"}}
    );
  }

  /**
   * @brief Serve a packaged asset with a complete body or an HTTP error.
   */
  static void send_web_asset(
    resp_https_t response,
    req_https_t request,
    const fs::path &path,
    const std::string &content_type
  ) {
    std::error_code status_error;
    const auto status = fs::status(path, status_error);
    if (status.type() == fs::file_type::not_found) {
      not_found(response, request);
      return;
    }

    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

    std::ifstream in;
    if (!status_error && fs::is_regular_file(status)) {
      in.open(path, std::ios::binary);
    }
    // Read before writing headers so a read error cannot send a malformed 200.
    std::string body;
    char buffer[8192];
    while (in.read(buffer, sizeof(buffer))) {
      body.append(buffer, sizeof(buffer));
    }
    if (!in.is_open() || in.bad() || !in.eof()) {
      send_web_asset_error(response, path);
      return;
    }
    body.append(buffer, in.gcount());
    headers.emplace("Content-Type", content_type);
    response->write(SimpleWeb::StatusCode::success_ok, body, headers);
  }

  /**
   * @brief Get the favicon image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getFaviconImage(resp_https_t response, req_https_t request) {
    print_req(request);

    send_web_asset(response, request, WEB_DIR "images/hermes.ico", "image/x-icon");
  }

  /**
   * @brief Get the Hermes logo image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @todo use mime_types map
   */
  void getHermesLogoImage(resp_https_t response, req_https_t request) {
    print_req(request);

    send_web_asset(response, request, WEB_DIR "images/logo-hermes-45.png", "image/png");
  }

  /**
   * @brief Check if a path is a child of another path.
   * @param base The base path.
   * @param query The path to check.
   * @return True if the path is a child of the base path, false otherwise.
   */
  bool isChildPath(fs::path const &base, fs::path const &query) {
    auto relPath = fs::relative(base, query);
    return !relPath.empty() && *relPath.begin() != fs::path("..");
  }

  /**
   * @brief Get an asset from the node_modules directory.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getNodeModules(resp_https_t response, req_https_t request) try {
    print_req(request);

    fs::path webDirPath(WEB_DIR);
    fs::path nodeModulesPath(webDirPath / "assets");

    // .relative_path is needed to shed any leading slash that might exist in the request path
    auto filePath = fs::weakly_canonical(webDirPath / fs::path(request->path).relative_path());

    // Don't do anything if file does not exist or is outside the assets directory
    if (!isChildPath(filePath, nodeModulesPath)) {
      BOOST_LOG(warning) << "Someone requested a path " << filePath << " that is outside the assets folder";
      bad_request(response, request);
      return;
    }

    if (!fs::exists(filePath)) {
      not_found(response, request);
      return;
    }

    auto relPath = fs::relative(filePath, webDirPath);
    // get the mime type from the file extension mime_types map
    // remove the leading period from the extension
    auto mimeType = mime_types.find(relPath.extension().string().substr(1));
    if (mimeType == mime_types.end()) {
      bad_request(response, request);
      return;
    }
    send_web_asset(response, request, filePath, mimeType->second);
  } catch (const fs::filesystem_error &error) {
    send_web_asset_error(response, error.path1());
  }

  /**
   * @brief Get the live runtime status: encoder, session, and pipeline counters.
   *        The same view the Hestia diagnostics return, behind the normal Web UI
   *        session auth so the dashboard can poll it.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/metrics| GET| null}
   */
  void getMetrics(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);
    send_response(response, hestia_runtime_status_json());
  }

  /**
   * @brief Get the list of available applications.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps| GET| null}
   */
  void getApps(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::string content = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json file_tree = nlohmann::json::parse(content);

      file_tree["current_app"] = proc::proc.get_running_app_uuid();
      file_tree["host_uuid"] = http::unique_id;
      file_tree["host_name"] = config::nvhttp.sunshine_name;

      send_response(response, file_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "GetApps: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief List the games installed in Steam and Lutris, to add as apps.
   *
   * Reads native Steam (`~/.local/share/Steam`, `~/.steam/steam`) and Flatpak
   * Steam, and asks Lutris (native or Flatpak) for its installed games. Each
   * game comes with the command that starts it; nothing is added here.
   *
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/library| GET| null}
   */
  void getLibrary(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json games = nlohmann::json::array();
    namespace library = platf::game_library;
    const char *home_env = std::getenv("HOME");
    const std::filesystem::path home {home_env ? home_env : ""};
    std::vector<library::game_t> found;
    const auto add = [&found](std::vector<library::game_t> more) {
      std::ranges::move(more, std::back_inserter(found));
    };

    // ~/.steam/steam is usually a link to ~/.local/share/Steam; a game seen
    // twice is listed once.
    for (const auto &root : {home / ".local/share/Steam", home / ".steam/steam"}) {
      std::error_code ec;
      if (std::filesystem::is_directory(root / "steamapps", ec)) {
        add(library::steam_games(root, "steam"));
      }
    }
    if (std::error_code ec; std::filesystem::is_directory(home / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps", ec)) {
      add(library::steam_games(home / ".var/app/com.valvesoftware.Steam/.local/share/Steam", "flatpak run com.valvesoftware.Steam"));
    }

    std::string lutris;
    if (!boost::process::v1::search_path("lutris").empty()) {
      lutris = "lutris";
    } else if (std::error_code ec; std::filesystem::is_directory(home / ".var/app/net.lutris.Lutris", ec) &&
                                   !boost::process::v1::search_path("flatpak").empty()) {
      lutris = "flatpak run net.lutris.Lutris";
    }
    if (!lutris.empty()) {
      bool timed_out = false;
      const auto output = platf::bounded_command::output(lutris + " --list-games --installed --json </dev/null 2>/dev/null", std::chrono::seconds {30}, &timed_out);
      if (output) {
        add(library::lutris_games(*output, lutris));
      } else {
        BOOST_LOG(warning) << "Library: couldn't list Lutris' games"sv << (timed_out ? " (no answer in 30 s)"sv : ""sv);
      }
    }

    for (const auto &game : library::merge(std::move(found))) {
      games.push_back({{"source", game.source}, {"id", game.id}, {"name", game.name}, {"cmd", game.cmd}});
    }

    nlohmann::json output_tree;
    output_tree["games"] = std::move(games);
    send_response(response, output_tree);
  }

  /**
   * @brief Save an application. To save a new application the UUID must be empty.
   *        To update an existing application, you must provide the current UUID of the application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "name": "Application Name",
   *   "output": "Log Output Path",
   *   "cmd": "Command to run the application",
   *   "exclude-global-prep-cmd": false,
   *   "elevated": false,
   *   "auto-detach": true,
   *   "wait-all": true,
   *   "exit-timeout": 5,
   *   "prep-cmd": [
   *     {
   *       "do": "Command to prepare",
   *       "undo": "Command to undo preparation",
   *       "elevated": false
   *     }
   *   ],
   *   "detached": [
   *     "Detached command"
   *   ],
   *   "image-path": "Full path to the application image. Must be a png file.",
   *   "uuid": "aaaa-bbbb"
   * }
   * @endcode
   *
   * @api_examples{/api/apps| POST| {"name":"Hello, World!","uuid": "aaaa-bbbb"}}
   */
  void saveApp(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();

    BOOST_LOG(info) << config::stream.file_apps;
    try {
      // TODO: Input Validation

      // Read the input JSON from the request body.
      nlohmann::json inputTree = nlohmann::json::parse(ss.str());

      // Read the existing apps file.
      std::string content = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json fileTree = nlohmann::json::parse(content);

      // Migrate/merge the new app into the file tree.
      proc::migrate_apps(&fileTree, &inputTree);

      // Write the updated file tree back to disk.
      file_handler::write_file(config::stream.file_apps.c_str(), fileTree.dump(4));
      proc::refresh(config::stream.file_apps);

      // Prepare and send the output response.
      nlohmann::json outputTree;
      outputTree["status"] = true;
      send_response(response, outputTree);
    }
    catch (std::exception &e) {
      BOOST_LOG(warning) << "SaveApp: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Close the currently running application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps/close| POST| null}
   */
  void closeApp(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    proc::proc.terminate();
    nlohmann::json output_tree;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief Reorder applications.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps/reorder| POST| {"order": ["aaaa-bbbb", "cccc-dddd"]}}
   */
  void reorderApps(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();

      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;

      // Read the existing apps file.
      std::string content = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json fileTree = nlohmann::json::parse(content);

      // Get the desired order of UUIDs from the request.
      if (!input_tree.contains("order") || !input_tree["order"].is_array()) {
        throw std::runtime_error("Missing or invalid 'order' array in request body");
      }
      const auto& order_uuids_json = input_tree["order"];

      // Get the original apps array from the fileTree.
      // Default to an empty array if "apps" key is missing or if it's present but not an array (after logging an error).
      nlohmann::json original_apps_list = nlohmann::json::array();
      if (fileTree.contains("apps")) {
        if (fileTree["apps"].is_array()) {
          original_apps_list = fileTree["apps"];
        } else {
          // "apps" key exists but is not an array. This is a malformed state.
          BOOST_LOG(error) << "ReorderApps: 'apps' key in apps configuration file ('" << config::stream.file_apps
                           << "') is present but not an array.";
          throw std::runtime_error("'apps' in file is not an array, cannot reorder.");
        }
      } else {
        // "apps" key is missing. Treat as an empty list. Reordering an empty list is valid.
        BOOST_LOG(debug) << "ReorderApps: 'apps' key missing in apps configuration file ('" << config::stream.file_apps
                         << "'). Treating as an empty list for reordering.";
        // original_apps_list is already an empty array, so no specific action needed here.
      }

      nlohmann::json reordered_apps_list = nlohmann::json::array();
      std::vector<bool> item_moved(original_apps_list.size(), false);

      // Phase 1: Place apps according to the 'order' array from the request.
      // Iterate through the desired order of UUIDs.
      for (const auto& uuid_json_value : order_uuids_json) {
        if (!uuid_json_value.is_string()) {
          BOOST_LOG(warning) << "ReorderApps: Encountered a non-string UUID in the 'order' array. Skipping this entry.";
          continue;
        }
        std::string target_uuid = uuid_json_value.get<std::string>();
        bool found_match_for_ordered_uuid = false;

        // Find the first unmoved app in the original list that matches the current target_uuid.
        for (size_t i = 0; i < original_apps_list.size(); ++i) {
          if (item_moved[i]) {
            continue; // This specific app object has already been placed.
          }

          const auto& app_item = original_apps_list[i];
          // Ensure the app item is an object and has a UUID to match against.
          if (app_item.is_object() && app_item.contains("uuid") && app_item["uuid"].is_string()) {
            if (app_item["uuid"].get<std::string>() == target_uuid) {
              reordered_apps_list.push_back(app_item); // Add the found app object to the new list.
              item_moved[i] = true;                    // Mark this specific object as moved.
              found_match_for_ordered_uuid = true;
              break; // Found an app for this UUID, move to the next UUID in the 'order' array.
            }
          }
        }

        if (!found_match_for_ordered_uuid) {
          // This means a UUID specified in the 'order' array was not found in the original_apps_list
          // among the currently available (unmoved) app objects.
          // Per instruction "If the uuid is missing from the original json file, omit it."
          BOOST_LOG(debug) << "ReorderApps: UUID '" << target_uuid << "' from 'order' array not found in available apps list or its matching app was already processed. Omitting.";
        }
      }

      // Phase 2: Append any remaining apps from the original list that were not explicitly ordered.
      // These are app objects that were not marked 'item_moved' in Phase 1.
      for (size_t i = 0; i < original_apps_list.size(); ++i) {
        if (!item_moved[i]) {
          reordered_apps_list.push_back(original_apps_list[i]);
        }
      }

      // Update the fileTree with the new, reordered list of apps.
      fileTree["apps"] = reordered_apps_list;

      // Write the modified fileTree back to the apps configuration file.
      file_handler::write_file(config::stream.file_apps.c_str(), fileTree.dump(4));

      // Notify relevant parts of the system that the apps configuration has changed.
      proc::refresh(config::stream.file_apps);

      output_tree["status"] = true;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "ReorderApps: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Delete an application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps/delete | POST| { uuid: 'aaaa-bbbb' }}
   */
  void deleteApp(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());

      // Check for required uuid field in body
      if (!input_tree.contains("uuid") || !input_tree["uuid"].is_string()) {
        bad_request(response, request, "Missing or invalid uuid in request body");
        return;
      }
      auto uuid = input_tree["uuid"].get<std::string>();

      // Read the apps file into a nlohmann::json object.
      std::string content = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json fileTree = nlohmann::json::parse(content);

      // Remove any app with the matching uuid directly from the "apps" array.
      if (fileTree.contains("apps") && fileTree["apps"].is_array()) {
        auto& apps = fileTree["apps"];
        apps.erase(
          std::remove_if(apps.begin(), apps.end(), [&uuid](const nlohmann::json& app) {
            return app.value("uuid", "") == uuid;
          }),
          apps.end()
        );
      }

      // Write the updated JSON back to the file.
      file_handler::write_file(config::stream.file_apps.c_str(), fileTree.dump(4));
      proc::refresh(config::stream.file_apps);

      // Prepare and send the response.
      nlohmann::json outputTree;
      outputTree["status"] = true;
      send_response(response, outputTree);
    }
    catch (std::exception &e) {
      BOOST_LOG(warning) << "DeleteApp: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get the list of paired clients.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/clients/list| GET| null}
   */
  void getClients(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json named_certs = nvhttp::get_all_clients();
    nlohmann::json output_tree;
    output_tree["named_certs"] = named_certs;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief Update client information.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "uuid": "<uuid>",
   *   "name": "<Friendly Name>",
   *   "display_mode": "1920x1080x59.94",
   *   "do": [ { "cmd": "<command>", "elevated": false }, ... ],
   *   "undo": [ { "cmd": "<command>", "elevated": false }, ... ],
   *   "perm": <uint32_t>,
   *   "allow_direct_internet": false
   * }
   * @endcode
   */
  void updateClient(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;
      std::string uuid = input_tree.value("uuid", "");
      std::string name = input_tree.value("name", "");
      std::string display_mode = input_tree.value("display_mode", "");
      bool enable_legacy_ordering = input_tree.value("enable_legacy_ordering", true);
      bool allow_client_commands = input_tree.value("allow_client_commands", true);
      bool always_use_virtual_display = input_tree.value("always_use_virtual_display", false);
      std::optional<bool> allow_direct_internet;
      if (input_tree.contains("allow_direct_internet")) {
        allow_direct_internet = input_tree.at("allow_direct_internet").get<bool>();
      }
      auto do_cmds = nvhttp::extract_command_entries(input_tree, "do");
      auto undo_cmds = nvhttp::extract_command_entries(input_tree, "undo");
      auto perm = static_cast<crypto::PERM>(input_tree.value("perm", static_cast<uint32_t>(crypto::PERM::_no)) & static_cast<uint32_t>(crypto::PERM::_all));
      output_tree["status"] = nvhttp::update_device_info(
        uuid,
        name,
        display_mode,
        do_cmds,
        undo_cmds,
        perm,
        enable_legacy_ordering,
        allow_client_commands,
        always_use_virtual_display,
        allow_direct_internet
      );
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Update Client: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Unpair a client.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *  "uuid": "<uuid>"
   * }
   * @endcode
   *
   * @api_examples{/api/clients/unpair| POST| {"uuid":"1234"}}
   */
  void unpair(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;
      std::string uuid = input_tree.value("uuid", "");
      output_tree["status"] = nvhttp::unpair_client(uuid);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Unpair: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Unpair all clients.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/clients/unpair-all| POST| null}
   */
  void unpairAll(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    nvhttp::erase_all_clients();
    proc::proc.terminate();
    nlohmann::json output_tree;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief Get the configuration settings.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  nlohmann::json computed_config_json() {
    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["platform"] = "linux";
    output_tree["version"] = PROJECT_VERSION;
    output_tree["version_commit"] = PROJECT_VERSION_COMMIT;
    output_tree["vdisplayStatus"] = (int)proc::vDisplayDriverStatus;
    output_tree["streamPorts"] = stream_ports_json();
    output_tree["evdiSetupRequired"] = VDISPLAY::needsInitialDeviceConfiguration();
    output_tree["evdiInfo"] = evdi_status_json();
    output_tree["evdiDiagnostic"] = output_tree["evdiInfo"]["diagnostic"];
    output_tree["hermesKmsInfo"] = hermes_kms_status_json();
    output_tree["hermesKmsDiagnostic"] = output_tree["hermesKmsInfo"]["diagnostic"];
    output_tree["clipboardInfo"] = clipboard_status_json();
    output_tree["preloginInfo"] = prelogin_status_json();
    const auto power = platf::stream_power_inhibitor_status();
    output_tree["powerInhibitors"] = {
      {"supported", power.supported},
      {"sleepIdle", power.sleep_idle},
      {"shutdown", power.shutdown},
    };
    return output_tree;
  }

  nlohmann::json &overlay_config_file(nlohmann::json &response, const std::unordered_map<std::string, std::string> &file_values) {
    for (const auto &[name, value] : file_values) {
      // The response is authoritative for what it computed. config::parse_config
      // yields strings and nothing else, so letting one of these through does
      // not merely report a stale value - it changes the field's type, and the
      // home page reads streamPorts as an array.
      if (response.contains(name)) {
        continue;
      }
      response[name] = value;
    }
    return response;
  }

  /**
   * @brief Get the current configuration: the computed values Hermes is running
   *        with, overlaid with what the configuration file sets explicitly.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/config| GET| null}
   */
  void getConfig(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    auto output_tree = computed_config_json();
    const auto vars = config::parse_config(file_handler::read_file(config::sunshine.config_file.c_str()));
    send_response(response, overlay_config_file(output_tree, vars));
  }

  /**
   * @brief Return the static Hestia extension capabilities.
   *
   * This endpoint is deliberately read-only and unauthenticated so clients can
   * detect Hermes before an extension authentication flow is available. It does
   * not expose host state or permit any host-control operation.
   */
  void getHestiaCapabilities(resp_https_t response, req_https_t request) {
    print_req(request);

    send_response(response, hestia_capabilities_json());
  }

  nlohmann::json hestia_capabilities_json() {
    nlohmann::json capabilities {
      {"ok", true},
      {"server_name", "Hermes"},
      // "base" is a protocol-compatibility identifier the Hestia client checks
      // against a fixed value ("Apollo"); it is NOT visible branding. Renaming
      // it breaks the Hestia handshake (client reports "base is incompatible"
      // and falls back to legacy mode), so it must stay "Apollo".
      {"base", "Apollo"},
      {"hestia_protocol", 1},
      {"min_client_protocol", 1},
      {"max_client_protocol", 1},
      // Same version the web UI and the log report (the VERSION file, plus
      // the commit suffix on non-release branches), so clients show the
      // Hermes version the user actually installed.
      {"server_version", PROJECT_VERSION},
      {"compatibility", {
        {"gamestream", true},
        {"moonlight", true},
        {"sunshine", true},
      }},
      {"features", {
        {"virtual_display", true},
        {"virtual_display_backend", {"evdi", "hermes_kms"}},
        {"hermes_kms_multi_output", {
          {"supported", true},
          {"experimental", true},
          {"max_outputs", 8},
        }},
        {"hermes_kms_isolated_sessions", {
          {"status", "prototype"},
          {"experimental", true},
          {"profiles", {"application", "desktop"}},
          {"max_sessions", 8},
        }},
        {"kde_kscreen", true},
        {"display_recovery", true},
        {"client_resolution_matching", true},
        {"client_fps_matching", true},
        {"hdr_mode_control", true},
        {"scale_factor", true},
        {"gamescope_session", !boost::process::v1::search_path("gamescope").empty()},
        {"server_commands", true},
        {"clipboard_sync", platf::clipboard_available()},
        {"permission_system", true},
      }},
      {"limits", {
        {"max_width", 7680},
        {"max_height", 4320},
        {"max_fps", 120},
        {"supported_fps", {30, 40, 45, 60, 90, 120}},
        {"supported_codecs", {"h264", "hevc", "av1"}},
      }},
    };

    if (config::video.pyrowave && video::pyrowave_available()) {
      capabilities["limits"]["supported_codecs"].push_back("pyrowave");
    }

    return capabilities;
  }

  void send_hestia_error(resp_https_t response, SimpleWeb::StatusCode status, const char *code, const char *message) {
    const nlohmann::json output {
      {"ok", false},
      {"error", {
        {"code", code},
        {"message", message},
      }},
    };
    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"},
    };
    response->write(status, output.dump(), headers);
  }

  std::shared_ptr<crypto::named_cert_t> authenticate_hestia_paired_client(const resp_https_t &response, const req_https_t &request) {
    auto client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);
    if (!client) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_unauthorized, "unauthorized", "A paired client certificate is required");
      return {};
    }
    if (!net::paired_client_origin_allowed(client->allow_direct_internet.load(), request->remote_endpoint().address())) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_forbidden, "wan_access_disabled", "Direct Internet connections are disabled for this device in Hermes Device Management.");
      return {};
    }
    return client;
  }

  bool authenticate_hestia_client(resp_https_t response, req_https_t request, crypto::PERM permission, const char *operation) {
    auto client = authenticate_hestia_paired_client(response, request);
    if (!client) {
      return false;
    }

    if (!(client->perm & permission)) {
      BOOST_LOG(info) << "[HestiaAPI] permission denied for " << operation << " client=" << client->uuid;
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_forbidden, "permission_denied", "This client does not have the required permission");
      return false;
    }

    return true;
  }

  void start_hestia_media_probe(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::launch, "media probe")) {
      return;
    }
    using SimpleWeb::StatusCode;
    const auto body = request->content.string();
    try {
      const auto input = body.size() <= 256 ? nlohmann::json::parse(body) : nlohmann::json {};
      if (!input.is_object() || !input.contains("bitrate_kbps") || !input["bitrate_kbps"].is_number_unsigned() ||
          !input.contains("packet_size") || !input["packet_size"].is_number_unsigned()) {
        send_hestia_error(response, StatusCode::client_error_bad_request, "invalid_request", "Expected bitrate_kbps and packet_size");
        return;
      }
      const auto bitrate = input["bitrate_kbps"].get<std::uint64_t>();
      const auto packet_size = input["packet_size"].get<std::uint64_t>();
      if (bitrate < 1000 || bitrate > media_probe::max_kbps || (packet_size != 1024 && packet_size != 1392)) {
        send_hestia_error(response, StatusCode::client_error_bad_request, "invalid_request", "Unsupported bitrate or packet size");
        return;
      }
      const auto local = net::normalize_address(request->local_endpoint().address());
      const auto peer = net::normalize_address(request->remote_endpoint().address());
      const auto offer = media_probe::start(local, peer, bitrate, packet_size, net::map_port(media_probe::port_offset));
      if (!offer) {
        send_hestia_error(response, StatusCode::server_error_service_unavailable, "probe_unavailable", "UDP media probe is busy or could not bind its configured port");
        return;
      }
      const std::string key {util::hex(offer->key, true).to_string_view()};
      const nlohmann::json result {
        {"port", offer->port},
        {"key", key},
        {"packets", offer->packets},
        {"interval_ms", media_probe::interval.count()},
      };
      response->write(result.dump(), {{"Content-Type", "application/json"}, {"Cache-Control", "no-store"}});
    } catch (const nlohmann::json::exception &) {
      send_hestia_error(response, StatusCode::client_error_bad_request, "invalid_request", "Invalid media probe request");
    } catch (const std::exception &) {
      send_hestia_error(response, StatusCode::server_error_service_unavailable, "probe_unavailable", "Could not start the UDP media probe");
    }
  }

  bool hestia_has_exact_keys(const nlohmann::json &object, const std::set<std::string> &keys) {
    if (!object.is_object() || object.size() != keys.size()) {
      return false;
    }

    for (auto it = object.begin(); it != object.end(); ++it) {
      if (!keys.contains(it.key())) {
        return false;
      }
    }

    return true;
  }

  bool hestia_is_positive_integer(const nlohmann::json &value) {
    return value.is_number_integer() && value.get<int>() > 0;
  }

  bool hestia_is_one_of(const nlohmann::json &value, const std::set<std::string> &values) {
    return value.is_string() && values.contains(value.get<std::string>());
  }

  bool validate_hestia_session_prepare(const nlohmann::json &request, std::string &error) {
    static const std::set<std::string> request_keys {
      "client", "stream", "virtual_display", "app",
    };
    static const std::set<std::string> client_keys {
      "name", "version", "platform", "display_width", "display_height", "refresh_rate", "hdr",
    };
    static const std::set<std::string> stream_keys {
      "requested_width", "requested_height", "requested_fps", "codec", "bitrate_kbps", "hdr_mode", "scale_factor",
    };
    static const std::set<std::string> virtual_display_keys {
      "enabled", "backend", "desktop_integration", "recover_physical_monitor",
    };
    static const std::set<std::string> app_keys {
      "id", "launch_mode",
    };

    if (!hestia_has_exact_keys(request, request_keys)) {
      error = "Request must contain only client, stream, virtual_display, and app";
      return false;
    }

    const auto &client = request["client"];
    if (!hestia_has_exact_keys(client, client_keys) || !client["name"].is_string() ||
        !client["version"].is_string() || !hestia_is_one_of(client["platform"], {"linux", "windows", "macos", "steamdeck", "unknown"}) ||
        !hestia_is_positive_integer(client["display_width"]) || !hestia_is_positive_integer(client["display_height"]) ||
        !hestia_is_positive_integer(client["refresh_rate"]) || !client["hdr"].is_boolean()) {
      error = "Invalid client object";
      return false;
    }

    const auto &stream = request["stream"];
    if (!hestia_has_exact_keys(stream, stream_keys) || !hestia_is_positive_integer(stream["requested_width"]) ||
        !hestia_is_positive_integer(stream["requested_height"]) || !hestia_is_positive_integer(stream["requested_fps"]) ||
        !hestia_is_one_of(stream["codec"], {"h264", "hevc", "av1", "pyrowave"}) || !hestia_is_positive_integer(stream["bitrate_kbps"]) ||
        !hestia_is_one_of(stream["hdr_mode"], {"sdr", "hdr"}) || !hestia_is_positive_integer(stream["scale_factor"])) {
      error = "Invalid stream object";
      return false;
    }

    const int requested_width = stream["requested_width"].get<int>();
    const int requested_height = stream["requested_height"].get<int>();
    const int requested_fps = stream["requested_fps"].get<int>();
    const int scale_factor = stream["scale_factor"].get<int>();
    static const std::set<int> supported_fps {30, 40, 45, 60, 90, 120};
    if (requested_width > 7680 || requested_height > 4320 || !supported_fps.contains(requested_fps) || scale_factor > 500) {
      error = "Requested stream settings exceed host limits";
      return false;
    }

    const auto &virtual_display = request["virtual_display"];
    if (!hestia_has_exact_keys(virtual_display, virtual_display_keys) || !virtual_display["enabled"].is_boolean() ||
        !hestia_is_one_of(virtual_display["backend"], {"auto", "evdi", "hermes_kms", "none"}) ||
        !hestia_is_one_of(virtual_display["desktop_integration"], {"auto", "kde_kscreen", "none"}) ||
        !virtual_display["recover_physical_monitor"].is_boolean()) {
      error = "Invalid virtual_display object";
      return false;
    }

    const auto &app = request["app"];
    if (!hestia_has_exact_keys(app, app_keys) || !app["id"].is_string() ||
        !hestia_is_one_of(app["launch_mode"], {"normal", "desktop", "steam_big_picture", "gamescope", "custom"})) {
      error = "Invalid app object";
      return false;
    }

    return true;
  }

  /**
   * @brief Store settings for a paired Hestia client's next stream launch.
   *
   * The normal GameStream launch path consumes the short-lived settings and
   * creates a virtual display only when the stream actually begins.
   *
   * The response's `settings` says what that launch will apply for the
   * requested app, so the client can show where a host setting overrides
   * its own: for `virtual_display` and `scale_factor`, the `requested` and
   * `effective` values and the `source` that decided (`client`,
   * `app_forced` for an app that forces its setting, `app` or
   * `host_default` when the client's value is not used, `headless`, or
   * `isolated_session` for an app that always runs on a display of its own).
   * It is null when no app has the requested id.
   */
  void prepare_hestia_session(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::launch, "session prepare")) {
      return;
    }

    auto content_type = request->header.find("content-type");
    if (content_type == request->header.end() || !boost::istarts_with(content_type->second, "application/json")) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Content-Type must be application/json");
      return;
    }

    try {
      const nlohmann::json input = nlohmann::json::parse(request->content.string());
      std::string validation_error;
      if (!validate_hestia_session_prepare(input, validation_error)) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", validation_error.c_str());
        return;
      }

      const auto &stream = input["stream"];
      const auto &virtual_display = input["virtual_display"];
      const auto &app = input["app"];
      if (stream["codec"] == "pyrowave" &&
          (!config::video.pyrowave || !video::pyrowave_available())) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "unsupported_codec", "PyroWave is not enabled or unavailable on this host");
        return;
      }
      if (stream["codec"] == "pyrowave" && stream["hdr_mode"] != "sdr") {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "unsupported_codec_mode", "PyroWave currently supports SDR streams only");
        return;
      }
      if (app["launch_mode"] == "gamescope" && boost::process::v1::search_path("gamescope").empty()) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "unsupported_feature", "Gamescope is not available on this host");
        return;
      }
      const auto client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);
      nvhttp::store_hestia_session_prepare(client->uuid, {
        .virtual_display = virtual_display["enabled"].get<bool>(),
        .width = stream["requested_width"].get<int>(),
        .height = stream["requested_height"].get<int>(),
        .fps = stream["requested_fps"].get<int>(),
        .hdr = stream["hdr_mode"] == "hdr",
        .scale_factor = stream["scale_factor"].get<uint32_t>(),
        .launch_mode = app["launch_mode"].get<std::string>(),
      });
      BOOST_LOG(debug) << "[HestiaAPI] session prepare requested: width=" << stream["requested_width"]
                       << " height=" << stream["requested_height"] << " fps=" << stream["requested_fps"]
                       << " virtual_display=" << virtual_display["enabled"]
                       << " launch_mode=" << app["launch_mode"]
                       << " client_name=" << input["client"]["name"]
                       << " client_version=" << input["client"]["version"]
                       << " client_platform=" << input["client"]["platform"];

      const auto applied = nvhttp::describe_applied_settings(
        app["id"].get<std::string>(),
        virtual_display["enabled"].get<bool>(),
        stream["scale_factor"].get<int>()
      );
      // What the launch will actually do: an app can force the virtual display
      // on or off, and an isolated app runs on a display of its own rather
      // than the Plasma desktop.
      bool desktop_virtual_display = virtual_display["enabled"].get<bool>();
      bool isolated = false;
      if (applied.is_object() && applied.contains("virtual_display") && applied["virtual_display"].is_object()) {
        const auto &vd = applied["virtual_display"];
        isolated = vd.value("source", std::string {}) == "isolated_session";
        desktop_virtual_display = vd.value("effective", desktop_virtual_display) && !isolated;
      }
      // With no monitor lit, the launch makes a virtual display on the desktop
      // even when nothing asked for one (see "No monitor is lit on this host"
      // in process.cpp), so the stream is that display.
      if (!desktop_virtual_display && !isolated && stream["hdr_mode"] == "hdr") {
        const bool monitor_lit = video::display_present();
        BOOST_LOG(info) << "[HestiaAPI] HDR prepare without a virtual display: a monitor is "sv
                        << (monitor_lit ? "lit, so the stream is that monitor."sv : "not lit, so the launch makes a virtual display."sv);
        desktop_virtual_display = !monitor_lit;
      }
      const nlohmann::json output {
        {"ok", true},
        {"session_id", "hestia-" + crypto::rand_alphabet(12)},
        {"virtual_display", {
          {"created", false},
          {"name", ""},
          {"backend", virtual_display["backend"].get<std::string>()},
          {"width", stream["requested_width"]},
          {"height", stream["requested_height"]},
          {"fps", stream["requested_fps"]},
          {"hdr", stream["hdr_mode"] == "hdr"},
          {"kscreen_enabled", false},
        }},
        {"settings", applied},
        {"warnings", {"Prepared settings will be applied when the normal stream launches."}},
        {"notices", plasma_hdr_notices(
          desktop_virtual_display,
          stream["hdr_mode"] == "hdr",
          app["launch_mode"].get<std::string>()
        )},
      };
      send_response(response, output);
    } catch (const nlohmann::json::exception &) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request body must be valid JSON");
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "[HestiaAPI] session prepare failed: " << e.what();
      send_hestia_error(response, SimpleWeb::StatusCode::server_error_internal_server_error, "internal_error", "Unable to prepare session");
    }
  }

  void stop_hestia_session(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::launch, "session stop")) {
      return;
    }

    const auto client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);
    nvhttp::clear_hestia_session_prepare(client->uuid);
    const bool stopped = nvhttp::find_and_stop_session(client->uuid, true);
    BOOST_LOG(debug) << "[HestiaAPI] session stop requested by client=" << client->uuid
                     << " stopped=" << stopped;
    send_response(response, {{"ok", true}, {"stopped", stopped}});
  }

  nlohmann::json hestia_display_status_json() {
    const auto evdi_status = VDISPLAY::getEvdiStatus();
    const bool virtual_display_active = !evdi_status.active_displays.empty();
    const auto *display = virtual_display_active ? &evdi_status.active_displays.front() : nullptr;
    const bool exclusive_virtual_display = virtual_display_active && config::video.isolated_virtual_display_option;

    return {
      {"ok", true},
      {"active", virtual_display_active},
      {"virtual_display", {
        {"enabled", virtual_display_active},
        {"name", display ? display->name : ""},
        {"backend", virtual_display_active ? "evdi" : "none"},
        {"width", display ? display->width : 0},
        {"height", display ? display->height : 0},
        {"fps", display ? display->fps : 0},
        {"hdr", false},
      }},
      {"physical_display", {
        {"disabled_during_stream", exclusive_virtual_display},
        {"saved_primary", exclusive_virtual_display ? proc::proc.initial_display : ""},
        {"recovery_state_exists", exclusive_virtual_display},
      }},
      {"desktop", {
        {"environment", evdi_status.session_type},
        {"kscreen_available", evdi_status.output_layout_backend.rfind("kscreen", 0) == 0},
        {"kscreen_output", display ? display->name : ""},
      }},
    };
  }

  void get_hestia_display_status(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::view, "display status")) {
      return;
    }

    send_response(response, hestia_display_status_json());
  }

  void recover_hestia_display(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::launch, "display recovery")) {
      return;
    }

    auto content_type = request->header.find("content-type");
    if (content_type == request->header.end() || !boost::istarts_with(content_type->second, "application/json")) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Content-Type must be application/json");
      return;
    }

    try {
      const nlohmann::json input = nlohmann::json::parse(request->content.string());
      if (!hestia_has_exact_keys(input, {"force"}) || !input["force"].is_boolean()) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request must contain a boolean force field");
        return;
      }

      const std::string restored_output = proc::proc.initial_display;
      if (proc::proc.running() > 0) {
        proc::proc.terminate();
      } else {
        VDISPLAY::restoreExclusiveVirtualDisplay();
        // The monitors are coming back, so whatever sink left with them can be
        // waited for and put back as the default. terminate() does this for the
        // branch above.
        audio::release_host_sink();
        display_device::revert_configuration();
      }

      const nlohmann::json output {
        {"ok", true},
        {"message", "Physical display restored"},
        {"restored_output", restored_output},
      };
      send_response(response, output);
    } catch (const nlohmann::json::exception &) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request body must be valid JSON");
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "[HestiaAPI] display recovery failed: " << e.what();
      send_hestia_error(response, SimpleWeb::StatusCode::server_error_internal_server_error, "display_recovery_failed", "Unable to recover the physical display");
    }
  }

  void get_hestia_commands(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::server_cmd, "server command list")) {
      return;
    }

    nlohmann::json commands = nlohmann::json::array();
    for (size_t index = 0; index < config::sunshine.server_cmds.size(); ++index) {
      commands.push_back({
        {"id", index},
        {"name", config::sunshine.server_cmds[index].cmd_name},
        {"requires_confirmation", true},
      });
    }

    send_response(response, {{"ok", true}, {"commands", commands}});
  }

  void get_hestia_client_permissions(resp_https_t response, req_https_t request) {
    auto client = authenticate_hestia_paired_client(response, request);
    if (!client) {
      return;
    }

    const auto has_permission = [&client](crypto::PERM permission) {
      return static_cast<bool>(client->perm & permission);
    };
    send_response(response, {
      {"ok", true},
      {"client_id", client->uuid},
      {"permissions", {
        {"view_streams", has_permission(crypto::PERM::view)},
        {"list_apps", has_permission(crypto::PERM::list)},
        {"launch_apps", has_permission(crypto::PERM::launch)},
        {"keyboard_input", has_permission(crypto::PERM::input_kbd)},
        {"mouse_input", has_permission(crypto::PERM::input_mouse)},
        {"gamepad_input", has_permission(crypto::PERM::input_controller)},
        {"virtual_display", has_permission(crypto::PERM::launch)},
        {"server_commands", has_permission(crypto::PERM::server_cmd)},
        {"clipboard_sync", platf::clipboard_available() && has_permission(crypto::PERM::clipboard_set) && has_permission(crypto::PERM::clipboard_read)},
        {"display_recovery", has_permission(crypto::PERM::launch)},
      }},
    });
  }

  void get_hestia_clipboard(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::clipboard_read, "clipboard read")) {
      return;
    }
    if (!platf::clipboard_available()) {
      send_hestia_error(response, SimpleWeb::StatusCode::server_error_service_unavailable, "clipboard_unavailable", "Clipboard synchronization is unavailable on this host");
      return;
    }

    send_response(response, {{"ok", true}, {"text", platf::get_clipboard()}});
  }

  // Build the live encoder/session view shared by the diagnostics endpoint, so
  // users can see the real encoder (hardware vs software) and who is connected
  // instead of guessing from logs.
  nlohmann::json hestia_runtime_status_json() {
    nlohmann::json runtime;

    const auto enc = video::get_encoder_status();
    if (enc.probed) {
      nlohmann::json codecs = nlohmann::json::array();
      if (enc.h264) {
        codecs.push_back("h264");
      }
      if (enc.hevc) {
        codecs.push_back("hevc");
      }
      if (enc.av1) {
        codecs.push_back("av1");
      }
      if (config::video.pyrowave && video::pyrowave_available()) {
        codecs.push_back("pyrowave");
      }
      nlohmann::json attempts = nlohmann::json::array();
      for (const auto &attempt : enc.attempts) {
        attempts.push_back({
          {"name", attempt.name},
          {"selected", attempt.selected},
          {"outcome", attempt.outcome},
        });
      }
      runtime["encoder"] = {
        {"name", enc.encoder},
        {"hardware", enc.hardware},
        {"codecs", std::move(codecs)},
        // Why this encoder was chosen: the encoders tried (and rejected) during
        // probing, and whether we fell back to software because hardware failed.
        {"fell_back_to_software", enc.fell_back_to_software},
        {"attempts", std::move(attempts)},
      };
    } else {
      runtime["encoder"] = {{"name", nullptr}, {"hardware", false}, {"probed", false}};
    }

    const int sessions = rtsp_stream::session_count();
    // An app still running with no active session means the host is holding it
    // paused for a client to reconnect (resume), rather than having torn down.
    const bool app_running = proc::proc.running() > 0;
    const bool awaiting_reconnect = sessions == 0 && app_running;

    const auto term = stream::session::termination_stats();
    runtime["sessions"] = {
      {"active", sessions},
      {"streaming", sessions > 0},
      {"last_termination", std::string(rtsp_stream::last_termination_reason())},
      // Reconnection observability: when/why the last session ended and how
      // often clients have been dropping, plus whether an app is parked for a
      // reconnect right now.
      {"awaiting_reconnect", awaiting_reconnect},
      {"ms_since_last_end", term.ms_since_last_end},
      {"total_ended", term.total_ended},
      {"client_lost_count", term.client_lost_count},
    };

    // Live per-frame pipeline metrics (only meaningful while streaming).
    const auto pm = video::get_pipeline_metrics();
    // The last stream's figures stay published after it ends; they describe
    // nothing running now.
    if (pm.valid && sessions > 0) {
      runtime["pipeline"] = {
        {"fps", pm.fps},
        {"bitrate_kbps", pm.bitrate_kbps},
        {"encode_ms", pm.encode_ms},
        {"capture_to_encode_ms", pm.capture_to_encode_ms},
        {"frames_encoded", pm.frames_encoded},
        {"frames_dropped", pm.frames_dropped},
        {"width", pm.width},
        {"height", pm.height},
      };
    } else {
      runtime["pipeline"] = nullptr;
    }

    // Session/compositor environment, used to decide virtual-display and
    // Gamescope behavior (e.g. SteamOS Game Mode vs a desktop session).
    const auto session_env = platf::detect_session_environment();
    runtime["session"] = {
      {"environment", session_env.describe()},
      {"desktop", session_env.desktop},
      {"gamescope_running", session_env.gamescope_running},
      {"can_host_virtual_display", session_env.can_host_virtual_display},
    };

    // Appliance-mode readiness (dormant): reports whether the host could boot
    // straight into a headless/Gamescope streaming session. Detection only —
    // no boot/login orchestration exists yet, and the flag is off by default.
    const auto appliance = platf::appliance_readiness();
    runtime["appliance"] = {
      {"enabled", appliance.enabled},
      {"diagnostic", appliance.diagnostic},
      {"gamescope_available", appliance.gamescope_available},
      {"virtual_display_available", appliance.virtual_display_available},
      {"headless_capable", appliance.headless_capable},
      {"autologin_configured", appliance.autologin_configured},
      {"session_environment", appliance.session_environment},
    };

    // Hermes-KMS device counters: the zero-copy capture path's own view of how
    // many frames were updated, acquired, exported, and waited on. Only present
    // when the hermes_kms backend is selected and a metrics-capable device is
    // found; null otherwise so the field's absence is unambiguous.
    if (config::video.virtual_display_backend == "hermes_kms") {
      const auto km = VDISPLAY::getHermesKmsMetrics();
      if (km.available) {
        runtime["hermes_kms"] = {
          {"output_index", km.output_index >= 0 ? km.output_index + 1 : 0},
          {"output_name", km.output_name},
          {"frame_sequence", km.frame_sequence},
          {"frame_updates", km.frame_update_count},
          {"frames_acquired", km.acquire_count},
          {"acquires_no_frame", km.acquire_no_frame_count},
          {"dmabuf_exports", km.dmabuf_export_count},
          {"dmabuf_export_failures", km.dmabuf_export_fail_count},
          {"frame_waits", km.wait_count},
          {"frame_waits_ready", km.wait_ready_count},
          {"frame_waits_timed_out", km.wait_timeout_count},
          {"output_enables", km.output_enable_count},
          {"output_disables", km.output_disable_count},
          {"hotplug_events", km.hotplug_event_count},
          {"last_update_ns", km.last_update_ns},
          {"last_wait_duration_ns", km.last_wait_duration_ns},
        };
        // Session-capability lifecycle, only from a driver that reports it
        // (UAPI 13+); omitted rather than zeroed on older ones so absence is
        // unambiguous. `bound_fds` counts the descriptor this read binds.
        if (km.session_lifecycle) {
          runtime["hermes_kms"]["session"] = {
            {"bound_fds", km.bound_fd_count},
            {"binds", km.bind_count},
            {"binds_rejected", km.bind_reject_count},
            {"unbinds", km.unbind_count},
            {"bindings_revoked", km.binding_revoke_count},
            {"cross_session_buffer_exports", km.cross_session_buffer_export_count},
          };
        }
      } else {
        runtime["hermes_kms"] = nullptr;
      }
    }

    return runtime;
  }

  // Aggregate "is the host ready to stream?" checks from signals Hermes already
  // collects, so a client (or the user) can see at a glance what's ready and
  // what needs attention, instead of discovering problems mid-session.
  //
  // Each check is {id, status: ok|warn|fail, message}. `ready` is true when no
  // check is `fail` (warnings are non-blocking, e.g. software-encoding fallback).
  nlohmann::json hestia_preflight_json() {
    nlohmann::json checks = nlohmann::json::array();
    bool ready = true;

    auto add = [&](const char *id, const char *status, std::string message) {
      checks.push_back({{"id", id}, {"status", status}, {"message", std::move(message)}});
      if (std::string_view {status} == "fail") {
        ready = false;
      }
    };

    // Encoder readiness.
    const auto enc = video::get_encoder_status();
    if (!enc.probed) {
      add("encoder", "warn", "Encoder has not been probed yet; it is probed on the first session.");
    } else if (enc.encoder.empty()) {
      add("encoder", "fail", "No usable video encoder was found.");
    } else if (!enc.hardware) {
      add("encoder", "warn",
          enc.fell_back_to_software ?
            "Using software encoding: hardware encoder(s) failed probing. Expect higher CPU use and latency." :
            "Using software encoding (no hardware encoder available). Expect higher CPU use and latency.");
    } else {
      add("encoder", "ok", "Hardware encoder in use: " + enc.encoder + ".");
    }

    // A capturable display must be present (unless a virtual display will be
    // created on demand).
    if (video::display_present()) {
      add("display", "ok", "A capturable display is available.");
    } else {
      add("display", "warn",
          "No active display detected; a virtual display will be created for the session if configured.");
    }

    // Virtual-display backend readiness (Linux only).
    const auto evdi = VDISPLAY::getEvdiStatus();
    const auto env = [](const char *name) {
      const char *value = std::getenv(name);
      return std::string {value ? value : ""};
    };
    // Started before anyone logged in, or left behind by a session that has
    // ended, Hermes has no desktop to talk to: the variables can be missing,
    // empty, or point at nothing. Say so, rather than blaming the session type
    // or a missing layout backend. Only when logind can tell; a deliberately
    // headless host keeps the checks below.
    const auto session_present = VDISPLAY::graphicalSessionPresent();
    if (session_present.has_value() &&
        !VDISPLAY::displayServerReachable(env("WAYLAND_DISPLAY"), env("DISPLAY"), env("XDG_RUNTIME_DIR"))) {
      add("virtual_display", "warn",
          *session_present ?
            "A desktop session has started; Hermes joins it as soon as no client is connected. Until then the "
            "virtual-display layout cannot be managed." :
            "Nobody is logged in to a desktop yet, so the virtual-display layout cannot be managed. Hermes joins "
            "the desktop after login.");
    } else if (evdi.session_type == "wayland" || evdi.session_type == "x11") {
      if (evdi.exclusive_layout_supported) {
        add("virtual_display", "ok",
            "Virtual-display layout management available via " + evdi.output_layout_backend + ".");
      } else if (evdi.output_layout_backend.rfind("mutter", 0) == 0) {
        add("virtual_display", "warn",
            "GNOME/Mutter session: Hermes can only verify (not configure) the virtual output. "
            "Isolated virtual display is unavailable.");
      } else {
        add("virtual_display", "warn",
            "No output-management backend (kscreen/wlr/mutter) detected; virtual-display activation may fail.");
      }
    } else {
      add("virtual_display", "warn",
          "Session type is '" + evdi.session_type + "'; virtual-display support is limited.");
    }

    // Hermes-KMS: whether the driver is there, whether it pairs with this
    // Hermes, and what that means for streaming. Never a failure: without it
    // a physical monitor still streams.
    if (config::video.virtual_display_backend == "hermes_kms") {
      const auto kms = VDISPLAY::getHermesKmsStatus();
      std::string message;
      const char *status = "ok";
      if (kms.diagnostic == VDISPLAY::HERMES_KMS_DIAGNOSTIC::READY) {
        message = "Hermes-KMS " + kms.driver_version + " is ready (interface " + std::to_string(kms.uapi_version) + ").";
      } else {
        status = "warn";
        message = hermes_kms_problem(kms) +
                  " Until it is fixed, no virtual display can be created, so apps set to create one will not "
                  "start. Streaming a physical monitor still works, and the EVDI backend also gives virtual "
                  "displays, without HDR10, a second virtual display or isolated sessions.";
      }
      if (const auto note = hermes_kms_reload_note(kms); !note.empty()) {
        status = "warn";
        message += ' ' + note;
      }
      if (const auto note = hermes_kms_newer_note(kms); !note.empty()) {
        message += ' ' + note;
      }
      add("hermes_kms", status, std::move(message));
    } else if (config::video.virtual_display_backend == "evdi") {
      const auto kms = VDISPLAY::getHermesKmsStatus();
      add("hermes_kms", "ok",
          std::string {"Virtual displays use EVDI. HDR10, more than one virtual display, isolated sessions and "
                       "zero-copy capture need the Hermes-KMS backend (virtual_display_backend = hermes_kms)."} +
            (kms.diagnostic == VDISPLAY::HERMES_KMS_DIAGNOSTIC::READY ?
               " Hermes-KMS " + kms.driver_version + " is installed and ready if you switch." :
               std::string {}));
    }

    // Session/compositor environment (informational).
    const auto session_env = platf::detect_session_environment();
    add("session_environment", "ok", "Detected session environment: " + session_env.describe() + ".");

    return {{"ready", ready}, {"checks", std::move(checks)}};
  }

  void get_hestia_diagnostics(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::view, "diagnostics")) {
      return;
    }

    send_response(response, {{"ok", true}, {"runtime", hestia_runtime_status_json()}, {"preflight", hestia_preflight_json()}, {"dependencies", {{"clipboard", clipboard_status_json()}}}});
  }

  /**
   * What the stream about to start, or running, goes through: the capture,
   * its size and rate, the encoder and its GPU, as the last capture-path
   * check found them. A client shows it so its user knows the stream is
   * served the way they expect. readiness is null before any check, and
   * when the last check was not for this client's launch: with several
   * clients, another's stream says nothing about the one asking.
   */
  void get_hestia_stream_info(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::view, "stream info")) {
      return;
    }
    const auto client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);

    const auto readiness = video::last_capture_readiness();
    nlohmann::json body {{"ok", true}, {"readiness", nullptr}};
    if (readiness.checked && readiness.client == client->uuid) {
      body["readiness"] = {
        {"ok", readiness.ok},
        {"frame_seen", readiness.frame_seen},
        {"capture", readiness.capture},
        {"width", readiness.width},
        {"height", readiness.height},
        {"fps", readiness.framerate},
        {"encoder", readiness.encoder},
        {"gpu", readiness.gpu},
        {"failure", readiness.failure},
        {"checked_at", readiness.checked_at},
      };
    }
    send_response(response, body);
  }


  /**
   * The stream timeline for diagnostic reports: what the pipeline did every
   * five seconds while streaming, and for a minute after, so a report shows
   * the state before, during and after a problem. An hour of it is kept.
   */
  namespace report_timeline {
    /// The machine around the stream. A value nobody may read here stays negative.
    struct system_t {
      double cpu_percent = -1;
      double cpu_celsius = -1;
      double cpu_watts = -1;
      double gpu_percent = -1;
      double gpu_celsius = -1;
      double gpu_watts = -1;
      double gpu_mhz = -1;
      double vram_used_mib = -1;
      double ram_available_mib = -1;
      double ram_total_mib = -1;
      long long net_errors = -1;  ///< Dropped or errored packets on the network cards since the last sample.
      long long udp_dropped = -1;  ///< UDP packets the kernel dropped for full buffers since the last sample.
    };

    struct sample_t {
      std::chrono::system_clock::time_point at;
      int sessions;
      video::pipeline_metrics_t pipeline;
      system_t system;
    };

    namespace fs = std::filesystem;

    std::optional<long long> read_number(const fs::path &path) {
      std::ifstream stream {path};
      long long value;
      if (stream >> value) {
        return value;
      }
      return std::nullopt;
    }

    std::string read_word(const fs::path &path) {
      std::ifstream stream {path};
      std::string value;
      stream >> value;
      return value;
    }

    // The hwmon directory a driver registered under a name, such as k10temp.
    std::optional<fs::path> hwmon(std::initializer_list<std::string_view> names, const fs::path &root = "/sys/class/hwmon") {
      std::error_code ec;
      for (const auto &entry : fs::directory_iterator {root, ec}) {
        const auto name = read_word(entry.path() / "name");
        if (std::ranges::find(names, name) != names.end()) {
          return entry.path();
        }
      }
      return std::nullopt;
    }

    // A temperature in °C: the input labelled `label` if there is one, else temp1.
    double temperature(const fs::path &dir, std::string_view label) {
      std::error_code ec;
      for (const auto &entry : fs::directory_iterator {dir, ec}) {
        const auto file = entry.path().filename().string();
        if (!file.starts_with("temp") || !file.ends_with("_label")) {
          continue;
        }
        std::string name;
        std::getline(std::ifstream {entry.path()}, name);
        if (name == label) {
          const auto input = dir / (file.substr(0, file.size() - 6) + "_input");
          if (const auto value = read_number(input)) {
            return *value / 1000.0;
          }
        }
      }
      const auto value = read_number(dir / "temp1_input");
      return value ? *value / 1000.0 : -1;
    }

    struct previous_t {
      long long cpu_busy = -1, cpu_total = -1;
      long long cpu_energy_uj = -1;
      std::chrono::steady_clock::time_point cpu_energy_at;
      long long net_errors = -1, udp_dropped = -1;
      long long gpu_energy_uj = -1;
      std::chrono::steady_clock::time_point gpu_energy_at;
    } previous;

    // The first number in a file of several: amdgpu's clock list marks the
    // current one with '*', "1: 2450Mhz *".
    double current_amdgpu_clock(const fs::path &path) {
      std::ifstream stream {path};
      for (std::string line; std::getline(stream, line);) {
        if (line.find('*') != std::string::npos) {
          const auto colon = line.find(':');
          return colon == std::string::npos ? -1 : std::atof(line.c_str() + colon + 1);
        }
      }
      return -1;
    }

    // nvidia-smi ships with the driver and needs no privileges.
    void read_nvidia(const std::string &pci_address, system_t &s) {
      const auto command = "nvidia-smi -i " + pci_address +
                           " --query-gpu=utilization.gpu,temperature.gpu,power.draw,memory.used,clocks.gr"
                           " --format=csv,noheader,nounits 2>/dev/null";
      FILE *smi = ::popen(command.c_str(), "r");
      if (!smi) {
        return;
      }
      char line[256] {};
      const bool read = std::fgets(line, sizeof(line), smi) != nullptr;
      ::pclose(smi);
      if (!read) {
        return;
      }
      std::array<double *, 5> fields {&s.gpu_percent, &s.gpu_celsius, &s.gpu_watts, &s.vram_used_mib, &s.gpu_mhz};
      std::istringstream values {line};
      std::string value;
      for (auto *field : fields) {
        if (!std::getline(values, value, ',')) {
          break;
        }
        char *end = nullptr;
        const double number = std::strtod(value.c_str(), &end);
        if (end != value.c_str()) {
          *field = number;
        }
      }
    }

    std::string encode_card;  ///< The encoding GPU's sysfs device directory.
    std::string encode_model;

    // gpu: also read the encoding GPU. Only while a stream is sampled: its
    // sysfs files and nvidia-smi wake a GPU that runtime PM has suspended,
    // which an idle host must never do every five seconds.
    system_t read_system(bool gpu) {
      system_t s;

      // CPU usage, from the change in /proc/stat since the last sample.
      {
        std::ifstream stat {"/proc/stat"};
        std::string cpu;
        long long user, nice, system, idle, iowait, irq, softirq, steal;
        if (stat >> cpu >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal) {
          const long long busy = user + nice + system + irq + softirq + steal;
          const long long total = busy + idle + iowait;
          if (previous.cpu_total >= 0 && total > previous.cpu_total) {
            s.cpu_percent = 100.0 * (busy - previous.cpu_busy) / (total - previous.cpu_total);
          }
          previous.cpu_busy = busy;
          previous.cpu_total = total;
        }
      }
      if (const auto cpu = hwmon({"k10temp", "zenpower", "coretemp"})) {
        s.cpu_celsius = temperature(*cpu, read_word(*cpu / "name") == "coretemp" ? "Package id 0" : "Tctl");
      }
      // Package energy. Recent kernels let only root read it.
      if (const auto energy = read_number("/sys/class/powercap/intel-rapl:0/energy_uj")) {
        const auto now = std::chrono::steady_clock::now();
        if (previous.cpu_energy_uj >= 0 && *energy >= previous.cpu_energy_uj) {
          const double seconds = std::chrono::duration<double>(now - previous.cpu_energy_at).count();
          if (seconds > 0) {
            s.cpu_watts = (*energy - previous.cpu_energy_uj) / 1e6 / seconds;
          }
        }
        previous.cpu_energy_uj = *energy;
        previous.cpu_energy_at = now;
      }

      // The encoding GPU, where its driver reports on it (amdgpu does).
      if (gpu && encode_card.empty()) {
        const auto encoder = video::get_encoder_status().encoder;
        auto description = encoder == "vaapi"sv ? platf::last_vaapi_encode_gpu() : std::string {};
        if (description.empty()) {
          description = platf::encode_gpu_description(encoder == "nvenc"sv);
        }
        if (const auto space = description.find(' '); description.starts_with("/dev/dri/")) {
          encode_card = "/sys/class/drm/" + fs::path {description.substr(0, space)}.filename().string() + "/device";
          if (const auto comma = description.find(", ", space); comma != std::string::npos && description.ends_with(')')) {
            encode_model = description.substr(comma + 2, description.size() - comma - 3);
          }
        }
      }
      if (gpu && !encode_card.empty()) {
        const fs::path card {encode_card};
        std::error_code ec;
        const auto driver = fs::read_symlink(card / "driver", ec).filename().string();
        if (driver == "amdgpu") {
          if (const auto busy = read_number(card / "gpu_busy_percent")) {
            s.gpu_percent = static_cast<double>(*busy);
          }
          if (const auto vram = read_number(card / "mem_info_vram_used")) {
            s.vram_used_mib = *vram / 1048576.0;
          }
          s.gpu_mhz = current_amdgpu_clock(card / "pp_dpm_sclk");
          if (const auto gpu = hwmon({"amdgpu"}, card / "hwmon")) {
            s.gpu_celsius = temperature(*gpu, "junction");
            if (const auto power = read_number(*gpu / "power1_average").or_else([&]() {
                  return read_number(*gpu / "power1_input");
                })) {
              s.gpu_watts = *power / 1e6;
            }
          }
        } else if (driver == "nvidia") {
          read_nvidia(fs::canonical(card, ec).filename().string(), s);
        } else if (driver == "i915" || driver == "xe") {
          // The current clock: i915 reports it under its card, xe per GT.
          for (const auto &entry : fs::directory_iterator {card / "drm", ec}) {
            if (const auto mhz = read_number(entry.path() / "gt_act_freq_mhz")) {
              s.gpu_mhz = static_cast<double>(*mhz);
            }
          }
          if (const auto mhz = read_number(card / "tile0/gt0/freq0/act_freq")) {
            s.gpu_mhz = static_cast<double>(*mhz);
          }
          // Arc cards report temperature and energy; most integrated ones do not.
          if (const auto gpu = hwmon({"i915", "xe"}, card / "hwmon")) {
            s.gpu_celsius = temperature(*gpu, "pkg");
            if (const auto energy = read_number(*gpu / "energy1_input")) {
              const auto now = std::chrono::steady_clock::now();
              if (previous.gpu_energy_uj >= 0 && *energy >= previous.gpu_energy_uj) {
                const double seconds = std::chrono::duration<double>(now - previous.gpu_energy_at).count();
                // Not across a gap with no reading, as after an idle spell.
                if (seconds > 0 && seconds < 10) {
                  s.gpu_watts = (*energy - previous.gpu_energy_uj) / 1e6 / seconds;
                }
              }
              previous.gpu_energy_uj = *energy;
              previous.gpu_energy_at = now;
            }
          }
        }
      }

      // Total memory and memory still available to programs.
      {
        std::ifstream meminfo {"/proc/meminfo"};
        for (std::string key; meminfo >> key;) {
          long long kib;
          meminfo >> kib;
          if (key == "MemTotal:") {
            s.ram_total_mib = kib / 1024.0;
          }
          if (key == "MemAvailable:") {
            s.ram_available_mib = kib / 1024.0;
            break;
          }
          meminfo.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        }
      }

      // Network cards: errors and drops, both directions, all but loopback.
      {
        std::ifstream dev {"/proc/net/dev"};
        std::string line;
        long long errors = 0;
        bool any = false;
        for (int n = 0; std::getline(dev, line); ++n) {
          const auto colon = line.find(':');
          if (n < 2 || colon == std::string::npos || boost::algorithm::trim_copy(line.substr(0, colon)) == "lo") {
            continue;
          }
          std::istringstream fields {line.substr(colon + 1)};
          std::array<long long, 16> v {};
          for (auto &field : v) {
            fields >> field;
          }
          errors += v[2] + v[3] + v[10] + v[11];
          any = true;
        }
        if (any) {
          if (previous.net_errors >= 0) {
            s.net_errors = errors - previous.net_errors;
          }
          previous.net_errors = errors;
        }
      }
      // UDP: datagrams dropped because a receive or send buffer was full.
      {
        std::ifstream snmp {"/proc/net/snmp"};
        std::string header, values;
        while (std::getline(snmp, header) && std::getline(snmp, values)) {
          if (!header.starts_with("Udp:")) {
            continue;
          }
          std::istringstream names {header}, numbers {values};
          std::string name, number;
          long long dropped = 0;
          while (names >> name && numbers >> number) {
            if (name == "RcvbufErrors" || name == "SndbufErrors") {
              dropped += std::stoll(number);
            }
          }
          if (previous.udp_dropped >= 0) {
            s.udp_dropped = dropped - previous.udp_dropped;
          }
          previous.udp_dropped = dropped;
          break;
        }
      }
      return s;
    }

    std::mutex mutex;
    std::deque<sample_t> samples;
    system_t latest_system;
    std::string latest_gpu_model;
    constexpr std::size_t max_samples = 720;

    void record() {
      using namespace std::literals;
      static auto last_streaming = std::chrono::steady_clock::time_point {};
      const int sessions = rtsp_stream::session_count();
      const auto now = std::chrono::steady_clock::now();
      if (sessions > 0) {
        last_streaming = now;
      }
      const bool sampling = last_streaming != std::chrono::steady_clock::time_point {} && now - last_streaming <= 60s;
      // The /proc counters every time, so the changes they report span five
      // seconds even for the first sample of a stream; the GPU only while sampling.
      auto system = read_system(sampling);
      const auto pipeline = sampling ? std::optional {video::get_pipeline_metrics()} : std::nullopt;
      std::lock_guard lock {mutex};
      latest_system = system;
      latest_gpu_model = encode_model;
      if (pipeline) {
        samples.push_back({std::chrono::system_clock::now(), sessions, *pipeline, system});
        if (samples.size() > max_samples) {
          samples.pop_front();
        }
      }
    }

    std::vector<sample_t> snapshot() {
      std::lock_guard lock {mutex};
      return {samples.begin(), samples.end()};
    }
  }  // namespace report_timeline

  const auto dashboard_started_at = std::chrono::steady_clock::now();

  /// Publish cached telemetry without opening sensors or invoking GPU tools on an HTTP thread.
  nlohmann::json dashboard_hardware() {
    static const auto cpu_model = [] {
      std::ifstream cpuinfo {"/proc/cpuinfo"};
      for (std::string line; std::getline(cpuinfo, line);) {
        const auto colon = line.find(':');
        if (colon != std::string::npos && boost::algorithm::trim_copy(line.substr(0, colon)) == "model name") {
          return boost::algorithm::trim_copy(line.substr(colon + 1));
        }
      }
      return std::string {};
    }();
    const auto reading = [](double value) -> nlohmann::json {
      return std::isfinite(value) && value >= 0 ? nlohmann::json(value) : nlohmann::json();
    };
    const auto [system, gpu_model] = [] {
      std::lock_guard lock {report_timeline::mutex};
      return std::pair {report_timeline::latest_system, report_timeline::latest_gpu_model};
    }();
    return {
      {"cpu", {{"name", cpu_model}, {"usage", reading(system.cpu_percent)}, {"temperature_c", reading(system.cpu_celsius)}}},
      {"gpu", {{"name", gpu_model}, {"usage", reading(system.gpu_percent)}, {"temperature_c", reading(system.gpu_celsius)}}},
      {"ram", {
        {"total_mib", reading(system.ram_total_mib)},
        {"used_mib", system.ram_available_mib >= 0 ? reading(system.ram_total_mib - system.ram_available_mib) : nlohmann::json()},
      }},
    };
  }

  void getDashboard(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    const auto active = rtsp_stream::session_video_traffic();
    constexpr auto codec_label = [](int format) {
      switch (format) {
        case 0: return "H.264";
        case 1: return "HEVC";
        case 2: return "AV1";
        case video::PYROWAVE_VIDEO_FORMAT: return "PyroWave";
        default: return "";
      }
    };
    auto clients = nlohmann::json::array();
    for (const auto &paired : nvhttp::get_all_clients()) {
      const auto id = paired.at("uuid").get<std::string>();
      auto sessions = nlohmann::json::array();
      for (const auto &video : active) {
        if (video.client_id != id) {
          continue;
        }
        // FEC reports are optional and describe transport loss. They say nothing
        // about frames dropped after the client receives them.
        nlohmann::json loss;
        if (video.reported_blocks && video.frames_sent && video.reported_lost_frames <= video.frames_sent) {
          loss = 100.0 * video.reported_lost_frames / video.frames_sent;
        }
        sessions.push_back({
          {"id", video.id},
          {"connected_at_ms", video.connected_at_ms},
          {"codec", codec_label(video.format)},
          {"width", video.width}, {"height", video.height}, {"fps", video.fps},
          {"rtt_ms", video.rtt_ms >= 0 ? nlohmann::json(video.rtt_ms) : nlohmann::json()},
          {"rtt_variation_ms", video.rtt_variation_ms >= 0 ? nlohmann::json(video.rtt_variation_ms) : nlohmann::json()},
          {"reported_frame_loss_percent", std::move(loss)},
          {"recent_loss", video.recent_loss},
        });
      }
      const auto history = stream::session::video_history(id);
      clients.push_back({
        {"id", id},
        {"name", paired.at("name")},
        {"live", std::move(sessions)},
        {"history", history ? nlohmann::json(*history) : nlohmann::json()},
      });
    }
    send_response(response, {
      {"status", true},
      {"uptime_seconds", std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - dashboard_started_at).count()},
      {"active_streams", active.size()},
      {"hardware", dashboard_hardware()},
      {"clients", std::move(clients)},
    }, {{"Cache-Control", "no-store"}});
  }

  namespace {
    std::string local_time(std::chrono::system_clock::time_point at, const char *format) {
      const auto t = std::chrono::system_clock::to_time_t(at);
      std::tm tm {};
      localtime_r(&t, &tm);
      char text[64];
      std::strftime(text, sizeof(text), format, &tm);
      return text;
    }

    std::vector<std::string> tail_lines(const std::filesystem::path &path, std::size_t count) {
      std::ifstream stream {path};
      std::deque<std::string> lines;
      for (std::string line; std::getline(stream, line);) {
        lines.push_back(std::move(line));
        if (lines.size() > count) {
          lines.pop_front();
        }
      }
      return {lines.begin(), lines.end()};
    }

    // Settings as the user wrote them, without anything secret in them.
    std::string redacted_settings() {
      static const std::array<std::string_view, 8> secret {"pass", "secret", "token", "key", "cert", "salt", "credential", "pin"};
      std::ifstream stream {config::sunshine.config_file};
      std::string output;
      for (std::string line; std::getline(stream, line);) {
        const auto equals = line.find('=');
        if (equals != std::string::npos) {
          auto key = boost::algorithm::to_lower_copy(boost::algorithm::trim_copy(line.substr(0, equals)));
          if (std::ranges::any_of(secret, [&](std::string_view word) { return key.find(word) != std::string::npos; })) {
            line = line.substr(0, equals + 1) + " <removed>";
          }
        }
        output += line + '\n';
      }
      return output.empty() ? "(no settings file, or all defaults)\n" : output;
    }
  }  // namespace

    /**
     * What is attached to and running on the machine, as an unprivileged
     * user can read it: USB devices, input devices, display outputs with
     * their state, Hermes' own sessions, network links with their speed,
     * sound cards, and the programs using the most memory and CPU time.
     */
    void machine_snapshot(std::ostream &out) {
      namespace fs = std::filesystem;
      using report_timeline::read_number;
      using report_timeline::read_word;
      std::error_code ec;
      const auto read_line = [](const fs::path &path) {
        std::ifstream stream {path};
        std::string line;
        std::getline(stream, line);
        return line;
      };

      out << "\n== USB devices ==\n";
      std::vector<std::string> usb;
      for (const auto &entry : fs::directory_iterator {"/sys/bus/usb/devices", ec}) {
        const auto vendor = read_word(entry.path() / "idVendor");
        // usbN are the controllers' own root hubs, not devices.
        if (vendor.empty() || entry.path().filename().string().starts_with("usb")) {
          continue;
        }
        const auto product = read_line(entry.path() / "product");
        const auto maker = read_line(entry.path() / "manufacturer");
        const auto speed = read_word(entry.path() / "speed");
        usb.push_back(std::format("{:<10} {}:{}  {}{}{}  ({} Mbps)", entry.path().filename().string(), vendor, read_word(entry.path() / "idProduct"),
                                  maker, maker.empty() || product.empty() ? "" : " ", product.empty() ? "(no name)" : product, speed.empty() ? "?" : speed));
      }
      std::ranges::sort(usb);
      for (const auto &line : usb) {
        out << "  " << line << '\n';
      }
      if (usb.empty()) {
        out << "  None readable.\n";
      }

      out << "\n== Input devices ==\n";
      {
        std::ifstream devices {"/proc/bus/input/devices"};
        std::string name, phys;
        for (std::string line; std::getline(devices, line);) {
          if (line.starts_with("N: Name=")) {
            name = line.substr(8);
          } else if (line.starts_with("P: Phys=")) {
            phys = line.substr(8);
          } else if (line.starts_with("H: Handlers=")) {
            out << "  " << name << (phys.empty() ? "" : "  [" + phys + "]") << "  -> " << line.substr(12) << '\n';
            name.clear();
            phys.clear();
          }
        }
      }

      out << "\n== Display outputs ==\n";
      std::vector<fs::path> connectors;
      for (const auto &entry : fs::directory_iterator {"/sys/class/drm", ec}) {
        const auto name = entry.path().filename().string();
        if (name.starts_with("card") && name.find('-') != std::string::npos) {
          connectors.push_back(entry.path());
        }
      }
      std::ranges::sort(connectors);
      for (const auto &connector : connectors) {
        const auto status = read_word(connector / "status");
        const auto driver = fs::read_symlink(connector.parent_path() / connector.filename().string().substr(0, connector.filename().string().find('-')) / "device/driver", ec).filename().string();
        out << "  " << std::format("{:<26}", connector.filename().string()) << ' ' << std::format("{:<12}", status)
            << " enabled=" << read_word(connector / "enabled") << " power=" << read_word(connector / "dpms")
            << " preferred=" << (status == "connected" ? read_line(connector / "modes") : "-") << "  driver=" << driver << '\n';
      }
      if (connectors.empty()) {
        out << "  None.\n";
      }

      out << "\n== Hermes sessions ==\n";
      const auto sessions = proc::proc.list_isolated();
      for (const auto &session : sessions) {
        std::string details = session.profile;
        for (const auto &detail : {session.compositor, session.display.empty() ? ""s : "display " + session.display, session.unit}) {
          if (!detail.empty()) {
            details += ", " + detail;
          }
        }
        out << "  " << session.client_name << ": " << session.app_name << " (" << details << ") "
            << (session.running ? "running" : "NOT RUNNING") << '\n';
      }
      if (sessions.empty()) {
        out << "  No isolated or detached sessions.\n";
      }
      out << "  Streams now: " << rtsp_stream::session_count() << '\n';
      out << "  App running on the host desktop: " << (proc::proc.running() > 0 ? proc::proc.get_last_run_app_name() : "none"s) << '\n';

      out << "\n== Network links ==\n";
      for (const auto &entry : fs::directory_iterator {"/sys/class/net", ec}) {
        const auto name = entry.path().filename().string();
        if (name == "lo") {
          continue;
        }
        const auto speed = read_number(entry.path() / "speed");
        const bool wireless = fs::exists(entry.path() / "wireless");
        out << "  " << std::format("{:<16}", name) << ' ' << std::format("{:<8}", read_word(entry.path() / "operstate"))
            << (wireless ? " Wi-Fi" : speed && *speed > 0 ? std::format(" {} Mbps", *speed) : " speed unknown")
            << " mtu=" << read_word(entry.path() / "mtu") << '\n';
      }

      out << "\n== Sound cards ==\n";
      {
        std::ifstream cards {"/proc/asound/cards"};
        std::string line;
        bool any = false;
        while (std::getline(cards, line)) {
          if (!line.empty() && line.find('[') != std::string::npos) {
            out << "  " << boost::algorithm::trim_copy(line) << '\n';
            any = true;
          }
        }
        if (!any) {
          out << "  None.\n";
        }
      }

      // Names only: arguments can hold anything.
      struct program_t {
        std::string name;
        long long rss_kib = 0;
        double cpu_seconds = 0;
      };
      std::vector<program_t> programs;
      const double ticks = static_cast<double>(::sysconf(_SC_CLK_TCK));
      const long long page_kib = ::sysconf(_SC_PAGESIZE) / 1024;
      for (const auto &entry : fs::directory_iterator {"/proc", ec}) {
        const auto pid = entry.path().filename().string();
        if (pid.empty() || !std::isdigit(static_cast<unsigned char>(pid[0]))) {
          continue;
        }
        const auto stat = read_line(entry.path() / "stat");
        const auto open = stat.find('('), close = stat.rfind(')');
        if (open == std::string::npos || close == std::string::npos) {
          continue;
        }
        std::istringstream fields {stat.substr(close + 2)};
        std::vector<std::string> v {std::istream_iterator<std::string> {fields}, {}};
        if (v.size() < 22) {
          continue;
        }
        // v[0] is field 3 (state), so utime (14) is v[11], stime (15) v[12], rss (24) v[21].
        programs.push_back({stat.substr(open + 1, close - open - 1), std::stoll(v[21]) * page_kib,
                            (std::stod(v[11]) + std::stod(v[12])) / ticks});
      }
      const auto list = [&](const char *title, auto key, auto show) {
        std::ranges::sort(programs, [&](const auto &a, const auto &b) {
          return key(a) > key(b);
        });
        out << '\n' << title << '\n';
        for (std::size_t n = 0; n < std::min<std::size_t>(20, programs.size()); ++n) {
          out << "  " << std::format("{:<20}", programs[n].name) << ' ' << show(programs[n]) << '\n';
        }
      };
      list("== Programs using the most memory ==", [](const program_t &p) { return static_cast<double>(p.rss_kib); }, [](const program_t &p) {
        return std::format("{:>8.0f} MiB", p.rss_kib / 1024.0);
      });
      list("== Programs that used the most CPU time ==", [](const program_t &p) { return p.cpu_seconds; }, [](const program_t &p) {
        return std::format("{:>10.0f} s", p.cpu_seconds);
      });
    }

  /**
   * One plain-text file that explains a host to someone who cannot see it:
   * the machine and its GPUs, the last capture-path check, the warnings and
   * errors in the log, the stream timeline, the runtime state, the settings
   * without secrets, and the recent log. Made to attach to an issue.
   */
  std::string diagnostic_report() {
    std::ostringstream out;
    const auto now = std::chrono::system_clock::now();
    out << "Hermes diagnostic report\n"
        << "Generated: " << local_time(now, "%Y-%m-%d %H:%M:%S %Z") << '\n'
        << "Hermes " << PROJECT_VERSION << " (" << PROJECT_VERSION_COMMIT << ")\n"
        << "Review before posting publicly: the log names clients and their addresses.\n";

    out << "\n== Machine ==\n";
    std::string os = "unknown";
    for (const auto &line : tail_lines("/etc/os-release", 100)) {
      if (line.starts_with("PRETTY_NAME=")) {
        os = boost::algorithm::trim_copy_if(line.substr(12), boost::algorithm::is_any_of("\""));
      }
    }
    out << "OS: " << os << '\n';
    utsname system {};
    ::uname(&system);
    out << "Kernel: " << system.release << ' ' << system.machine << '\n';
    const auto session_env = platf::detect_session_environment();
    out << "Session: " << session_env.describe() << '\n';
    const auto gpus = platf::render_node_descriptions();
    std::string kms = std::filesystem::exists("/sys/module/hermes_kms") ? "loaded" : "not loaded";
    for (const auto &gpu : gpus) {
      if (const auto at = gpu.find("(hermes-kms "); at != std::string::npos) {
        kms = "loaded, version " + gpu.substr(at + 12, gpu.find(')', at) - at - 12);
        break;
      }
    }
    out << "Hermes-KMS: " << kms << '\n';
    out << "Virtual display backend: " << config::video.virtual_display_backend << '\n';
    out << "GPUs:\n";
    for (const auto &gpu : gpus) {
      out << "  " << gpu << '\n';
    }
    const auto encoding = platf::encode_gpu_description();
    out << "Encodes on: " << (encoding.empty() ? "no GPU qualifies"s : encoding) << '\n';

    machine_snapshot(out);

    out << "\n== Last capture-path check ==\n";
    const auto readiness = video::last_capture_readiness();
    if (!readiness.checked) {
      out << "None since Hermes started.\n";
    } else {
      out << "When: " << local_time(std::chrono::system_clock::from_time_t(readiness.checked_at), "%Y-%m-%d %H:%M:%S") << '\n'
          << "Result: " << (readiness.ok ? readiness.frame_seen ? "passed" : "passed; no new frame in time" : "FAILED: " + readiness.failure) << '\n'
          << "Capture: " << readiness.capture << " (" << readiness.width << 'x' << readiness.height << " at " << readiness.framerate << " fps)\n"
          << "Encoder: " << readiness.encoder << (readiness.gpu.empty() ? "" : " on " + readiness.gpu) << '\n';
    }

    const auto log = tail_lines(config::sunshine.log_file, 3000);
    out << "\n== Problems: warnings and errors in the recent log ==\n";
    std::size_t problems = 0;
    for (const auto &line : log) {
      if (line.find("]: Warning: ") != std::string::npos || line.find("]: Error: ") != std::string::npos ||
          line.find("]: Fatal: ") != std::string::npos) {
        out << line << '\n';
        ++problems;
      }
    }
    if (!problems) {
      out << "None.\n";
    }

    out << "\n== Stream timeline (every 5 s while streaming, and for a minute after) ==\n";
    const auto samples = report_timeline::snapshot();
    if (samples.empty()) {
      out << "No stream since Hermes started.\n";
    } else {
      const auto value = [](double v, const char *format) -> std::string {
        return v < 0 ? "-"s : std::vformat(format, std::make_format_args(v));
      };
      const auto count = [](long long v) -> std::string {
        return v < 0 ? "-"s : std::to_string(v);
      };
      out << "time      streams  size        fps    Mbps   enc ms  cap->enc  dropped | CPU %  CPU °C  CPU W | GPU %  GPU °C  GPU W  GPU MHz  VRAM MiB | RAM free MiB | net errors  UDP dropped\n";
      for (const auto &sample : samples) {
        const auto &p = sample.pipeline;
        const auto &m = sample.system;
        // The pipeline's last figures stay published once a stream ends.
        const bool streaming = sample.sessions > 0 && p.valid;
        out << std::format("{}  {:>7}  {:>10}  {:>5}  {:>6}  {:>7}  {:>8}  {:>7} | {:>5}  {:>6}  {:>5} | {:>5}  {:>6}  {:>5}  {:>7}  {:>8} | {:>12} | {:>10}  {:>11}\n",
                           local_time(sample.at, "%H:%M:%S"), sample.sessions,
                           streaming ? std::format("{}x{}", p.width, p.height) : "-"s,
                           streaming ? std::format("{:.1f}", p.fps) : "-"s,
                           streaming ? std::format("{:.1f}", p.bitrate_kbps / 1000.0) : "-"s,
                           streaming ? std::format("{:.2f}", p.encode_ms) : "-"s,
                           streaming ? std::format("{:.2f}", p.capture_to_encode_ms) : "-"s,
                           streaming ? std::to_string(p.frames_dropped) : "-"s,
                           value(m.cpu_percent, "{:.0f}"), value(m.cpu_celsius, "{:.0f}"), value(m.cpu_watts, "{:.0f}"),
                           value(m.gpu_percent, "{:.0f}"), value(m.gpu_celsius, "{:.0f}"), value(m.gpu_watts, "{:.0f}"), value(m.gpu_mhz, "{:.0f}"),
                           value(m.vram_used_mib, "{:.0f}"), value(m.ram_available_mib, "{:.0f}"),
                           count(m.net_errors), count(m.udp_dropped));
      }
      out << "\"-\" means the value could not be read without root: CPU W on recent kernels, and an Intel GPU's usage.\n"
             "GPU figures are for the encoding GPU: amdgpu and Intel from sysfs, NVIDIA from nvidia-smi.\n";
    }

    // Drivers and hardware: what the kernel warned about lately, where the
    // user may read it (journal access).
    out << "\n== Kernel warnings and errors (last 2 hours) ==\n";
    if (FILE *kernel = ::popen("journalctl -k -p warning --since -2h -q --no-pager -n 200 2>&1", "r")) {
      std::string text;
      char buffer[4096];
      while (const auto n = std::fread(buffer, 1, sizeof(buffer), kernel)) {
        text.append(buffer, n);
      }
      ::pclose(kernel);
      // The same message, differing only in numbers, can repeat hundreds of
      // times; one line each, with a count, lets the rare ones show.
      struct message_t {
        std::string example, last_time;
        std::size_t count = 0;
        std::size_t order = 0;
      };
      std::map<std::string, message_t> messages;
      std::istringstream lines {text};
      for (std::string line; std::getline(lines, line);) {
        // "Oct 31 11:52:30 Haven kernel: message"
        const auto kernel_at = line.find(" kernel: ");
        const auto message = kernel_at == std::string::npos ? line : line.substr(kernel_at + 9);
        // Numbers, hex addresses included, become '#'.
        std::string key;
        for (std::size_t i = 0; i < message.size();) {
          if (std::isdigit(static_cast<unsigned char>(message[i]))) {
            while (i < message.size() && (std::isxdigit(static_cast<unsigned char>(message[i])) || message[i] == 'x' || message[i] == ':' || message[i] == '.')) {
              ++i;
            }
            key += '#';
          } else {
            key += message[i++];
          }
        }
        auto &entry = messages[key];
        if (!entry.count++) {
          entry.example = message;
          entry.order = messages.size();
        }
        entry.last_time = line.substr(0, std::min<std::size_t>(15, line.size()));
      }
      std::vector<const message_t *> sorted;
      for (const auto &[key, entry] : messages) {
        sorted.push_back(&entry);
      }
      std::ranges::sort(sorted, [](const auto *a, const auto *b) {
        return a->count != b->count ? a->count > b->count : a->order < b->order;
      });
      for (const auto *entry : sorted) {
        out << std::format("{:>5}x  last {}  {}\n", entry->count, entry->last_time, entry->example);
      }
      if (sorted.empty()) {
        out << "None.\n";
      }
    }
    out << "\n== What this session can do ==\n";
    for (const auto &feature : session_features_json()) {
      out << feature["feature"].get<std::string>() << ": " << feature["readiness"].get<std::string>() << " - "
          << feature["detail"].get<std::string>();
      if (const auto fix = feature["remediation"].get<std::string>(); !fix.empty()) {
        out << " Fix: " << fix;
      }
      out << '\n';
    }
    {
      const auto kms = VDISPLAY::getHermesKmsStatus();
      for (const auto &note : {hermes_kms_problem(kms), hermes_kms_reload_note(kms), hermes_kms_newer_note(kms)}) {
        if (!note.empty()) {
          out << "Hermes-KMS: " << note << '\n';
        }
      }
    }
    out << "\n== Runtime state ==\n" << hestia_runtime_status_json().dump(2) << '\n';
    out << "\n== Streaming preflight ==\n" << hestia_preflight_json().dump(2) << '\n';
    out << "\n== Settings (secrets removed) ==\n" << redacted_settings();
    out << "\n== Recent log ==\n";
    for (const auto &line : log) {
      out << line << '\n';
    }
    return out.str();
  }

  void send_diagnostic_report(resp_https_t response) {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/plain; charset=utf-8");
    headers.emplace("Content-Disposition", "attachment; filename=\"hermes-report-" +
                                             local_time(std::chrono::system_clock::now(), "%Y%m%d-%H%M%S") + ".txt\"");
    headers.emplace("X-Frame-Options", "DENY");
    response->write(SimpleWeb::StatusCode::success_ok, diagnostic_report(), headers);
  }

  /**
   * @brief Download a diagnostic report of this host.
   * @api_examples{/api/diagnostics/report| GET| null}
   */
  void getDiagnosticReport(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    print_req(request);
    send_diagnostic_report(response);
  }

  void get_hestia_diagnostic_report(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::view, "diagnostic report")) {
      return;
    }
    send_diagnostic_report(response);
  }

  void set_hestia_clipboard(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::clipboard_set, "clipboard write")) {
      return;
    }
    if (!platf::clipboard_available()) {
      send_hestia_error(response, SimpleWeb::StatusCode::server_error_service_unavailable, "clipboard_unavailable", "Clipboard synchronization is unavailable on this host");
      return;
    }

    auto content_type = request->header.find("content-type");
    if (content_type == request->header.end() || !boost::istarts_with(content_type->second, "application/json")) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Content-Type must be application/json");
      return;
    }

    try {
      const nlohmann::json input = nlohmann::json::parse(request->content.string());
      if (!hestia_has_exact_keys(input, {"text"}) || !input["text"].is_string()) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request must contain only a text field");
        return;
      }
      const std::string text = input["text"].get<std::string>();
      if (text.size() > 64 * 1024 || text.find('\0') != std::string::npos || !platf::set_clipboard(text)) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Clipboard text is invalid, too large, or unavailable");
        return;
      }
      send_response(response, {{"ok", true}});
    } catch (const nlohmann::json::exception &) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request body must be valid JSON");
    }
  }

  void run_hestia_command(resp_https_t response, req_https_t request) {
    if (!authenticate_hestia_client(response, request, crypto::PERM::server_cmd, "server command execution")) {
      return;
    }

    auto content_type = request->header.find("content-type");
    if (content_type == request->header.end() || !boost::istarts_with(content_type->second, "application/json")) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Content-Type must be application/json");
      return;
    }

    try {
      const nlohmann::json input = nlohmann::json::parse(request->content.string());
      if (!hestia_has_exact_keys(input, {"id"}) || !input["id"].is_number_integer()) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request must contain an integer id field");
        return;
      }

      const int command_id = input["id"].get<int>();
      if (command_id < 0 || static_cast<size_t>(command_id) >= config::sunshine.server_cmds.size()) {
        send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Unknown server command id");
        return;
      }

      const auto &configured_command = config::sunshine.server_cmds[command_id];
      const std::string command = configured_command.cmd_val;
      const bool elevated = configured_command.elevated;
      BOOST_LOG(info) << "[HestiaAPI] executing configured server command id=" << command_id;
      std::thread([command, elevated] {
        std::error_code ec;
        auto env = proc::proc.get_env();
        auto working_dir = proc::find_working_directory(command, env);
        auto child = platf::run_command(elevated, true, command, working_dir, env, nullptr, ec, nullptr);
        if (ec) {
          BOOST_LOG(error) << "[HestiaAPI] server command failed to start: " << ec.message();
        } else {
          child.detach();
        }
      }).detach();

      send_response(response, {{"ok", true}});
    } catch (const nlohmann::json::exception &) {
      send_hestia_error(response, SimpleWeb::StatusCode::client_error_bad_request, "invalid_request", "Request body must be valid JSON");
    }
  }

  /**
   * @brief Get the locale setting.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/configLocale| GET| null}
   */
  void getLocale(resp_https_t response, req_https_t request) {
    print_req(request);

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["locale"] = config::sunshine.locale;
    send_response(response, output_tree);
  }

  /**
   * @brief Save the configuration settings.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "key": "value"
   * }
   * @endcode
   *
   * @attention{It is recommended to ONLY save the config settings that differ from the default behavior.}
   *
   * @api_examples{/api/config| POST| {"key":"value"}}
   */
  void saveConfig(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      // TODO: Input Validation
      std::stringstream config_stream;
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);
      for (const auto &[k, v] : input_tree.items()) {
        if (v.is_null() || (v.is_string() && v.get<std::string>().empty())) {
          continue;
        }

        // v.dump() will dump valid json, which we do not want for strings in the config right now
        // we should migrate the config file to straight json and get rid of all this nonsense
        config_stream << k << " = " << (v.is_string() ? v.get<std::string>() : v.dump()) << std::endl;
      }
      file_handler::write_file(config::sunshine.config_file.c_str(), config_stream.str());
      // Plasma reads this at login, so it should not wait for a Hermes restart.
      // The web UI leaves out values equal to the default, which is disabled.
      {
        bool pairing = false;
        if (const auto it = input_tree.find("hermes_kms_plasma_gpu_pairing"); it != input_tree.end()) {
          const auto value = it->is_string() ? it->get<std::string>() : it->dump();
          pairing = value == "enabled" || value == "true" || value == "1" || value == "on" || value == "yes";
        }
        config::sync_plasma_gpu_pairing(pairing);
      }
      // The web UI leaves out values equal to the default, which is disabled.
      {
        bool keep = false;
        if (const auto it = input_tree.find("keep_running"); it != input_tree.end()) {
          const auto value = it->is_string() ? it->get<std::string>() : it->dump();
          keep = value == "enabled" || value == "true" || value == "1" || value == "on" || value == "yes";
        }
        config::sync_keep_running(keep);
      }
      output_tree["status"] = true;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SaveConfig: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Whether Hermes is running inside a container.
   *
   * Both runtimes leave a marker in the image and systemd sets $container for
   * anything it starts inside one. This is not a security boundary: it only
   * decides whether offering to install a kernel module can possibly help.
   */
  bool running_in_container() {
    if (const char *marker = std::getenv("container"); marker && marker[0]) {
      return true;
    }
    std::error_code ec;
    return std::filesystem::exists("/run/.containerenv", ec) || std::filesystem::exists("/.dockerenv", ec);
  }

  /**
   * Start EVDI installation only after the user explicitly confirms it in the UI.
   * pkexec owns the privilege prompt, so Hermes never handles an admin password.
   */
  void installEvdi(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);
    nlohmann::json output_tree;

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      if (!nlohmann::json::parse(ss).value("confirm", false)) {
        bad_request(response, request, "EVDI installation requires explicit confirmation");
        return;
      }

      // Installing EVDI can only help a host that is going to use EVDI. Under
      // any other backend the package is installed, the module is loaded, and
      // nothing that follows reads either of them.
      if (config::video.virtual_display_backend != "evdi") {
        bad_request(response, request, "EVDI is not the configured virtual-display backend; installing it would change nothing.");
        return;
      }

      // A container has no polkit authority to ask, so pkexec exits non-zero and
      // the user is told the installation "failed or was cancelled" - for a
      // command that could not have worked. Even granted the privilege it would
      // install the module into the container, where it would match no kernel
      // and drive no display: the module belongs to the host.
      if (running_in_container()) {
        bad_request(response, request, "Hermes is running in a container. Install EVDI on the host - a module installed in the container matches no kernel and drives no display.");
        return;
      }

      // Fixed command only: no request data is passed to a privileged shell.
      constexpr auto install_command = R"EVDI(pkexec sh -c 'set -eu
if command -v pacman >/dev/null 2>&1; then
  pacman -S --needed --noconfirm evdi
elif command -v apt-get >/dev/null 2>&1; then
  apt-get update
  apt-get install -y evdi-dkms libevdi1
elif command -v dnf >/dev/null 2>&1; then
  dnf install -y evdi akmod-evdi
else
  echo "Unsupported package manager. Install EVDI manually." >&2
  exit 2
fi
if command -v dkms >/dev/null 2>&1; then
  dkms autoinstall -k "$(uname -r)"
fi
printf "options evdi initial_device_count=1\n" > /etc/modprobe.d/apollo-evdi.conf
modprobe -r evdi 2>/dev/null || true
modprobe evdi
printf "evdi\\n" > /etc/modules-load.d/evdi.conf')EVDI";

      if (evdi_install_status.load() == 1) {
        output_tree["status"] = true;
        output_tree["installStatus"] = "running";
        send_response(response, output_tree);
        return;
      }

      evdi_install_status.store(1);
      std::thread([install_command] {
        auto working_dir = boost::filesystem::path(std::getenv("HOME") ?: "/tmp");
        auto env = boost::this_process::environment();
        std::error_code ec;
        auto child = platf::run_command(false, true, install_command, working_dir, env, nullptr, ec, nullptr);
        if (ec) {
          BOOST_LOG(warning) << "Unable to launch EVDI installer: " << ec.message();
          evdi_install_status.store(3);
          return;
        }

        child.wait();
        if (child.exit_code() != 0) {
          BOOST_LOG(warning) << "EVDI installer exited with code " << child.exit_code();
          evdi_install_status.store(3);
          return;
        }

        proc::initVDisplayDriver();
        evdi_install_status.store(proc::vDisplayDriverStatus == VDISPLAY::DRIVER_STATUS::OK ? 2 : 3);
      }).detach();

      output_tree["status"] = true;
      output_tree["installStatus"] = "running";
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "InstallEvdi: " << e.what();
      bad_request(response, request, e.what());
      return;
    }

    send_response(response, output_tree);
  }

  /** Return the state of the EVDI installation started by this Web UI. */
  void getEvdiInstallStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["installStatus"] = evdi_install_status.load();
    output_tree["vdisplayStatus"] = (int)proc::vDisplayDriverStatus;
    output_tree["evdiInfo"] = evdi_status_json();
    output_tree["evdiDiagnostic"] = output_tree["evdiInfo"]["diagnostic"];
    output_tree["hermesKmsInfo"] = hermes_kms_status_json();
    output_tree["hermesKmsDiagnostic"] = output_tree["hermesKmsInfo"]["diagnostic"];
    send_response(response, output_tree);
  }

  /** Return the current EVDI runtime and DKMS status for the Audio/Video UI. */
  void getEvdiStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["evdiInfo"] = evdi_status_json();
    send_response(response, output_tree);
  }

  /** Return the current Hermes-KMS driver and DKMS status for the Audio/Video UI. */
  void getHermesKmsStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["hermesKmsInfo"] = hermes_kms_status_json();
    // Only here, not in every config response: it asks the compositor and
    // kscreen-doctor, which is worth it when the user opens this panel.
    output_tree["sessionFeatures"] = session_features_json();
    send_response(response, output_tree);
  }

  /**
   * @brief List the isolated sessions this server is holding.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * Not the same list as /api/clients/list, which is who may connect, nor the
   * same as who is streaming: an isolated session outlives the stream that
   * started it, so that a client can come back to the desktop it left. That is
   * also how one can be left running with nobody attached, which is the case
   * this list exists to make visible.
   */
  void getSessions(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    nlohmann::json sessions = nlohmann::json::array();
    for (const auto &session : proc::proc.list_isolated()) {
      nlohmann::json entry;
      entry["id"] = session.launch_session_id;
      entry["uuid"] = session.client_uuid;
      entry["client_name"] = session.client_name;
      entry["app_id"] = session.app_id;
      entry["app_name"] = session.app_name;
      entry["profile"] = session.profile;
      entry["compositor"] = session.compositor;
      entry["seat"] = session.seat;
      entry["display"] = session.display;
      entry["running"] = session.running;
      entry["uptime_seconds"] = session.uptime_seconds;
      // Absent rather than empty where the session has none, so the UI can tell
      // "runs as the Hermes user" from "runs as hermes-s01" without comparing
      // against a magic empty string.
      if (!session.account_user.empty()) {
        entry["account_user"] = session.account_user;
        entry["account_uid"] = session.account_uid;
      }
      if (!session.unit.empty()) {
        entry["unit"] = session.unit;
      }
      if (!session.audio_sink.empty()) {
        entry["audio_sink"] = session.audio_sink;
      }
      // Whether anybody is attached right now, which is the difference between
      // ending somebody's session and reclaiming an abandoned one.
      entry["streaming"] = rtsp_stream::find_session(session.client_uuid) != nullptr;
      sessions.push_back(std::move(entry));
    }

    output_tree["sessions"] = std::move(sessions);
    // So the UI can tell "nothing is running" from "this platform never runs
    // one", and hide the panel entirely in the second case rather than showing
    // an empty list forever.
    output_tree["supported"] = true;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /// Sample cumulative send and reported-loss counters for the Web UI bandwidth graph.
  void getSessionVideoTraffic(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    const auto traffic = rtsp_stream::session_video_traffic();
    const auto sampled_at = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()
    ).count();
    auto sessions = nlohmann::json::array();
    for (const auto &session : traffic) {
      sessions.push_back({
        {"id", session.id},
        {"client_name", session.client_name},
        {"bytes_sent", std::to_string(session.bytes_sent)},
        {"reported_lost_frames", std::to_string(session.reported_lost_frames)},
      });
    }
    send_response(response, {
      {"status", true},
      {"sampled_at_ms", sampled_at},
      {"sessions", std::move(sessions)},
    }, {{"Cache-Control", "no-store"}});
  }

  /**
   * @brief Everything the Game Mode console shows on one screen, in one call.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * A console driven with a thumbstick polls; three round trips per poll to
   * assemble one screen is three times the work and three chances to render a
   * half-updated view. What it needs is small and fits in one object: is Hermes
   * up, does anybody need a PIN typed right now, how many devices are paired,
   * and is anything streaming.
   *
   * `pending_pair` is the field the console exists for. It is true only while a
   * client's request is parked waiting for four digits, so the console can put
   * the pairing screen in front of the user at the moment it is useful instead
   * of asking them to go looking for it.
   */
  void getGameModeStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    output_tree["version"] = PROJECT_VERSION;
    output_tree["version_commit"] = PROJECT_VERSION_COMMIT;
    output_tree["hostname"] = config::nvhttp.sunshine_name;

    const auto clients = nvhttp::get_all_clients();
    output_tree["paired_clients"] = clients.is_array() ? clients.size() : 0;

    if (const auto pending = nvhttp::pending_pair_client(); pending) {
      output_tree["pending_pair"] = true;
      output_tree["pending_pair_name"] = pending->name;
      output_tree["pending_pair_id"] = pending->request_id;
      output_tree["pending_pair_address"] = pending->address;
    } else {
      output_tree["pending_pair"] = false;
    }

    output_tree["streaming_sessions"] = rtsp_stream::session_count();
    output_tree["isolated_sessions"] = proc::proc.list_isolated().size();

    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief What the system tray shows, for hermes-tray.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * hermes-tray draws the tray in a process without Hermes' capabilities and
   * polls this. The query's `after` is the last notification it has shown;
   * the answer carries the icon, the app the menu can force close, and every
   * notification since, oldest first.
   * @code{.json}
   * {
   *   "instance": "<changes when Hermes starts>",
   *   "icon": "playing",
   *   "app": "Desktop",
   *   "next": 8,
   *   "notifications": [{"seq": 7, "title": "App launched", "text": "Desktop launched.", "icon": "playing", "action": "", "path": ""}]
   * }
   * @endcode
   *
   * @api_examples{/api/tray/status?after=6| GET| null}
   */
  void getTrayStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    std::uint64_t after = 0;
    const auto query = request->parse_query_string();
    if (const auto it = query.find("after"); it != query.end()) {
      const auto &value = it->second;
      const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), after);
      if (error != std::errc {} || end != value.data() + value.size()) {
        bad_request(response, request, "after must be a notification number");
        return;
      }
    }

    auto output_tree = system_tray::status(after);
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief End one isolated session.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "uuid": "<client uuid>"
   * }
   * @endcode
   *
   * The stream is stopped first where there is one, so the client is told the
   * session ended rather than being left holding a stream into a desktop that
   * is being torn down underneath it. Ending a session does not unpair the
   * client and does not remove its account or its files: it may connect again
   * and get the same session back.
   */
  void terminateSession(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;

      const std::string uuid = input_tree.value("uuid", "");
      if (uuid.empty()) {
        bad_request(response, request, "A client uuid is required.");
        return;
      }

      const auto sessions = proc::proc.list_isolated();
      const bool known = std::ranges::any_of(sessions, [&](const auto &session) {
        return session.client_uuid == uuid;
      });
      if (!known) {
        output_tree["status"] = false;
        output_tree["error"] = "No isolated session belongs to that client.";
        send_response(response, output_tree);
        return;
      }

      nvhttp::find_and_stop_session(uuid, true);
      proc::proc.terminate_isolated_client(uuid);

      BOOST_LOG(info) << "Isolated session for client ["sv << uuid << "] was ended from the web UI."sv;
      output_tree["status"] = true;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Terminate session: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  void getClipboardStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["clipboardInfo"] = clipboard_status_json();
    output_tree["installStatus"] = clipboard_install_status.load();
    send_response(response, output_tree);
  }

  void installClipboard(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    nlohmann::json output_tree;
    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      if (!nlohmann::json::parse(ss).value("confirm", false)) {
        bad_request(response, request, "Clipboard installation requires explicit confirmation");
        return;
      }
      if (clipboard_install_status.load() == 1) {
        output_tree["status"] = true;
        output_tree["installStatus"] = "running";
        send_response(response, output_tree);
        return;
      }

      // Fixed package-manager commands only. No request value reaches the shell.
      constexpr auto install_command = R"CLIP(pkexec sh -c 'set -eu
if command -v pacman >/dev/null 2>&1; then
  pacman -S --needed --noconfirm wl-clipboard xclip
elif command -v apt-get >/dev/null 2>&1; then
  apt-get update
  apt-get install -y wl-clipboard xclip
elif command -v dnf >/dev/null 2>&1; then
  dnf install -y wl-clipboard xclip
else
  echo "Unsupported package manager. Install wl-clipboard and xclip manually." >&2
  exit 2
fi')CLIP";
      clipboard_install_status.store(1);
      std::thread([install_command] {
        auto working_dir = boost::filesystem::path(std::getenv("HOME") ?: "/tmp");
        auto env = boost::this_process::environment();
        std::error_code ec;
        auto child = platf::run_command(false, true, install_command, working_dir, env, nullptr, ec, nullptr);
        if (ec) {
          BOOST_LOG(warning) << "Unable to launch clipboard installer: " << ec.message();
          clipboard_install_status.store(3);
          return;
        }
        child.wait();
        clipboard_install_status.store(child.exit_code() == 0 ? 2 : 3);
      }).detach();
      output_tree["status"] = true;
      output_tree["installStatus"] = "running";
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "InstallClipboard: " << e.what();
      bad_request(response, request, e.what());
      return;
    }
    send_response(response, output_tree);
  }

  /**
   * @brief Upload a cover image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/covers/upload| POST| {"key":"igdb_1234","url":"https://images.igdb.com/igdb/image/upload/t_cover_big_2x/abc123.png"}}
   */
  void uploadCover(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    std::stringstream ss;

    ss << request->content.rdbuf();
    try {
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;
      std::string key = input_tree.value("key", "");
      if (key.empty()) {
        bad_request(response, request, "Cover key is required");
        return;
      }
      std::string url = input_tree.value("url", "");
      const std::string coverdir = platf::appdata().string() + "/covers/";
      file_handler::make_directory(coverdir);
      std::string path = coverdir + http::url_escape(key) + ".png";
      if (!url.empty()) {
        if (http::url_get_host(url) != "images.igdb.com") {
          bad_request(response, request, "Only images.igdb.com is allowed");
          return;
        }
        if (!http::download_file(url, path)) {
          bad_request(response, request, "Failed to download cover");
          return;
        }
      } else {
        auto data = SimpleWeb::Crypto::Base64::decode(input_tree.value("data", ""));
        std::ofstream imgfile(path);
        imgfile.write(data.data(), static_cast<int>(data.size()));
      }
      output_tree["status"] = true;
      output_tree["path"] = path;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "UploadCover: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get the logs from the log file.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/logs| GET| null}
   */
  void getLogs(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);
    std::string content = file_handler::read_file(config::sunshine.log_file.c_str());
    SimpleWeb::CaseInsensitiveMultimap headers;
    std::string contentType = "text/plain";
    headers.emplace("Content-Type", contentType);
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, content, headers);
  }

  /**
   * @brief Update existing credentials.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "currentUsername": "Current Username",
   *   "currentPassword": "Current Password",
   *   "newUsername": "New Username",
   *   "newPassword": "New Password",
   *   "confirmNewPassword": "Confirm New Password"
   * }
   * @endcode
   *
   * @api_examples{/api/password| POST| {"currentUsername":"admin","currentPassword":"admin","newUsername":"admin","newPassword":"admin","confirmNewPassword":"admin"}}
   */
  void savePassword(resp_https_t response, req_https_t request) {
    if ((!config::sunshine.username.empty() && !authenticate(response, request)) || !validateContentType(response, request, "application/json"))
      return;
    print_req(request);
    std::vector<std::string> errors;
    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;
      std::string username = input_tree.value("currentUsername", "");
      std::string newUsername = input_tree.value("newUsername", "");
      std::string password = input_tree.value("currentPassword", "");
      std::string newPassword = input_tree.value("newPassword", "");
      std::string confirmPassword = input_tree.value("confirmNewPassword", "");
      if (newUsername.empty())
        newUsername = username;
      if (newUsername.empty()) {
        errors.push_back("Invalid Username");
      } else {
        auto hash = util::hex(crypto::hash(password + config::sunshine.salt)).to_string();
        if (config::sunshine.username.empty() ||
            (boost::iequals(username, config::sunshine.username) && hash == config::sunshine.password)) {
          if (newPassword.empty() || newPassword != confirmPassword)
            errors.push_back("Password Mismatch");
          else {
            http::save_user_creds(config::sunshine.credentials_file, newUsername, newPassword);
            http::reload_user_creds(config::sunshine.credentials_file);
            sessionCookie.clear(); // force re-login
            output_tree["status"] = true;
          }
        } else {
          errors.push_back("Invalid Current Credentials");
        }
      }
      if (!errors.empty()) {
        std::string error = std::accumulate(errors.begin(), errors.end(), std::string(),
                                              [](const std::string &a, const std::string &b) {
                                                return a.empty() ? b : a + ", " + b;
                                              });
        bad_request(response, request, error);
        return;
      }
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SavePassword: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get a one-time password (OTP).
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/otp| GET| null}
   */
  void getOTP(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());

      std::string passphrase = input_tree.value("passphrase", "");
      if (passphrase.empty())
        throw std::runtime_error("Passphrase not provided!");
      if (passphrase.size() < 4)
        throw std::runtime_error("Passphrase too short!");

      std::string deviceName = input_tree.value("deviceName", "");
      output_tree["otp"] = nvhttp::request_otp(passphrase, deviceName);
      output_tree["ip"] = platf::get_local_ip_for_gateway();
      output_tree["name"] = config::nvhttp.sunshine_name;
      output_tree["status"] = true;
      output_tree["message"] = "OTP created, effective within 3 minutes.";
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "OTP creation failed: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Send a PIN code to the host.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "pin": "<pin>",
   *   "name": "Friendly Client Name",
   *   "request_id": "<id from /api/pin/pending>"
   * }
   * @endcode
   *
   * @api_examples{/api/pin| POST| {"pin":"1234","name":"My PC","request_id":"<id>"}}
   */
  void savePin(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      nlohmann::json output_tree;
      std::string pin = input_tree.value("pin", "");
      std::string name = input_tree.value("name", "");
      std::string request_id = input_tree.value("request_id", "");
      output_tree["status"] = nvhttp::pin(pin, name, request_id);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SavePin: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief List the pairing requests waiting for a PIN.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The PIN is submitted for one of these by its `id`, so the user picks the
   * device they are pairing rather than whichever request arrived first.
   * @code{.json}
   * {
   *   "requests": [{"id": "<32 hex>", "name": "Pixel 9 Pro XL", "address": "192.168.1.117"}]
   * }
   * @endcode
   *
   * @api_examples{/api/pin/pending| GET| null}
   */
  void getPendingPairs(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json requests = nlohmann::json::array();
    for (const auto &pending : nvhttp::pending_pair_requests()) {
      requests.push_back({{"id", pending.request_id}, {"name", pending.name}, {"address", pending.address}});
    }

    nlohmann::json output_tree;
    output_tree["requests"] = std::move(requests);
    send_response(response, output_tree);
  }

  /**
   * @brief Reset the display device persistence.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/reset-display-device-persistence| POST| null}
   */
  void resetDisplayDevicePersistence(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    output_tree["status"] = display_device::reset_persistence();
    send_response(response, output_tree);
  }

  /**
   * @brief Restart Hermes.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/restart| POST| null}
   */
  void restart(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    proc::proc.terminate();

    // We may not return from this call
    platf::restart();
  }

  // A quit request answers only if Hermes is still running 5 s later. The
  // thread that waits for that must let go of the response before the server
  // is destroyed: a response that outlives it crashes Hermes when the thread
  // writes or releases it, which happens whenever shutting down takes longer
  // than 5 s (closing an EVDI display can).
  namespace {
    std::mutex quit_mutex;
    std::condition_variable quit_cv;
    bool server_stopping = false;
    int quit_waiters = 0;
  }  // namespace

  /**
   * @brief Quit Hermes.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body is JSON, as for every state-changing call, and optional:
   * `{"stop_service": true}`, which the tray's Quit sends, also stops the
   * systemd user service Hermes runs in.
   *
   * @api_examples{/api/quit| POST| {"stop_service": true}}
   */
  void quit(resp_https_t response, req_https_t request) {
    // Like every other state-changing call: a form posted from another page
    // on this host cannot send application/json without a CORS preflight,
    // and the SameSite cookie does not stop a page on another port.
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    // The tray's Quit also stops the user service ({"stop_service": true}):
    // a deliberate stop keeps systemd from restarting a unit whose stop times out.
    bool stop_service = false;
    {
      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto input_tree = nlohmann::json::parse(ss.str(), nullptr, false);
      if (input_tree.is_object()) {
        const auto field = input_tree.find("stop_service");
        stop_service = field != input_tree.end() && field->is_boolean() && field->get<bool>();
      }
    }

    BOOST_LOG(warning) << "Requested quit from config page!"sv;

    proc::proc.terminate();
    if (stop_service) {
      platf::request_user_service_stop();
    }

    {
      lifetime::exit_sunshine(0, true);
    }
    // If exit fails, write a response after 5 seconds.
    {
      std::lock_guard<std::mutex> lock(quit_mutex);
      if (server_stopping) {
        return;
      }
      ++quit_waiters;
    }
    std::thread write_resp([response]() mutable {
      std::unique_lock<std::mutex> lock(quit_mutex);
      if (!quit_cv.wait_for(lock, 5s, [] { return server_stopping; })) {
        response->write();
      }
      response.reset();
      --quit_waiters;
      quit_cv.notify_all();
    });
    write_resp.detach();
  }

  /**
   * @brief Launch an application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void launchApp(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());

      // Check for required uuid field in body
      if (!input_tree.contains("uuid") || !input_tree["uuid"].is_string()) {
        bad_request(response, request, "Missing or invalid uuid in request body");
        return;
      }
      std::string uuid = input_tree["uuid"].get<std::string>();

      nlohmann::json output_tree;
      const auto &apps = proc::proc.get_apps();
      for (auto &app : apps) {
        if (app.uuid == uuid) {
          crypto::named_cert_t named_cert {
            .name = "",
            .uuid = http::unique_id,
            .perm = crypto::PERM::_all,
          };
          BOOST_LOG(info) << "Launching app ["sv << app.name << "] from web UI"sv;
          auto launch_session = nvhttp::make_launch_session(true, false, request->parse_query_string(), &named_cert);
          auto err = proc::proc.execute(app, launch_session);
          if (err) {
            // Same precedence as the client launch in nvhttp: a reason the
            // launch recorded beats the guess made from the status code.
            if (!launch_session->launch_error_message.empty()) {
              bad_request(response, request, launch_session->launch_error_message);
            } else {
              bad_request(response, request, err == 503 ?
                          "Failed to initialize video capture/encoding. Is a display connected and turned on?" :
                          "Failed to start the specified application");
            }
          } else {
            output_tree["status"] = true;
            send_response(response, output_tree);
          }
          return;
        }
      }
      BOOST_LOG(error) << "Couldn't find app with uuid ["sv << uuid << ']';
      bad_request(response, request, "Cannot find requested application");
    }
    catch (std::exception &e) {
      BOOST_LOG(warning) << "LaunchApp: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Disconnect a client.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void disconnect(resp_https_t response, req_https_t request) {
    if (!validateContentType(response, request, "application/json") || !authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      std::string uuid = input_tree.value("uuid", "");
      output_tree["status"] = nvhttp::find_and_stop_session(uuid, true);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Disconnect: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Login the user.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * The body for the POST request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "username": "<username>",
   *   "password": "<password>"
   * }
   * @endcode
   */
  void login(resp_https_t response, req_https_t request) {
    if (!checkIPOrigin(response, request) || !validateContentType(response, request, "application/json")) {
      return;
    }

    auto fg = util::fail_guard([&]{
      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
    });

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      nlohmann::json input_tree = nlohmann::json::parse(ss.str());
      std::string username = input_tree.value("username", "");
      std::string password = input_tree.value("password", "");
      std::string hash = util::hex(crypto::hash(password + config::sunshine.salt)).to_string();
      if (!boost::iequals(username, config::sunshine.username) || hash != config::sunshine.password)
        return;
      std::string sessionCookieRaw = crypto::rand_alphabet(64);
      sessionCookie = util::hex(crypto::hash(sessionCookieRaw + config::sunshine.salt)).to_string();
      cookie_creation_time = std::chrono::steady_clock::now();
      const SimpleWeb::CaseInsensitiveMultimap headers {
        { "Set-Cookie", "auth=" + sessionCookieRaw + "; Secure; SameSite=Strict; Max-Age=2592000; Path=/" }
      };
      response->write(headers);
      fg.disable();
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Web UI Login failed: ["sv << net::addr_to_normalized_string(request->remote_endpoint().address())
                               << "]: "sv << e.what();
      response->write(SimpleWeb::StatusCode::server_error_internal_server_error);
      fg.disable();
      return;
    }
  }

  /**
   * @brief Start the HTTPS server.
   */
  void start() {
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);
    write_local_api_token();
    auto token_guard = util::fail_guard(remove_local_api_token);
    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);
    https_server_t server { config::nvhttp.cert, config::nvhttp.pkey };
    server.authenticate_client = [](const req_https_t &request, SSL *ssl) {
      crypto::x509_t certificate {
#if OPENSSL_VERSION_MAJOR >= 3
        SSL_get1_peer_certificate(ssl)
#else
        SSL_get_peer_certificate(ssl)
#endif
      };
      if (!certificate) {
        return;
      }

      crypto::p_named_cert_t client;
      if (nvhttp::verify_paired_client_certificate(certificate.get(), client)) {
        request->userp = std::move(client);
      } else {
        BOOST_LOG(info) << "[HestiaAPI] unpaired client certificate rejected";
      }
    };
    server.default_resource["DELETE"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["PATCH"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["POST"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["PUT"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["GET"] = not_found;
    server.resource["^/$"]["GET"] = getIndexPage;
    server.resource["^/pin/?$"]["GET"] = getPinPage;
    server.resource["^/apps/?$"]["GET"] = getAppsPage;
    server.resource["^/config/?$"]["GET"] = getConfigPage;
    server.resource["^/password/?$"]["GET"] = getPasswordPage;
    server.resource["^/welcome/?$"]["GET"] = getWelcomePage;
    server.resource["^/login/?$"]["GET"] = getLoginPage;
    server.resource["^/troubleshooting/?$"]["GET"] = getTroubleshootingPage;
    server.resource["^/api/login"]["POST"] = login;
    server.resource["^/api/pin$"]["POST"] = savePin;
    server.resource["^/api/pin/pending$"]["GET"] = getPendingPairs;
    server.resource["^/api/otp$"]["POST"] = getOTP;
    server.resource["^/api/apps$"]["GET"] = getApps;
    server.resource["^/api/apps$"]["POST"] = saveApp;
    server.resource["^/api/apps/reorder$"]["POST"] = reorderApps;
    server.resource["^/api/library$"]["GET"] = getLibrary;
    server.resource["^/api/apps/delete$"]["POST"] = deleteApp;
    server.resource["^/api/apps/launch$"]["POST"] = launchApp;
    server.resource["^/api/apps/close$"]["POST"] = closeApp;
    server.resource["^/api/logs$"]["GET"] = getLogs;
    server.resource["^/api/metrics$"]["GET"] = getMetrics;
    server.resource["^/api/config$"]["GET"] = getConfig;
    server.resource["^/api/config$"]["POST"] = saveConfig;
    server.resource["^/api/evdi/install$"]["POST"] = installEvdi;
    server.resource["^/api/evdi/install/status$"]["GET"] = getEvdiInstallStatus;
    server.resource["^/api/evdi/status$"]["GET"] = getEvdiStatus;
    server.resource["^/api/hermes-kms/status$"]["GET"] = getHermesKmsStatus;
    server.resource["^/api/clipboard/status$"]["GET"] = getClipboardStatus;
    server.resource["^/api/clipboard/install$"]["POST"] = installClipboard;
    server.resource["^/api/hestia/v1/?$"]["GET"] = getHestiaCapabilities;
    server.resource["^/api/hestia/v1/capabilities$"]["GET"] = getHestiaCapabilities;
    server.resource["^/api/hestia/v1/session/prepare$"]["POST"] = prepare_hestia_session;
    server.resource["^/api/hestia/v1/stream/probe$"]["POST"] = start_hestia_media_probe;
    server.resource["^/api/hestia/v1/session/stop$"]["POST"] = stop_hestia_session;
    server.resource["^/api/hestia/v1/display/status$"]["GET"] = get_hestia_display_status;
    server.resource["^/api/hestia/v1/display/recover$"]["POST"] = recover_hestia_display;
    server.resource["^/api/hestia/v1/client/permissions$"]["GET"] = get_hestia_client_permissions;
    server.resource["^/api/hestia/v1/diagnostics$"]["GET"] = get_hestia_diagnostics;
    server.resource["^/api/hestia/v1/stream/info$"]["GET"] = get_hestia_stream_info;
    server.resource["^/api/hestia/v1/diagnostics/report$"]["GET"] = get_hestia_diagnostic_report;
    server.resource["^/api/diagnostics/report$"]["GET"] = getDiagnosticReport;
    server.resource["^/api/hestia/v1/clipboard$"]["GET"] = get_hestia_clipboard;
    server.resource["^/api/hestia/v1/clipboard$"]["POST"] = set_hestia_clipboard;
    server.resource["^/api/hestia/v1/commands$"]["GET"] = get_hestia_commands;
    server.resource["^/api/hestia/v1/commands/run$"]["POST"] = run_hestia_command;
    server.resource["^/api/configLocale$"]["GET"] = getLocale;
    server.resource["^/api/restart$"]["POST"] = restart;
    server.resource["^/api/quit$"]["POST"] = quit;
    server.resource["^/api/reset-display-device-persistence$"]["POST"] = resetDisplayDevicePersistence;
    server.resource["^/api/password$"]["POST"] = savePassword;
    server.resource["^/api/clients/unpair-all$"]["POST"] = unpairAll;
    server.resource["^/api/clients/list$"]["GET"] = getClients;
    server.resource["^/api/clients/update$"]["POST"] = updateClient;
    server.resource["^/api/clients/unpair$"]["POST"] = unpair;
    server.resource["^/api/clients/disconnect$"]["POST"] = disconnect;
    server.resource["^/api/gamemode/status$"]["GET"] = getGameModeStatus;
    server.resource["^/api/tray/status$"]["GET"] = getTrayStatus;
    server.resource["^/api/sessions/list$"]["GET"] = getSessions;
    server.resource["^/api/sessions/video-traffic$"]["GET"] = getSessionVideoTraffic;
    server.resource["^/api/dashboard$"]["GET"] = getDashboard;
    server.resource["^/api/sessions/terminate$"]["POST"] = terminateSession;
    server.resource["^/api/covers/upload$"]["POST"] = uploadCover;
    // Cached pages from earlier releases may still request these URLs.
    server.resource["^/images/apollo.ico$"]["GET"] = getFaviconImage;
    server.resource["^/images/logo-apollo-45.png$"]["GET"] = getHermesLogoImage;
    server.resource["^/images/hermes.ico$"]["GET"] = getFaviconImage;
    server.resource["^/images/logo-hermes-45.png$"]["GET"] = getHermesLogoImage;
    server.resource["^/assets\\/.+$"]["GET"] = getNodeModules;
    server.config.reuse_address = true;
    server.config.address = net::af_to_any_address_string(address_family);
    server.config.port = port_https;

    // Say this at startup rather than leaving the first visitor to discover a
    // broken UI. A packaging or build mismatch puts the assets somewhere other
    // than where this binary was told to look, and the symptom — a blank page —
    // gives no hint of that.
    if (!fs::exists(WEB_DIR "index.html")) {
      BOOST_LOG(error) << "Web UI assets not found in ["sv << WEB_DIR << ']';
      BOOST_LOG(error) << "The configuration UI will not render. This binary was built with "sv
                          "HERMES_ASSETS_DIR=["sv << HERMES_ASSETS_DIR << "]."sv;
    }

    auto accept_and_run = [&](auto *server) {
      try {
        server->start([port_https](unsigned short port) {
          BOOST_LOG(info) << "Configuration UI available at [https://localhost:"sv << port << "]";
        });
      } catch (boost::system::system_error &err) {
        // It's possible the exception gets thrown after calling server->stop() from a different thread
        if (shutdown_event->peek())
          return;
        BOOST_LOG(fatal) << "Couldn't start Configuration HTTPS server on port ["sv << port_https << "]: "sv << err.what();
        BOOST_LOG(fatal) << "Another host is most likely already bound to it. Hermes, Apollo and Sunshine all use this port, so only one of them can run at a time."sv;
        shutdown_event->raise(true);
        return;
      }
    };
    std::thread tcp { accept_and_run, &server };

    // The diagnostic report's stream timeline.
    std::atomic_bool stop_timeline {false};
    std::thread timeline {[&stop_timeline]() {
      using namespace std::literals;
      while (!stop_timeline) {
        for (int tick = 0; tick < 50 && !stop_timeline; ++tick) {
          std::this_thread::sleep_for(100ms);
        }
        report_timeline::record();
      }
    }};
    auto stop_timeline_guard = util::fail_guard([&]() {
      stop_timeline = true;
      timeline.join();
    });

    // Wait for any event
    shutdown_event->view();

    // Let a pending quit request drop its response while the server still exists.
    {
      std::unique_lock<std::mutex> lock(quit_mutex);
      server_stopping = true;
      quit_cv.notify_all();
      quit_cv.wait(lock, [] { return quit_waiters == 0; });
    }

    server.stop();

    tcp.join();
  }
}  // namespace confighttp
