/**
 * @file src/nvhttp.cpp
 * @brief Definitions for the nvhttp (GameStream) server.
 */
// macros
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>

// lib includes
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "config.h"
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
#include "system_tray.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"
#include "zwpad.h"


using namespace std::literals;

namespace nvhttp {

  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  using p_named_cert_t = crypto::p_named_cert_t;
  using PERM = crypto::PERM;

  bool experimental_isolated_sessions_enabled() {
    return config::video.virtual_display_backend == "hermes_kms" &&
           config::video.hermes_kms_isolated_sessions;
  }

  struct client_t {
    std::vector<p_named_cert_t> named_devices;
  };

  namespace {
    const char *source_name(proc::virtual_display_source_e source) {
      switch (source) {
        case proc::virtual_display_source_e::headless:
          return "headless";
        case proc::virtual_display_source_e::app_forced:
          return "app_forced";
        case proc::virtual_display_source_e::client:
          return "client";
        case proc::virtual_display_source_e::default_rule:
          break;
      }
      return "app";
    }

    const char *source_name(proc::scale_factor_source_e source) {
      switch (source) {
        case proc::scale_factor_source_e::app_forced:
          return "app_forced";
        case proc::scale_factor_source_e::client:
          return "client";
        case proc::scale_factor_source_e::app:
          return "app";
        case proc::scale_factor_source_e::host_default:
          break;
      }
      return "host_default";
    }
  }  // namespace

  nlohmann::json describe_applied_settings(const std::string &app_id, bool virtual_display, int scale_factor) {
    const auto apps = proc::proc.get_apps();
    const auto app = std::find_if(apps.begin(), apps.end(), [&](const proc::ctx_t &candidate) {
      return candidate.id == app_id;
    });
    if (app == apps.end()) {
      return nullptr;
    }

    rtsp_stream::launch_session_t probe {};
    probe.virtual_display = virtual_display;
    probe.client_virtual_display = virtual_display;
    probe.scale_factor = scale_factor;
    probe.client_scale_factor = scale_factor;

    const auto display = proc::decide_virtual_display(*app, probe, config::video.headless_mode);
    bool display_effective = display.use;
    std::string display_source = source_name(display.source);
    // An isolated app runs on a display of its own whatever was asked.
    if (proc::resolve_session_route(*app, experimental_isolated_sessions_enabled(), display.use,
                                    config::video.isolation_method) != proc::session_route_e::shared) {
      display_effective = true;
      display_source = "isolated_session";
    }
    const auto scale = proc::decide_scale_factor(*app, probe, config::video.default_scale_factor);

    return {
      {"virtual_display", {
        {"requested", virtual_display},
        {"effective", display_effective},
        {"source", display_source},
      }},
      {"scale_factor", {
        {"requested", scale_factor},
        {"effective", scale.percent},
        {"source", source_name(scale.source)},
      }},
    };
  }

  struct pair_session_t;

  crypto::cert_chain_t cert_chain;
  static std::string one_time_pin;
  static std::string otp_passphrase;
  static std::string otp_device_name;
  static std::chrono::time_point<std::chrono::steady_clock> otp_creation_time;

  class SunshineHTTPSServer: public SimpleWeb::ServerBase<SunshineHTTPS> {
  public:
    SunshineHTTPSServer(const std::string &certification_file, const std::string &private_key_file):
        ServerBase<SunshineHTTPS>::ServerBase(443),
        context(boost::asio::ssl::context::tls_server) {
      // Disabling TLS 1.0 and 1.1 (see RFC 8996)
      context.set_options(boost::asio::ssl::context::no_tlsv1);
      context.set_options(boost::asio::ssl::context::no_tlsv1_1);
      context.use_certificate_chain_file(certification_file);
      context.use_private_key_file(private_key_file, boost::asio::ssl::context::pem);
    }

    std::function<bool(std::shared_ptr<Request>, SSL*)> verify;
    std::function<void(std::shared_ptr<Response>, std::shared_ptr<Request>)> on_verify_failed;

  protected:
    boost::asio::ssl::context context;

    void after_bind() override {
      if (verify) {
        context.set_verify_mode(boost::asio::ssl::verify_peer | boost::asio::ssl::verify_fail_if_no_peer_cert | boost::asio::ssl::verify_client_once);
        context.set_verify_callback([](int verified, boost::asio::ssl::verify_context &ctx) {
          // To respond with an error message, a connection must be established
          return 1;
        });
      }
    }

    // This is Server<HTTPS>::accept() with SSL validation support added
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
          SimpleWeb::error_code ec;
          session->connection->socket->lowest_layer().set_option(option, ec);

          session->connection->set_timeout(config.timeout_request);
          session->connection->socket->async_handshake(boost::asio::ssl::stream_base::server, [this, session](const SimpleWeb::error_code &ec) {
            session->connection->cancel_timeout();
            auto lock = session->connection->handler_runner->continue_lock();
            if (!lock) {
              return;
            }
            if (!ec) {
              if (verify && !verify(session->request, session->connection->socket->native_handle())) {
                this->write(session, on_verify_failed);
              } else {
                this->read(session);
              }
            } else if (this->on_error) {
              this->on_error(session->request, ec);
            }
          });
        } else if (this->on_error) {
          this->on_error(session->request, ec);
        }
      });
    }
  };

  using https_server_t = SunshineHTTPSServer;
  using http_server_t = SimpleWeb::Server<SimpleWeb::HTTP>;

  struct conf_intern_t {
    std::string servercert;
    std::string pkey;
  } conf_intern;

  // uniqueID, session
  std::unordered_map<std::string, pair_session_t> map_id_sess;
  // HTTP pairing, HTTPS pairing and Web UI PIN submission run on different
  // server threads. Helpers can remove a session while the caller holds this.
  std::recursive_mutex pair_session_mutex;
  client_t client_root;
  std::atomic<uint32_t> session_id_counter;

  uint32_t launch_count() {
    return session_id_counter.load();
  }

  /**
   * @brief The clients whose pairing requests are waiting for a PIN, if any.
   *
   * Keyed by the client's uniqueID rather than a single global flag: a pairing
   * session being removed - a failure, a timeout, the success path itself -
   * must clear exactly the client it belonged to, or one client's finished
   * pairing erases another's still-waiting one.
   *
   * Tracked beside `map_id_sess` rather than read out of it: the map lives on
   * the nvhttp threads with no lock of its own, and this is read from the web
   * server's threads. A separate guarded copy is the difference between one
   * more unsynchronised reader and none.
   *
   * "Waiting for a PIN" is narrower than "has a pair session": it begins when
   * the request parks itself on `async_insert_pin.response` and ends the moment
   * a PIN is submitted, because that is exactly the window in which somebody
   * has to go and type four digits.
   */
  std::mutex pending_pair_mutex;
  std::unordered_map<std::string, pending_pair_t> pending_pairs;

  void set_pending_pair(const std::string &unique_id, pending_pair_t pending) {
    std::lock_guard lock {pending_pair_mutex};
    pending_pairs[unique_id] = std::move(pending);
  }

  void clear_pending_pair(const std::string &unique_id) {
    std::lock_guard lock {pending_pair_mutex};
    pending_pairs.erase(unique_id);
  }

  void clear_pending_pairs() {
    std::lock_guard lock {pending_pair_mutex};
    pending_pairs.clear();
  }

  struct pending_hestia_session_prepare_t {
    hestia_session_prepare_t prepare;
    std::chrono::steady_clock::time_point expires_at;
  };
  static std::mutex pending_hestia_session_prepares_mutex;
  static std::unordered_map<std::string, pending_hestia_session_prepare_t> pending_hestia_session_prepares;

  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Response>;
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Request>;
  using resp_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response>;
  using req_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request>;

  enum class op_e {
    ADD,  ///< Add certificate
    REMOVE  ///< Remove certificate
  };

  std::string get_arg(const args_t &args, const char *name, const char *default_value) {
    auto it = args.find(name);
    if (it == std::end(args)) {
      if (default_value != nullptr) {
        return std::string(default_value);
      }

      throw std::out_of_range(name);
    }
    return it->second;
  }

  // Helper function to extract command entries from a JSON object.
  cmd_list_t extract_command_entries(const nlohmann::json& j, const std::string& key) {
    cmd_list_t commands;

    // Check if the key exists in the JSON.
    if (j.contains(key)) {
      // Ensure that the value for the key is an array.
      try {
        for (const auto& item : j.at(key)) {
          try {
            // Extract "cmd" and "elevated" fields from the JSON object.
            std::string cmd = item.at("cmd").get<std::string>();
            bool elevated = util::get_non_string_json_value<bool>(item, "elevated", false);

            // Add the command entry to the list.
            commands.push_back({cmd, elevated});
          } catch (const std::exception& e) {
            BOOST_LOG(warning) << "Error parsing command entry: " << e.what();
          }
        }
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Error retrieving key \"" << key << "\": " << e.what();
      }
    } else {
      BOOST_LOG(debug) << "Key \"" << key << "\" not found in the JSON.";
    }

    return commands;
  }

  void save_state() {
    nlohmann::json root = nlohmann::json::object();
    // If the state file exists, try to read it.
    if (fs::exists(config::nvhttp.file_state)) {
      try {
        std::ifstream in(config::nvhttp.file_state);
        in >> root;
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();
        return;
      }
    }

    // Erase any previous "root" key.
    root.erase("root");

    // Create a new "root" object and set the unique id.
    root["root"] = nlohmann::json::object();
    root["root"]["uniqueid"] = http::unique_id;

    client_t &client = client_root;
    nlohmann::json named_cert_nodes = nlohmann::json::array();

    std::unordered_set<std::string> unique_certs;
    std::unordered_map<std::string, int> name_counts;

    for (auto &named_cert_p : client.named_devices) {
      // Only add each unique certificate once.
      if (unique_certs.insert(named_cert_p->cert).second) {
        nlohmann::json named_cert_node = nlohmann::json::object();
        std::string base_name = named_cert_p->name;
        // Remove any pending id suffix (e.g., " (2)") if present.
        size_t pos = base_name.find(" (");
        if (pos != std::string::npos) {
          base_name = base_name.substr(0, pos);
        }
        int count = name_counts[base_name]++;
        std::string final_name = base_name;
        if (count > 0) {
          final_name += " (" + std::to_string(count + 1) + ")";
        }
        named_cert_node["name"] = final_name;
        named_cert_node["cert"] = named_cert_p->cert;
        named_cert_node["uuid"] = named_cert_p->uuid;
        named_cert_node["display_mode"] = named_cert_p->display_mode;
        named_cert_node["perm"] = static_cast<uint32_t>(named_cert_p->perm);
        named_cert_node["enable_legacy_ordering"] = named_cert_p->enable_legacy_ordering;
        named_cert_node["allow_direct_internet"] = named_cert_p->allow_direct_internet.load();
        named_cert_node["allow_client_commands"] = named_cert_p->allow_client_commands;
        named_cert_node["always_use_virtual_display"] = named_cert_p->always_use_virtual_display;

        // Add "do" commands if available.
        if (!named_cert_p->do_cmds.empty()) {
          nlohmann::json do_cmds_node = nlohmann::json::array();
          for (const auto &cmd : named_cert_p->do_cmds) {
            do_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
          }
          named_cert_node["do"] = do_cmds_node;
        }

        // Add "undo" commands if available.
        if (!named_cert_p->undo_cmds.empty()) {
          nlohmann::json undo_cmds_node = nlohmann::json::array();
          for (const auto &cmd : named_cert_p->undo_cmds) {
            undo_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
          }
          named_cert_node["undo"] = undo_cmds_node;
        }

        named_cert_nodes.push_back(named_cert_node);
      }
    }

    root["root"]["named_devices"] = named_cert_nodes;

    try {
      std::ofstream out(config::nvhttp.file_state);
      out << root.dump(4);  // Pretty-print with an indent of 4 spaces.
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't write "sv << config::nvhttp.file_state << ": "sv << e.what();
      return;
    }
  }

  void load_state() {
    if (!fs::exists(config::nvhttp.file_state)) {
      BOOST_LOG(info) << "File "sv << config::nvhttp.file_state << " doesn't exist"sv;
      http::unique_id = uuid_util::uuid_t::generate().string();
      return;
    }

    nlohmann::json tree;
    try {
      std::ifstream in(config::nvhttp.file_state);
      in >> tree;
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();
      return;
    }

    // Check that the file contains a usable "root.uniqueid" value. Accept it
    // only if it parses as a UUID; a missing, empty, or malformed value
    // (e.g. a truncated/corrupted state file) regenerates a fresh id instead
    // of throwing and taking down the host.
    std::string uid = (tree.contains("root") && tree["root"].contains("uniqueid")) ?
                        tree["root"]["uniqueid"].get<std::string>() :
                        std::string {};
    try {
      http::uuid = uuid_util::uuid_t::parse(uid);
      http::unique_id = uid;
    } catch (const std::invalid_argument &) {
      BOOST_LOG(warning) << "State file has an invalid uniqueid; regenerating"sv;
      http::uuid = uuid_util::uuid_t::generate();
      http::unique_id = http::uuid.string();
    }

    nlohmann::json root = tree["root"];
    client_t client;  // Local client to load into

    // Import from the old format if available.
    if (root.contains("devices")) {
      for (auto &device_node : root["devices"]) {
        // For each device, if there is a "certs" array, add a named certificate.
        if (device_node.contains("certs")) {
          for (auto &el : device_node["certs"]) {
            auto named_cert_p = std::make_shared<crypto::named_cert_t>();
            named_cert_p->name = "";
            named_cert_p->cert = el.get<std::string>();
            named_cert_p->uuid = uuid_util::uuid_t::generate().string();
            named_cert_p->display_mode = "";
            named_cert_p->perm = PERM::_all;
            named_cert_p->enable_legacy_ordering = true;
            named_cert_p->allow_client_commands = true;
            named_cert_p->always_use_virtual_display = false;
            client.named_devices.emplace_back(named_cert_p);
          }
        }
      }
    }

    // Import from the new format.
    if (root.contains("named_devices")) {
      for (auto &el : root["named_devices"]) {
        auto named_cert_p = std::make_shared<crypto::named_cert_t>();
        named_cert_p->name = el.value("name", "");
        named_cert_p->cert = el.value("cert", "");
        named_cert_p->uuid = el.value("uuid", "");
        named_cert_p->display_mode = el.value("display_mode", "");
        named_cert_p->perm = (PERM)(util::get_non_string_json_value<uint32_t>(el, "perm", (uint32_t)PERM::_all)) & PERM::_all;
        named_cert_p->enable_legacy_ordering = el.value("enable_legacy_ordering", true);
        named_cert_p->allow_client_commands = el.value("allow_client_commands", true);
        named_cert_p->always_use_virtual_display = el.value("always_use_virtual_display", false);
        named_cert_p->allow_direct_internet = el.value("allow_direct_internet", false);
        // Load command entries for "do" and "undo" keys.
        named_cert_p->do_cmds = extract_command_entries(el, "do");
        named_cert_p->undo_cmds = extract_command_entries(el, "undo");
        client.named_devices.emplace_back(named_cert_p);
      }
    }

    // A pending RTSP launch may still hold a record from the old chain.
    // Require a fresh authorized launch on WAN after its record is replaced.
    for (const auto &device : client_root.named_devices) {
      device->allow_direct_internet = false;
    }
    cert_chain.clear();
    for (auto &named_cert : client.named_devices) {
      cert_chain.add(named_cert);
    }

    client_root = client;
  }

  void add_authorized_client(const p_named_cert_t& named_cert_p) {
    client_t &client = client_root;
    client.named_devices.push_back(named_cert_p);

#if defined HERMES_TRAY && HERMES_TRAY >= 1
    system_tray::update_tray_paired(named_cert_p->name);
#endif

    if (!config::sunshine.flags[config::flag::FRESH_STATE]) {
      save_state();
      load_state();
    }
  }

  std::shared_ptr<rtsp_stream::launch_session_t> make_launch_session(bool host_audio, bool input_only, const args_t &args, const crypto::named_cert_t* named_cert_p) {
    auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();

    launch_session->id = ++session_id_counter;

    // If launched from client
    if (named_cert_p->uuid != http::unique_id) {
      auto rikey = util::from_hex_vec(get_arg(args, "rikey"), true);
      std::copy(rikey.cbegin(), rikey.cend(), std::back_inserter(launch_session->gcm_key));

      launch_session->host_audio = host_audio;

      // Encrypted RTSP is enabled with client reported corever >= 1
      auto corever = util::from_view(get_arg(args, "corever", "0"));
      if (corever >= 1) {
        launch_session->rtsp_cipher = crypto::cipher::gcm_t {
          launch_session->gcm_key, false
        };
        launch_session->rtsp_iv_counter = 0;
      }
      launch_session->rtsp_url_scheme = launch_session->rtsp_cipher ? "rtspenc://"s : "rtsp://"s;

      // Generate the unique identifiers for this connection that we will send later during RTSP handshake
      unsigned char raw_payload[8];
      RAND_bytes(raw_payload, sizeof(raw_payload));
      launch_session->av_ping_payload = util::hex_vec(raw_payload);
      RAND_bytes((unsigned char *) &launch_session->control_connect_data, sizeof(launch_session->control_connect_data));

      launch_session->iv.resize(16);
      uint32_t prepend_iv = util::endian::big<uint32_t>(util::from_view(get_arg(args, "rikeyid")));
      auto prepend_iv_p = (uint8_t *) &prepend_iv;
      std::copy(prepend_iv_p, prepend_iv_p + sizeof(prepend_iv), std::begin(launch_session->iv));
    }

    std::stringstream mode;
    if (named_cert_p->display_mode.empty()) {
      auto mode_str = get_arg(args, "mode", config::video.fallback_mode.c_str());
      mode = std::stringstream(mode_str);
      BOOST_LOG(info) << "Display mode for client ["sv << named_cert_p->name <<"] requested to ["sv << mode_str << ']';
    } else {
      mode = std::stringstream(named_cert_p->display_mode);
      BOOST_LOG(info) << "Display mode for client ["sv << named_cert_p->name <<"] overriden to ["sv << named_cert_p->display_mode << ']';
    }

    // Split mode by the char "x", to populate width/height/fps
    int x = 0;
    std::string segment;
    while (std::getline(mode, segment, 'x')) {
      if (x == 0) {
        launch_session->width = atoi(segment.c_str());
      }
      if (x == 1) {
        launch_session->height = atoi(segment.c_str());
      }
      if (x == 2) {
        auto fps = atof(segment.c_str());
        if (fps < 1000) {
          fps *= 1000;
        };
        launch_session->fps = (int)fps;
        break;
      }
      x++;
    }

    // Parsing have failed or missing components
    if (x != 2) {
      launch_session->width = 1920;
      launch_session->height = 1080;
      launch_session->fps = 60000; // 60fps * 1000 denominator
    }

    launch_session->device_name = named_cert_p->name.empty() ? "HermesDisplay"s : named_cert_p->name;
    launch_session->unique_id = named_cert_p->uuid;
    launch_session->perm = named_cert_p->perm;
    launch_session->enable_sops = util::from_view(get_arg(args, "sops", "0"));
    launch_session->surround_info = util::from_view(get_arg(args, "surroundAudioInfo", "196610"));
    launch_session->surround_params = (get_arg(args, "surroundParams", ""));
    launch_session->gcmap = util::from_view(get_arg(args, "gcmap", "0"));
    launch_session->enable_hdr = util::from_view(get_arg(args, "hdrMode", "0"));
    launch_session->virtual_display = util::from_view(get_arg(args, "virtualDisplay", "0")) || named_cert_p->always_use_virtual_display;
    launch_session->scale_factor = util::from_view(get_arg(args, "scaleFactor", "100"));
    if (args.find("scaleFactor") != args.end()) {
      launch_session->client_scale_factor = launch_session->scale_factor;
    }
    launch_session->launch_mode = "normal";

    launch_session->client_do_cmds = named_cert_p->do_cmds;
    launch_session->client_undo_cmds = named_cert_p->undo_cmds;

    launch_session->input_only = input_only;

    return launch_session;
  }

  void remove_session(const pair_session_t &sess) {
    std::lock_guard lock {pair_session_mutex};
    // The argument can itself be owned by map_id_sess. Do not keep a reference
    // to its identifier while destroying that map element.
    const std::string unique_id = sess.client.uniqueID;
    clear_pending_pair(unique_id);
    map_id_sess.erase(unique_id);
  }

  bool cancel_pending_pairing(const std::string &unique_id) {
    std::lock_guard lock {pair_session_mutex};
    auto it = map_id_sess.find(unique_id);
    if (it == map_id_sess.end()) {
      return false;
    }
    const std::string id = unique_id;
    // Release an old request parked waiting for a PIN before replacing it.
    auto &response = it->second.async_insert_pin.response;
    const std::string cancelled = "<root status_code=\"409\" status_message=\"Pairing cancelled\"><paired>0</paired></root>";
    if (response.has_left() && response.left()) {
      response.left()->close_connection_after_response = true;
      response.left()->write(cancelled);
    } else if (response.has_right() && response.right()) {
      response.right()->close_connection_after_response = true;
      response.right()->write(cancelled);
    }
    clear_pending_pair(id);
    map_id_sess.erase(it);
    return true;
  }

  pair_session_t &begin_pairing_session(pair_session_t session) {
    std::lock_guard lock {pair_session_mutex};
    const std::string id = session.client.uniqueID;
    cancel_pending_pairing(id);
    return map_id_sess.emplace(id, std::move(session)).first->second;
  }

  void fail_pair(pair_session_t &sess, pt::ptree &tree, const std::string status_msg) {
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 400);
    tree.put("root.<xmlattr>.status_message", status_msg);
    remove_session(sess);  // Security measure, delete the session when something went wrong and force a re-pair
    BOOST_LOG(warning) << "Pair attempt failed due to " << status_msg;
  }

  void getservercert(pair_session_t &sess, pt::ptree &tree, const std::string &pin) {
    if (sess.last_phase != PAIR_PHASE::NONE) {
      fail_pair(sess, tree, "Out of order call to getservercert");
      return;
    }
    sess.last_phase = PAIR_PHASE::GETSERVERCERT;

    if (sess.async_insert_pin.salt.size() < 32) {
      fail_pair(sess, tree, "Salt too short");
      return;
    }

    std::string_view salt_view {sess.async_insert_pin.salt.data(), 32};

    auto salt = util::from_hex<std::array<uint8_t, 16>>(salt_view, true);

    auto key = crypto::gen_aes_key(salt, pin);
    sess.cipher_key = std::make_unique<crypto::aes_t>(key);

    tree.put("root.paired", 1);
    tree.put("root.plaincert", util::hex_vec(conf_intern.servercert, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void clientchallenge(pair_session_t &sess, pt::ptree &tree, const std::string &challenge) {
    if (sess.last_phase != PAIR_PHASE::GETSERVERCERT) {
      fail_pair(sess, tree, "Out of order call to clientchallenge");
      return;
    }
    sess.last_phase = PAIR_PHASE::CLIENTCHALLENGE;

    if (!sess.cipher_key) {
      fail_pair(sess, tree, "Cipher key not set");
      return;
    }
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    std::vector<uint8_t> decrypted;
    cipher.decrypt(challenge, decrypted);

    auto x509 = crypto::x509(conf_intern.servercert);
    auto sign = crypto::signature(x509);
    auto serversecret = crypto::rand(16);

    decrypted.insert(std::end(decrypted), std::begin(sign), std::end(sign));
    decrypted.insert(std::end(decrypted), std::begin(serversecret), std::end(serversecret));

    auto hash = crypto::hash({(char *) decrypted.data(), decrypted.size()});
    auto serverchallenge = crypto::rand(16);

    std::string plaintext;
    plaintext.reserve(hash.size() + serverchallenge.size());

    plaintext.insert(std::end(plaintext), std::begin(hash), std::end(hash));
    plaintext.insert(std::end(plaintext), std::begin(serverchallenge), std::end(serverchallenge));

    std::vector<uint8_t> encrypted;
    cipher.encrypt(plaintext, encrypted);

    sess.serversecret = std::move(serversecret);
    sess.serverchallenge = std::move(serverchallenge);

    tree.put("root.paired", 1);
    tree.put("root.challengeresponse", util::hex_vec(encrypted, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void serverchallengeresp(pair_session_t &sess, pt::ptree &tree, const std::string &encrypted_response) {
    if (sess.last_phase != PAIR_PHASE::CLIENTCHALLENGE) {
      fail_pair(sess, tree, "Out of order call to serverchallengeresp");
      return;
    }
    sess.last_phase = PAIR_PHASE::SERVERCHALLENGERESP;

    if (!sess.cipher_key || sess.serversecret.empty()) {
      fail_pair(sess, tree, "Cipher key or serversecret not set");
      return;
    }

    std::vector<uint8_t> decrypted;
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    cipher.decrypt(encrypted_response, decrypted);

    sess.clienthash = std::move(decrypted);

    auto serversecret = sess.serversecret;
    auto sign = crypto::sign256(crypto::pkey(conf_intern.pkey), serversecret);

    serversecret.insert(std::end(serversecret), std::begin(sign), std::end(sign));

    tree.put("root.pairingsecret", util::hex_vec(serversecret, true));
    tree.put("root.paired", 1);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void clientpairingsecret(pair_session_t &sess, pt::ptree &tree, const std::string &client_pairing_secret) {
    if (sess.last_phase != PAIR_PHASE::SERVERCHALLENGERESP) {
      fail_pair(sess, tree, "Out of order call to clientpairingsecret");
      return;
    }
    sess.last_phase = PAIR_PHASE::CLIENTPAIRINGSECRET;

    auto &client = sess.client;

    if (client_pairing_secret.size() <= 16) {
      fail_pair(sess, tree, "Client pairing secret too short");
      return;
    }

    std::string_view secret {client_pairing_secret.data(), 16};
    std::string_view sign {client_pairing_secret.data() + secret.size(), client_pairing_secret.size() - secret.size()};

    auto x509 = crypto::x509(client.cert);
    if (!x509) {
      fail_pair(sess, tree, "Invalid client certificate");
      return;
    }
    auto x509_sign = crypto::signature(x509);

    std::string data;
    data.reserve(sess.serverchallenge.size() + x509_sign.size() + secret.size());

    data.insert(std::end(data), std::begin(sess.serverchallenge), std::end(sess.serverchallenge));
    data.insert(std::end(data), std::begin(x509_sign), std::end(x509_sign));
    data.insert(std::end(data), std::begin(secret), std::end(secret));

    auto hash = crypto::hash(data);

    // if hash not correct, probably MITM
    bool same_hash = hash.size() == sess.clienthash.size() && std::equal(hash.begin(), hash.end(), sess.clienthash.begin());
    auto verify = crypto::verify256(crypto::x509(client.cert), secret, sign);
    if (same_hash && verify) {
      tree.put("root.paired", 1);

      auto named_cert_p = std::make_shared<crypto::named_cert_t>();
      named_cert_p->name = client.name;
      for (char& c : named_cert_p->name) {
        if (c == '(') c = '[';
        else if (c == ')') c = ']';
      }
      named_cert_p->cert = std::move(client.cert);
      named_cert_p->uuid = uuid_util::uuid_t::generate().string();
      // If the device is the first one paired with the server, assign full permission.
      if (client_root.named_devices.empty()) {
        named_cert_p->perm = PERM::_all;
      } else {
        named_cert_p->perm = PERM::_default;
      }

      named_cert_p->enable_legacy_ordering = true;
      named_cert_p->allow_client_commands = true;
      named_cert_p->always_use_virtual_display = false;

      // Keep sess alive until the single remove_session() below. Erasing it
      // here made that later cleanup dereference a destroyed map value.
      add_authorized_client(named_cert_p);
    } else {
      tree.put("root.paired", 0);
      BOOST_LOG(warning) << "Pair attempt failed due to same_hash: " << same_hash << ", verify: " << verify;
    }

    remove_session(sess);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  template<class T>
  struct tunnel;

  template<>
  struct tunnel<SunshineHTTPS> {
    static auto constexpr to_string = "HTTPS"sv;
  };

  template<>
  struct tunnel<SimpleWeb::HTTP> {
    static auto constexpr to_string = "NONE"sv;
  };

  inline crypto::named_cert_t* get_verified_cert(req_https_t request) {
    return (crypto::named_cert_t*)request->userp.get();
  }

  template <class Handler>
  auto require_paired_client_origin(Handler handler) {
    return [handler = std::move(handler)](resp_https_t response, req_https_t request) {
      if (net::paired_client_origin_allowed(get_verified_cert(request)->allow_direct_internet.load(), request->remote_endpoint().address())) {
        handler(response, request);
        return;
      }

      pt::ptree tree;
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Direct Internet connections are disabled for this device in Hermes Device Management.");
      std::ostringstream data;
      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    };
  }

  template <class T>
  void print_req(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    BOOST_LOG(debug) << "TUNNEL :: "sv << tunnel<T>::to_string;

    BOOST_LOG(debug) << "METHOD :: "sv << request->method;
    BOOST_LOG(debug) << "DESTINATION :: "sv << request->path;

    for (auto &[name, val] : request->header) {
      BOOST_LOG(debug) << name << " -- " << val;
    }

    BOOST_LOG(debug) << " [--] "sv;

    for (auto &[name, val] : request->parse_query_string()) {
      BOOST_LOG(debug) << name << " -- " << val;
    }

    BOOST_LOG(debug) << " [--] "sv;
  }

  template<class T>
  void not_found(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    pt::ptree tree;
    tree.put("root.<xmlattr>.status_code", 404);

    std::ostringstream data;

    pt::write_xml(data, tree);
    response->write(SimpleWeb::StatusCode::client_error_not_found, data.str());
    response->close_connection_after_response = true;
  }

  template <class T>
  void pair(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    std::lock_guard lock {pair_session_mutex};

    pt::ptree tree;

    auto fg = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    if (!config::sunshine.enable_pairing) {
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Pairing is disabled for this instance");

      return;
    }

    auto args = request->parse_query_string();
    if (args.find("uniqueid"s) == std::end(args)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing uniqueid parameter");

      return;
    }

    auto uniqID {get_arg(args, "uniqueid")};

    args_t::const_iterator it;
    if (it = args.find("phrase"); it != std::end(args)) {
      if (it->second == "getservercert"sv) {
        pair_session_t sess;

        auto deviceName { get_arg(args, "devicename") };

        if (deviceName == "roth"sv) {
          deviceName = "Legacy Moonlight Client";
        }

        const auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
        if (pairing_request_conflicts(uniqID, address)) {
          tree.put("root.paired", 0);
          tree.put("root.<xmlattr>.status_code", 409);
          tree.put("root.<xmlattr>.status_message", "Another device's pairing request is waiting for its PIN");
          return;
        }

        sess.client.uniqueID = std::move(uniqID);
        sess.client.name = std::move(deviceName);
        sess.request_id = util::hex_vec(crypto::rand(16));
        sess.address = address;
        sess.client.cert = util::from_hex_vec(get_arg(args, "clientcert"), true);

        auto &new_session = begin_pairing_session(std::move(sess));

        new_session.async_insert_pin.salt = std::move(get_arg(args, "salt"));

        auto it = args.find("otpauth");
        if (it != std::end(args)) {
          if (one_time_pin.empty() || (std::chrono::steady_clock::now() - otp_creation_time > OTP_EXPIRE_DURATION)) {
            one_time_pin.clear();
            otp_passphrase.clear();
            otp_device_name.clear();
            tree.put("root.<xmlattr>.status_code", 503);
            tree.put("root.<xmlattr>.status_message", "OTP auth not available.");
          } else {
            auto hash = util::hex(crypto::hash(one_time_pin + new_session.async_insert_pin.salt + otp_passphrase), true);

            if (hash.to_string_view() == it->second) {

              if (!otp_device_name.empty()) {
                new_session.client.name = std::move(otp_device_name);
              }

              getservercert(new_session, tree, one_time_pin);

              one_time_pin.clear();
              otp_passphrase.clear();
              otp_device_name.clear();
              return;
            }
          }

          // Always return positive, attackers will fail in the next steps.
          getservercert(new_session, tree, crypto::rand(16));
          return;
        }

        if (config::sunshine.flags[config::flag::PIN_STDIN]) {
          std::string pin;

          std::cout << "Please insert pin: "sv;
          std::getline(std::cin, pin);

          getservercert(new_session, tree, pin);
        } else {
#if defined HERMES_TRAY && HERMES_TRAY >= 1
          system_tray::update_tray_require_pin();
#endif
          set_pending_pair(new_session.client.uniqueID, {new_session.request_id, new_session.client.name, new_session.address});
          new_session.async_insert_pin.response = std::move(response);
          new_session.pin_requested_at = std::chrono::steady_clock::now();

          fg.disable();
          return;
        }
      } else if (it->second == "pairchallenge"sv) {
        tree.put("root.paired", 1);
        tree.put("root.<xmlattr>.status_code", 200);
        return;
      }
    }

    auto sess_it = map_id_sess.find(uniqID);
    if (sess_it == std::end(map_id_sess)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Invalid uniqueid");

      return;
    }

    if (it = args.find("clientchallenge"); it != std::end(args)) {
      auto challenge = util::from_hex_vec(it->second, true);
      clientchallenge(sess_it->second, tree, challenge);
    } else if (it = args.find("serverchallengeresp"); it != std::end(args)) {
      auto encrypted_response = util::from_hex_vec(it->second, true);
      serverchallengeresp(sess_it->second, tree, encrypted_response);
    } else if (it = args.find("clientpairingsecret"); it != std::end(args)) {
      auto pairingsecret = util::from_hex_vec(it->second, true);
      clientpairingsecret(sess_it->second, tree, pairingsecret);
    } else {
      tree.put("root.<xmlattr>.status_code", 404);
      tree.put("root.<xmlattr>.status_message", "Invalid pairing request");
    }
  }

  void cancel_pairing_request(std::shared_ptr<SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response> response,
                              std::shared_ptr<SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request> request) {
    auto args = request->parse_query_string();
    pt::ptree tree;
    auto id = args.find("uniqueid");
    if (id == args.end() || id->second.empty()) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing uniqueid parameter");
    } else {
      // Unauthenticated legacy /unpair cancels only the pending handshake.
      // Revoking a trusted certificate still requires the authenticated Web UI.
      // A request waiting for its PIN is cancelled only from its own address:
      // Moonlight clients share one uniqueid, so anyone else could cancel it
      // and send their own request in its place.
      std::lock_guard lock {pair_session_mutex};
      const auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
      if (pairing_request_conflicts(id->second, address)) {
        tree.put("root.paired", 0);
        tree.put("root.<xmlattr>.status_code", 409);
        tree.put("root.<xmlattr>.status_message", "Another device's pairing request is waiting for its PIN");
      } else {
        cancel_pending_pairing(id->second);
        tree.put("root.<xmlattr>.status_code", 200);
        tree.put("root.paired", 0);
      }
    }
    std::ostringstream data;
    pt::write_xml(data, tree);
    response->write(data.str());
    response->close_connection_after_response = true;
  }

  std::optional<pending_pair_t> pending_pair_client() {
    std::lock_guard lock {pending_pair_mutex};
    if (pending_pairs.empty()) {
      return std::nullopt;
    }
    return pending_pairs.begin()->second;
  }

  std::vector<pending_pair_t> pending_pair_requests() {
    std::lock_guard lock {pending_pair_mutex};
    std::vector<pending_pair_t> requests;
    requests.reserve(pending_pairs.size());
    for (const auto &[_, pending] : pending_pairs) {
      requests.push_back(pending);
    }
    return requests;
  }

  namespace {
    /// The request is parked on its HTTP response, waiting for the PIN.
    bool waiting_for_pin(const pair_session_t &session) {
      const auto &response = session.async_insert_pin.response;
      return session.last_phase == PAIR_PHASE::NONE &&
             ((response.has_left() && response.left()) || (response.has_right() && response.right()));
    }
  }  // namespace

  bool holds_pin_request(const std::string &waiting_address, std::chrono::steady_clock::time_point waiting_since, const std::string &address, std::chrono::steady_clock::time_point now) {
    return waiting_address != address && now - waiting_since < pin_request_hold;
  }

  bool pairing_request_conflicts(const std::string &unique_id, const std::string &address) {
    std::lock_guard lock {pair_session_mutex};
    const auto it = map_id_sess.find(unique_id);
    return it != map_id_sess.end() && waiting_for_pin(it->second) &&
           holds_pin_request(it->second.address, it->second.pin_requested_at, address, std::chrono::steady_clock::now());
  }

  bool pin(std::string pin, std::string name, const std::string &request_id) {
    std::lock_guard lock {pair_session_mutex};
    pt::ptree tree;
    if (map_id_sess.empty()) {
      return false;
    }

    // ensure pin is 4 digits
    if (pin.size() != 4) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put(
        "root.<xmlattr>.status_message",
        std::format("Pin must be 4 digits, {} provided", pin.size())
      );
      return false;
    }

    // ensure all pin characters are numeric
    if (!std::all_of(pin.begin(), pin.end(), ::isdigit)) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Pin must be numeric");
      return false;
    }

    // The PIN goes to the request the user picked, and only while it is
    // waiting for one: never to whichever request the map yields first, which
    // could be another device's that arrived in the meantime.
    if (request_id.empty()) {
      return false;
    }
    auto pending = std::find_if(map_id_sess.begin(), map_id_sess.end(), [&request_id](const auto &entry) {
      return entry.second.request_id == request_id && waiting_for_pin(entry.second);
    });
    if (pending == map_id_sess.end()) {
      return false;
    }
    auto &sess = pending->second;
    clear_pending_pair(sess.client.uniqueID);
    if (!name.empty()) {
      sess.client.name = name;
    }
    // getservercert() can reject and erase sess. Keep the waiting response
    // independently so both the success and rejection paths can reply safely.
    auto async_response = std::move(sess.async_insert_pin.response);
    sess.async_insert_pin.response = std::decay_t<decltype(async_response.left())>();
    getservercert(sess, tree, pin);

    // response to the request for pin
    std::ostringstream data;
    pt::write_xml(data, tree);

    if (async_response.has_left() && async_response.left()) {
      async_response.left()->write(data.str());
    } else if (async_response.has_right() && async_response.right()) {
      async_response.right()->write(data.str());
    } else {
      return false;
    }

    // response to the current request
    return true;
  }

  template<class T>
  void serverinfo(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    int pair_status = 0;
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      auto args = request->parse_query_string();
      auto clientID = args.find("uniqueid"s);

      if (clientID != std::end(args)) {
        pair_status = 1;
      }
    }

    auto local_endpoint = request->local_endpoint();

    pt::ptree tree;

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put("root.hostname", config::nvhttp.sunshine_name);

    tree.put("root.appversion", VERSION);
    tree.put("root.GfeVersion", GFE_VERSION);
    tree.put("root.uniqueid", http::unique_id);
    tree.put("root.HttpsPort", net::map_port(PORT_HTTPS));
    tree.put("root.ExternalPort", net::map_port(PORT_HTTP));
    tree.put("root.MaxLumaPixelsHEVC", video::active_hevc_mode > 1 ? "1869449984" : "0");

    // Only include the MAC address for requests sent from paired clients over HTTPS.
    // For HTTP requests, use a placeholder MAC address that Moonlight knows to ignore.
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      tree.put("root.mac", platf::get_mac_address(net::addr_to_normalized_string(local_endpoint.address())));

      auto named_cert_p = get_verified_cert(request);
      const bool origin_allowed = net::paired_client_origin_allowed(named_cert_p->allow_direct_internet.load(), request->remote_endpoint().address());
      if (origin_allowed && !!(named_cert_p->perm & PERM::server_cmd)) {
        pt::ptree& root_node = tree.get_child("root");

        if (config::sunshine.server_cmds.size() > 0) {
          // Broadcast server_cmds
          for (const auto& cmd : config::sunshine.server_cmds) {
            pt::ptree cmd_node;
            cmd_node.put_value(cmd.cmd_name);
            root_node.push_back(std::make_pair("ServerCommand", cmd_node));
          }
        }
      } else {
        BOOST_LOG(debug) << "Permission Get ServerCommand denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";
      }

      tree.put("root.Permission", std::to_string((uint32_t)named_cert_p->perm));
      tree.put("root.HermesClientOriginAllowed", origin_allowed);

      tree.put("root.VirtualDisplayCapable", true);
      tree.put("root.HermesHevcHdr10Plus", std::string {video::hevc_hdr10plus_status()});
      tree.put("root.HermesAv1Hdr10Plus", std::string {video::av1_hdr10plus_status()});
      if (!!(named_cert_p->perm & PERM::_all_actions)) {
        tree.put("root.VirtualDisplayDriverReady", proc::vDisplayDriverStatus == VDISPLAY::DRIVER_STATUS::OK);
      } else {
        tree.put("root.VirtualDisplayDriverReady", true);
      }
    } else {
      tree.put("root.mac", "00:00:00:00:00:00");
      tree.put("root.Permission", "0");
    }

    // Moonlight clients track LAN IPv6 addresses separately from LocalIP which is expected to
    // always be an IPv4 address. If we return that same IPv6 address here, it will clobber the
    // stored LAN IPv4 address. To avoid this, we need to return an IPv4 address in this field
    // when we get a request over IPv6.
    //
    // HACK: We should return the IPv4 address of local interface here, but we don't currently
    // have that implemented. For now, we will emulate the behavior of GFE+GS-IPv6-Forwarder,
    // which returns 127.0.0.1 as LocalIP for IPv6 connections. Moonlight clients with IPv6
    // support know to ignore this bogus address.
    if (local_endpoint.address().is_v6() && !local_endpoint.address().to_v6().is_v4_mapped()) {
      tree.put("root.LocalIP", "127.0.0.1");
    } else {
      tree.put("root.LocalIP", net::addr_to_normalized_string(local_endpoint.address()));
    }

    uint32_t codec_mode_flags = SCM_H264;
    if (video::last_encoder_probe_supported_yuv444_for_codec[0]) {
      codec_mode_flags |= SCM_H264_HIGH8_444;
    }
    if (video::active_hevc_mode >= 2) {
      codec_mode_flags |= SCM_HEVC;
      if (video::last_encoder_probe_supported_yuv444_for_codec[1]) {
        codec_mode_flags |= SCM_HEVC_REXT8_444;
      }
    }
    if (video::active_hevc_mode >= 3) {
      codec_mode_flags |= SCM_HEVC_MAIN10;
      if (video::last_encoder_probe_supported_yuv444_for_codec[1]) {
        codec_mode_flags |= SCM_HEVC_REXT10_444;
      }
    }
    if (video::active_av1_mode >= 2) {
      codec_mode_flags |= SCM_AV1_MAIN8;
      if (video::last_encoder_probe_supported_yuv444_for_codec[2]) {
        codec_mode_flags |= SCM_AV1_HIGH8_444;
      }
    }
    if (video::active_av1_mode >= 3) {
      codec_mode_flags |= SCM_AV1_MAIN10;
      if (video::last_encoder_probe_supported_yuv444_for_codec[2]) {
        codec_mode_flags |= SCM_AV1_HIGH10_444;
      }
    }
    if (config::video.pyrowave && video::pyrowave_available()) {
      codec_mode_flags |= video::PYROWAVE_SERVER_CODEC_MODE;
    }
    tree.put("root.ServerCodecModeSupport", codec_mode_flags);

    tree.put("root.PairStatus", pair_status);

    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      auto named_cert_p = get_verified_cert(request);
      const bool isolated_sessions = experimental_isolated_sessions_enabled();
      const auto isolated_appid = isolated_sessions ?
                                    proc::proc.running_for_client(named_cert_p->uuid) :
                                    0;
      int current_appid = isolated_appid > 0 ?
                            isolated_appid :
                            proc::proc.running();
      // When input only mode is enabled, the only resume method should be launching the same app again.
      if (config::input.enable_input_only_mode && current_appid != proc::input_only_app_id) {
        current_appid = 0;
      }
      tree.put("root.currentgame", current_appid);
      tree.put(
        "root.currentgameuuid",
        isolated_appid > 0 ?
          proc::proc.running_app_uuid_for_client(named_cert_p->uuid) :
          proc::proc.get_running_app_uuid()
      );
      tree.put("root.state", current_appid > 0 ? "SUNSHINE_SERVER_BUSY" : "SUNSHINE_SERVER_FREE");
    } else {
      tree.put("root.currentgame", 0);
      tree.put("root.currentgameuuid", "");
      tree.put("root.state", "SUNSHINE_SERVER_FREE");
    }

    std::ostringstream data;

    pt::write_xml(data, tree);
    response->write(data.str());
    response->close_connection_after_response = true;
  }

  nlohmann::json get_all_clients() {
    nlohmann::json named_cert_nodes = nlohmann::json::array();
    client_t &client = client_root;
    std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

    for (auto &named_cert : client.named_devices) {
      nlohmann::json named_cert_node;
      named_cert_node["name"] = named_cert->name;
      named_cert_node["uuid"] = named_cert->uuid;
      named_cert_node["display_mode"] = named_cert->display_mode;
      named_cert_node["perm"] = static_cast<uint32_t>(named_cert->perm);
      named_cert_node["enable_legacy_ordering"] = named_cert->enable_legacy_ordering;
      named_cert_node["allow_direct_internet"] = named_cert->allow_direct_internet.load();
      named_cert_node["allow_client_commands"] = named_cert->allow_client_commands;
      named_cert_node["always_use_virtual_display"] = named_cert->always_use_virtual_display;

      // Add "do" commands if available
      if (!named_cert->do_cmds.empty()) {
        nlohmann::json do_cmds_node = nlohmann::json::array();
        for (const auto &cmd : named_cert->do_cmds) {
          do_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
        }
        named_cert_node["do"] = do_cmds_node;
      }

      // Add "undo" commands if available
      if (!named_cert->undo_cmds.empty()) {
        nlohmann::json undo_cmds_node = nlohmann::json::array();
        for (const auto &cmd : named_cert->undo_cmds) {
          undo_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
        }
        named_cert_node["undo"] = undo_cmds_node;
      }

      // Determine connection status
      bool connected = false;
      if (connected_uuids.empty()) {
        connected = false;
      } else {
        for (auto it = connected_uuids.begin(); it != connected_uuids.end(); ++it) {
          if (*it == named_cert->uuid) {
            connected = true;
            connected_uuids.erase(it);
            break;
          }
        }
      }
      named_cert_node["connected"] = connected;

      named_cert_nodes.push_back(named_cert_node);
    }

    return named_cert_nodes;
  }

  void applist(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;

    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto &apps = tree.add_child("root", pt::ptree {});

    apps.put("<xmlattr>.status_code", 200);

    auto named_cert_p = get_verified_cert(request);
    if (!!(named_cert_p->perm & PERM::_all_actions)) {
      const auto isolated_appid = experimental_isolated_sessions_enabled() ?
                                    proc::proc.running_for_client(named_cert_p->uuid) :
                                    0;
      auto current_appid = isolated_appid > 0 ?
                             isolated_appid :
                             proc::proc.running();
      auto should_hide_inactive_apps = config::input.enable_input_only_mode && current_appid > 0 && current_appid != proc::input_only_app_id;

      auto app_list = proc::proc.get_apps();

      bool enable_legacy_ordering = config::sunshine.legacy_ordering && named_cert_p->enable_legacy_ordering;
      size_t bits;
      if (enable_legacy_ordering) {
        bits = zwpad::pad_width_for_count(app_list.size());
      }

      for (size_t i = 0; i < app_list.size(); i++) {
        auto& app = app_list[i];
        auto appid = util::from_view(app.id);
        if (should_hide_inactive_apps) {
          if (
            appid != current_appid
            && appid != proc::input_only_app_id
            && appid != proc::terminate_app_id
          ) {
            continue;
          }
        } else {
          if (appid == proc::terminate_app_id) {
            continue;
          }
        }

        std::string app_name;
        if (enable_legacy_ordering) {
          app_name = zwpad::pad_for_ordering(app.name, bits, i);
        } else {
          app_name = app.name;
        }

        pt::ptree app_node;

        app_node.put("IsHdrSupported"s, video::active_hevc_mode == 3 ? 1 : 0);
        app_node.put("AppTitle"s, app_name);
        app_node.put("UUID", app.uuid);
        app_node.put("IDX", app.idx);
        app_node.put("ID", app.id);

        apps.push_back(std::make_pair("App", std::move(app_node)));
      }
    } else {
      BOOST_LOG(debug) << "Permission ListApp denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      pt::ptree app_node;

      app_node.put("IsHdrSupported"s, 0);
      app_node.put("AppTitle"s, "Permission Denied");
      app_node.put("UUID", "");
      app_node.put("IDX", "0");
      app_node.put("ID", "114514");

      apps.push_back(std::make_pair("App", std::move(app_node)));

      return;
    }

  }

  void launch(bool &host_audio, resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto args = request->parse_query_string();

    auto appid_str = get_arg(args, "appid", "0");
    auto appuuid_str = get_arg(args, "appuuid", "");
    auto appid = util::from_view(appid_str);
    auto named_cert_p = get_verified_cert(request);
    const bool isolated_sessions = experimental_isolated_sessions_enabled();

    const auto host_current_appid = proc::proc.running();
    const auto host_current_app_uuid = proc::proc.get_running_app_uuid();
    const auto isolated_current_appid = isolated_sessions ?
                                          proc::proc.running_for_client(named_cert_p->uuid) :
                                          0;
    const auto isolated_current_app_uuid = isolated_sessions ?
                                             proc::proc.running_app_uuid_for_client(named_cert_p->uuid) :
                                             std::string {};

    bool is_input_only =
      config::input.enable_input_only_mode &&
      (appid == proc::input_only_app_id || appuuid_str == REMOTE_INPUT_UUID);

    const proc::ctx_t *requested_app = nullptr;
    if (!is_input_only && (appid > 0 || !appuuid_str.empty())) {
      const auto &apps = proc::proc.get_apps();
      const auto app_iter = std::find_if(
        apps.begin(),
        apps.end(),
        [&appid_str, &appuuid_str](const auto &app) {
          return app.id == appid_str || app.uuid == appuuid_str;
        }
      );
      if (app_iter != apps.end()) {
        requested_app = &*app_iter;
      }
    }

    auto perm = PERM::launch;

    BOOST_LOG(verbose) << "Launching app [" << appid_str << "] with UUID [" << appuuid_str << "]";
    // BOOST_LOG(verbose) << "QS: " << request->query_string;

    // Before Hestia one-shot state is consumed, only relax launch permission
    // when this app cannot become isolated. Assume a virtual display, because
    // Hestia may still request one.
    bool permission_isolated = false;
    if (requested_app) {
      permission_isolated =
        proc::resolve_session_route(
          *requested_app,
          isolated_sessions,
          true,
          config::video.isolation_method
        ) != proc::session_route_e::shared;
    }

    const auto permission_current_appid =
      permission_isolated ? isolated_current_appid : host_current_appid;
    const auto &permission_current_app_uuid =
      permission_isolated ? isolated_current_app_uuid : host_current_app_uuid;

    if (
      !permission_isolated
      && permission_current_appid > 0
      && (appuuid_str != TERMINATE_APP_UUID || appid != proc::terminate_app_id)
      && (
        is_input_only
        || appid == permission_current_appid
        || (!appuuid_str.empty() && appuuid_str == permission_current_app_uuid)
      )
    ) {
      perm = PERM::_allow_view;
    }

    if (!(named_cert_p->perm & perm)) {
      BOOST_LOG(debug) << "Permission LaunchApp denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Permission denied");

      return;
    }
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args) ||
      args.find("localAudioPlayMode"s) == std::end(args) ||
      (args.find("appid"s) == std::end(args) && args.find("appuuid"s) == std::end(args))
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required launch parameter");

      return;
    }

    if (!is_input_only) {
      // Special handling for the "terminate" app
      if (
        (config::input.enable_input_only_mode && appid == proc::terminate_app_id)
        || appuuid_str == TERMINATE_APP_UUID
      ) {
        const auto stream_route =
          rtsp_stream::session_is_isolated(named_cert_p->uuid);
        const bool terminate_isolated =
          stream_route.value_or(
            isolated_sessions &&
            proc::proc.isolated_client_present(named_cert_p->uuid)
          );

        rtsp_stream::cancel_pending_launch(named_cert_p->uuid);
        BOOST_LOG(info) << "Client " << named_cert_p->name << " launched Terminate" << (terminate_isolated ? " for its isolated session." : ".");
        if (terminate_isolated) {
          rtsp_stream::terminate_session(named_cert_p->uuid);
          proc::proc.terminate_isolated_client(named_cert_p->uuid);
        } else {
          proc::proc.terminate();
        }

        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 410);
        tree.put("root.<xmlattr>.status_message", "App terminated.");

        return;
      }

    }

    host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    auto launch_session = make_launch_session(host_audio, is_input_only, args, named_cert_p);
    launch_session->paired_client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);
    launch_session->dolby_vision_game = requested_app && requested_app->dolby_vision_game;
    launch_session->game_hdr_mapping = requested_app && requested_app->game_hdr_mapping;
    if (!is_input_only) {
      if (const auto hestia_prepare = take_hestia_session_prepare(named_cert_p->uuid)) {
        launch_session->width = hestia_prepare->width;
        launch_session->height = hestia_prepare->height;
        launch_session->fps = hestia_prepare->fps * 1000;
        launch_session->enable_hdr = hestia_prepare->hdr;
        launch_session->virtual_display = hestia_prepare->virtual_display;
        launch_session->client_virtual_display = hestia_prepare->virtual_display;
        launch_session->scale_factor = hestia_prepare->scale_factor;
        launch_session->client_scale_factor = static_cast<int>(hestia_prepare->scale_factor);
        launch_session->launch_mode = hestia_prepare->launch_mode;
        BOOST_LOG(info) << "[HestiaAPI] applying prepared session for client " << named_cert_p->uuid
                        << ": " << launch_session->width << 'x' << launch_session->height
                        << '@' << hestia_prepare->fps << "Hz virtual_display=" << launch_session->virtual_display
                        << " launch_mode=" << launch_session->launch_mode;
      }
    }

    auto session_route = proc::session_route_e::shared;
    if (requested_app) {
      const auto decision = proc::decide_virtual_display(
        *requested_app,
        *launch_session,
        config::video.headless_mode
      );
      if (launch_session->client_virtual_display && decision.use != *launch_session->client_virtual_display) {
        BOOST_LOG(info) << "[Settings] Virtual display " << (decision.use ? "on" : "off") << " for ["
                        << requested_app->name << "]: the client asked for "
                        << (*launch_session->client_virtual_display ? "on" : "off") << ", but "
                        << proc::describe(decision.source) << '.';
      } else {
        BOOST_LOG(info) << "[Settings] Virtual display " << (decision.use ? "on" : "off") << " for ["
                        << requested_app->name << "]: " << proc::describe(decision.source) << '.';
      }
      launch_session->virtual_display = decision.use;
      launch_session->virtual_display_decided = true;
      const auto scale = proc::decide_scale_factor(*requested_app, *launch_session, config::video.default_scale_factor);
      if (launch_session->client_scale_factor && scale.percent != *launch_session->client_scale_factor) {
        BOOST_LOG(info) << "[Settings] Resolution scale " << scale.percent << "% for [" << requested_app->name
                        << "]: the client asked for " << *launch_session->client_scale_factor << "%, but "
                        << proc::describe(scale.source) << '.';
      } else {
        BOOST_LOG(info) << "[Settings] Resolution scale " << scale.percent << "% for [" << requested_app->name
                        << "]: " << proc::describe(scale.source) << '.';
      }
      const bool virtual_display_requested = decision.use;
      session_route = proc::resolve_session_route(
        *requested_app,
        isolated_sessions,
        virtual_display_requested,
        config::video.isolation_method
      );
    }

    const bool isolated_launch =
      session_route != proc::session_route_e::shared;

    const auto current_appid =
      isolated_launch ? isolated_current_appid : host_current_appid;
    const auto &current_app_uuid =
      isolated_launch ? isolated_current_app_uuid : host_current_app_uuid;

    if (
      !is_input_only
      && !isolated_launch
      && host_current_appid > 0
      && host_current_appid != proc::input_only_app_id
      && (
        (appid > 0 && appid != host_current_appid)
        || (!appuuid_str.empty() && appuuid_str != host_current_app_uuid)
      )
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "An app is already running on this host");
      return;
    }

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    bool no_active_sessions = rtsp_stream::shared_session_count() == 0;
    // Whether this request started the app or the isolated session, as
    // opposed to finding it already running.
    bool started_here = false;

    if (is_input_only) {
      BOOST_LOG(info) << "Launching input only session..."sv;

      launch_session->client_do_cmds.clear();
      launch_session->client_undo_cmds.clear();

      // Still probe encoders once, if input only session is launched first
      // But we're ignoring if it's successful or not
      if (no_active_sessions && !proc::proc.virtual_display) {
        video::probe_encoders();
        if (current_appid == 0) {
          proc::proc.launch_input_only();
        }
      }
    } else if (appid > 0 || !appuuid_str.empty()) {
      if (isolated_launch) {
        const auto &apps = proc::proc.get_apps();
        const auto app_iter = std::find_if(
          apps.begin(),
          apps.end(),
          [&appid_str, &appuuid_str](const auto &app) {
            return app.id == appid_str || app.uuid == appuuid_str;
          }
        );
        if (app_iter == apps.end()) {
          BOOST_LOG(error) << "Couldn't find app with ID [" << appid_str
                           << "] or UUID [" << appuuid_str << ']';
          tree.put("root.<xmlattr>.status_code", 404);
          tree.put("root.<xmlattr>.status_message", "Cannot find requested application");
          tree.put("root.gamesession", 0);
          return;
        }
        if (!app_iter->allow_client_commands) {
          launch_session->client_do_cmds.clear();
          launch_session->client_undo_cmds.clear();
        }

        const auto err = proc::proc.execute_isolated(*app_iter, launch_session);
        if (err) {
          tree.put("root.<xmlattr>.status_code", err);
          if (!launch_session->launch_error_message.empty()) {
            tree.put("root.<xmlattr>.status_message", launch_session->launch_error_message);
          } else {
            tree.put(
              "root.<xmlattr>.status_message",
              err == 409 ?
                "This client already owns an isolated session." :
                err == 503 ?
                  "Failed to start the isolated compositor/capture session." :
                  "Failed to start the specified application"
            );
          }
          tree.put("root.gamesession", 0);
          return;
        }
        started_here = true;
      } else if (appid == current_appid || (!appuuid_str.empty() && appuuid_str == current_app_uuid)) {
        // We're basically resuming the same app

        BOOST_LOG(debug) << "Resuming app [" << proc::proc.get_last_run_app_name() << "] from launch app path...";

        if (!proc::proc.allow_client_commands || !named_cert_p->allow_client_commands) {
          launch_session->client_do_cmds.clear();
          launch_session->client_undo_cmds.clear();
        }

        if (current_appid == proc::input_only_app_id) {
          launch_session->input_only = true;
        }

        if (no_active_sessions && !proc::proc.virtual_display) {
          display_device::configure_display(config::video, *launch_session);
          if (video::probe_encoders()) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 503);
            tree.put("root.<xmlattr>.status_message", "Failed to initialize video capture/encoding. Is a display connected and turned on?");

            return;
          }
        }
      } else {
        const auto& apps = proc::proc.get_apps();
        auto app_iter = std::find_if(apps.begin(), apps.end(), [&appid_str, &appuuid_str](const auto _app) {
          return _app.id == appid_str || _app.uuid == appuuid_str;
        });

        if (app_iter == apps.end()) {
          BOOST_LOG(error) << "Couldn't find app with ID ["sv << appid_str << "] or UUID ["sv << appuuid_str << ']';
          tree.put("root.<xmlattr>.status_code", 404);
          tree.put("root.<xmlattr>.status_message", "Cannot find requested application");
          tree.put("root.gamesession", 0);
          return;
        }

        if (!app_iter->allow_client_commands) {
          launch_session->client_do_cmds.clear();
          launch_session->client_undo_cmds.clear();
        }

        auto err = proc::proc.execute(*app_iter, launch_session);
        if (err) {
          tree.put("root.<xmlattr>.status_code", err);
          if (!launch_session->launch_error_message.empty()) {
            tree.put("root.<xmlattr>.status_message", launch_session->launch_error_message);
          } else {
            tree.put(
              "root.<xmlattr>.status_message",
              err == 503
                ? "Failed to initialize video capture/encoding. Is a display connected and turned on?"
                : "Failed to start the specified application");
          }
          tree.put("root.gamesession", 0);

          return;
        }
        started_here = true;
      }
    } else {
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "How did you get here?");
      tree.put("root.gamesession", 0);
    }

    if (!is_input_only &&
        !isolated_launch &&
        config::video.virtual_display_backend == "hermes_kms" &&
        config::video.hermes_kms_multi_output &&
        (proc::proc.virtual_display || launch_session->virtual_display || config::video.headless_mode) &&
        !launch_session->session_scoped_virtual_display) {
      if (const int result = proc::proc.prepare_session_virtual_display(launch_session); result != 0) {
        tree.put("root.<xmlattr>.status_code", result);
        tree.put("root.<xmlattr>.status_message", "No independent Hermes-KMS output is available for this client.");
        tree.put("root.gamesession", 0);
        return;
      }
    }

    // One real frame through capture, conversion and encoding, before the
    // client is told the stream is ready, while no stream holds the encoder.
    if (!is_input_only && rtsp_stream::session_count() == 0) {
      video::config_t stream {};
      stream.display_name = launch_session->display_name;
      stream.kwin_wayland_socket = launch_session->kwin_wayland_socket;
      stream.kwin_pipewire_socket = launch_session->kwin_pipewire_socket;
      // The preflight must know that the client asked for HDR; an HDR output
      // cannot be validated by trying to capture it as an SDR-only stream.
      stream.dynamicRange = launch_session->enable_hdr ? 1 : 0;
      stream.framerate = launch_session->fps / 1000;
      std::string failure;
      if (video::check_capture_path(stream, failure, named_cert_p->uuid)) {
        if (config::video.ignore_encoder_probe_failure) {
          // The same escape hatch the encoder probe honours.
          BOOST_LOG(warning) << "Capture readiness: " << failure << "; continuing due to user configuration."sv;
        } else {
          BOOST_LOG(error) << "Capture readiness: " << failure;
          // Undo what this launch started. Left running, the app would be
          // resumed by the client's retry, which skips this check.
          if (started_here) {
            if (isolated_launch) {
              proc::proc.terminate_isolated(
                launch_session->isolated_runtime_owner_id ? launch_session->isolated_runtime_owner_id : launch_session->id
              );
            } else {
              proc::proc.terminate();
              display_device::revert_configuration();
            }
          }
          // An output prepared above for this launch alone has no stream to release it.
          if (!isolated_launch && launch_session->session_virtual_display_cleanup_pending) {
            VDISPLAY::removeVirtualDisplay(launch_session->display_guid);
            launch_session->session_virtual_display_cleanup_pending = false;
            launch_session->session_scoped_virtual_display = false;
            launch_session->display_name.clear();
          }
          tree.put("root.<xmlattr>.status_code", 503);
          tree.put("root.<xmlattr>.status_message", failure + ".");
          tree.put("root.gamesession", 0);
          return;
        }
      }
    } else if (!is_input_only) {
      // Another stream holds the encoder, so this launch ran no check: an
      // earlier one of this client's would describe a stream it no longer has.
      video::forget_capture_readiness(named_cert_p->uuid);
    }

    if (!rtsp_stream::launch_session_raise(launch_session)) {
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "Another client is still completing its RTSP handshake. Please retry.");
      tree.put("root.gamesession", 0);
      return;
    }

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.gamesession", 1);
  }

  void resume(bool &host_audio, resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto named_cert_p = get_verified_cert(request);
    const bool isolated_sessions_enabled = experimental_isolated_sessions_enabled();
    if (!(named_cert_p->perm & PERM::_allow_view)) {
      BOOST_LOG(debug) << "Permission ViewApp denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Permission denied");

      return;
    }

    const auto isolated_current_appid = isolated_sessions_enabled ?
                                          proc::proc.running_for_client(named_cert_p->uuid) :
                                          0;
    const bool isolated_resume = isolated_current_appid > 0;
    const auto current_appid = isolated_resume ?
                                 isolated_current_appid :
                                 proc::proc.running();

    if (isolated_resume && rtsp_stream::find_session(named_cert_p->uuid)) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 409);
      tree.put("root.<xmlattr>.status_message", "This client already has an active stream");
      return;
    }
    if (current_appid == 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "No running app to resume");

      return;
    }

    auto args = request->parse_query_string();
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required resume parameter");

      return;
    }

    // Newer Moonlight clients send localAudioPlayMode on /resume too,
    // so we should use it if it's present in the args and there are
    // no active sessions we could be interfering with.
    const bool no_active_sessions {rtsp_stream::session_count() == 0};
    const bool no_active_shared_sessions {rtsp_stream::shared_session_count() == 0};
    if (no_active_sessions && args.find("localAudioPlayMode"s) != std::end(args)) {
      host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    }
    auto launch_session = make_launch_session(host_audio, false, args, named_cert_p);
    launch_session->paired_client = std::static_pointer_cast<crypto::named_cert_t>(request->userp);
    const auto &apps = proc::proc.get_apps();
    const auto current_app = std::ranges::find(apps, std::to_string(current_appid), &proc::ctx_t::id);
    launch_session->dolby_vision_game = current_app != apps.end() && current_app->dolby_vision_game;
    launch_session->game_hdr_mapping = current_app != apps.end() && current_app->game_hdr_mapping;

    if ((!isolated_resume && !proc::proc.allow_client_commands) ||
        !named_cert_p->allow_client_commands) {
      launch_session->client_do_cmds.clear();
      launch_session->client_undo_cmds.clear();
    }

    if (isolated_resume && !proc::proc.prepare_isolated_resume(launch_session)) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", launch_session->launch_error_message.empty() ? "No isolated session is available to resume" : launch_session->launch_error_message);
      return;
    }

    if (config::input.enable_input_only_mode && current_appid == proc::input_only_app_id) {
      launch_session->input_only = true;
    }

    if (!isolated_resume && no_active_shared_sessions && !proc::proc.virtual_display) {
      // We want to prepare display only if there are no active sessions
      // and the current session isn't virtual display at the moment.
      // This should be done before probing encoders as it could change the active displays.
      display_device::configure_display(config::video, *launch_session);

      // Probe encoders again before streaming to ensure our chosen
      // encoder matches the active GPU (which could have changed
      // due to hotplugging, driver crash, primary monitor change,
      // or any number of other factors).
      if (video::probe_encoders()) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Failed to initialize video capture/encoding. Is a display connected and turned on?");

        return;
      }
    }
    else if (!isolated_resume && no_active_shared_sessions && proc::proc.virtual_display && !proc::proc.display_name.empty()) {
      // A resumed app keeps its virtual display, but every client brings its
      // own mode. Without this, the first client's geometry outlives it: A
      // streams at 1440p and disconnects, B resumes the same app at 1080p and
      // gets A's mode.
      int target_fps = launch_session->fps ? launch_session->fps : 60000;
      if (target_fps < 1000) {
        target_fps *= 1000;
      }
      if (launch_session->width > 0 && launch_session->height > 0) {
        // No activateVirtualDisplayOutput() here, unlike the launch path in
        // process.cpp: reaching this branch requires a running app that still
        // owns its virtual display, so the output was activated at launch and
        // is kept alive by the session. Only the mode may differ for the new
        // client. The deadline is shorter than the default because this runs
        // synchronously inside the /resume handler and clients time out on long
        // stalls; on failure the stream simply keeps the display's active mode.
        const int change_result = VDISPLAY::changeDisplaySettings(
          proc::proc.display_name.c_str(),
          launch_session->width,
          launch_session->height,
          target_fps,
          1500
        );
        if (change_result != 0) {
          // Capture re-reads the active scanout geometry on init, so the
          // encoders below follow the display's real mode, not the request.
          BOOST_LOG(warning) << "Virtual display did not reach "sv
                             << launch_session->width << 'x' << launch_session->height
                             << "; streaming the display's active mode instead."sv;
        }
      }

      if (!VDISPLAY::configureVirtualDisplayHdr(proc::proc.display_name, launch_session->enable_hdr)) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "The virtual display could not apply the requested HDR/SDR mode.");
        return;
      }

      if (video::probe_encoders()) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Failed to initialize video capture/encoding. Is a display connected and turned on?");

        return;
      }
    }

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    if (config::video.virtual_display_backend == "hermes_kms" &&
        !isolated_resume &&
        config::video.hermes_kms_multi_output &&
        (proc::proc.virtual_display || launch_session->virtual_display || config::video.headless_mode)) {
      if (const int result = proc::proc.prepare_session_virtual_display(launch_session); result != 0) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", result);
        tree.put("root.<xmlattr>.status_message", "No independent Hermes-KMS output is available for this client.");
        return;
      }
    }

    if (!rtsp_stream::launch_session_raise(launch_session)) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "Another client is still completing its RTSP handshake. Please retry.");
      return;
    }

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.resume", 1);

#if defined HERMES_TRAY && HERMES_TRAY >= 1
    system_tray::update_tray_client_connected(named_cert_p->name);
#endif
  }

  void cancel(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto named_cert_p = get_verified_cert(request);
    if (!(named_cert_p->perm & PERM::launch)) {
      BOOST_LOG(debug) << "Permission CancelApp denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Permission denied");

      return;
    }

    tree.put("root.cancel", 1);
    tree.put("root.<xmlattr>.status_code", 200);

    const auto stream_route =
      rtsp_stream::session_is_isolated(named_cert_p->uuid);
    const bool cancel_isolated =
      stream_route.value_or(
        experimental_isolated_sessions_enabled() &&
        proc::proc.isolated_client_present(named_cert_p->uuid)
      );

    rtsp_stream::cancel_pending_launch(named_cert_p->uuid);
    BOOST_LOG(info) << "Client " << named_cert_p->name << " quit its app" << (cancel_isolated ? " and isolated session." : ".");
    if (cancel_isolated) {
      rtsp_stream::terminate_session(named_cert_p->uuid);
      proc::proc.terminate_isolated_client(named_cert_p->uuid);
    } else {
      rtsp_stream::terminate_shared_sessions();
      if (proc::proc.running() > 0) {
        proc::proc.terminate();
      }
      // Shared-host display state does not belong to isolated runtimes.
      display_device::revert_configuration();
    }
  }

  void appasset(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto fg = util::fail_guard([&]() {
      response->write(SimpleWeb::StatusCode::server_error_internal_server_error);
      response->close_connection_after_response = true;
    });

    auto named_cert_p = get_verified_cert(request);

    if (!(named_cert_p->perm & PERM::_all_actions)) {
      BOOST_LOG(debug) << "Permission Get AppAsset denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      fg.disable();
      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    auto app_image = proc::proc.get_app_image(util::from_view(get_arg(args, "appid")));

    auto asset = read_app_asset(app_image);
    fg.disable();

    // Keep this after write(): Simple-Web-Server omits Content-Length once the flag is set.
    auto close_connection = util::fail_guard([&response]() {
      response->close_connection_after_response = true;
    });

    if (asset.status != SimpleWeb::StatusCode::success_ok) {
      BOOST_LOG(warning) << "Couldn't serve app image ["sv << app_image << "]: "sv << SimpleWeb::status_code(asset.status);
      response->write(asset.status);
      return;
    }

    response->write(asset.status, asset.image, {{"Content-Type", "image/png"}});
  }

  app_asset_t read_app_asset(const std::string &path) {
    std::error_code ec;
    const auto status = fs::status(path, ec);
    if (status.type() == fs::file_type::not_found) {
      return {SimpleWeb::StatusCode::client_error_not_found, {}};
    }
    if (ec || !fs::is_regular_file(status)) {
      return {SimpleWeb::StatusCode::server_error_internal_server_error, {}};
    }

    // Read the whole image before any header goes out, so Content-Length matches the body.
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = in.tellg();
    std::string image;
    if (size >= 0 && !std::cmp_greater(size, image.max_size())) {
      image.resize(static_cast<std::size_t>(size));
      if (in.seekg(0).read(image.data(), size)) {
        return {SimpleWeb::StatusCode::success_ok, std::move(image)};
      }
    }

    return {SimpleWeb::StatusCode::server_error_internal_server_error, {}};
  }

  void getClipboard(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto named_cert_p = get_verified_cert(request);

    if (
      !(named_cert_p->perm & PERM::_allow_view)
      || !(named_cert_p->perm & PERM::clipboard_read)
    ) {
      BOOST_LOG(debug) << "Permission Read Clipboard denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    auto clipboard_type = get_arg(args, "type");
    if (clipboard_type != "text"sv) {
      BOOST_LOG(debug) << "Clipboard type [" << clipboard_type << "] is not supported!";

      response->write(SimpleWeb::StatusCode::client_error_bad_request);
      response->close_connection_after_response = true;
      return;
    }

    std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

    bool found = !connected_uuids.empty();

    if (found) {
      found = (std::find(connected_uuids.begin(), connected_uuids.end(), named_cert_p->uuid) != connected_uuids.end());
    }

    if (!found) {
      BOOST_LOG(debug) << "Client ["<< named_cert_p->name << "] trying to get clipboard is not connected to a stream";

      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      response->close_connection_after_response = true;
      return;
    }

    std::string content = platf::get_clipboard();
    response->write(content);
    return;
  }

  void
  setClipboard(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto named_cert_p = get_verified_cert(request);

    if (
      !(named_cert_p->perm & PERM::_allow_view)
      || !(named_cert_p->perm & PERM::clipboard_set)
    ) {
      BOOST_LOG(debug) << "Permission Write Clipboard denied for [" << named_cert_p->name << "] (" << (uint32_t)named_cert_p->perm << ")";

      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    auto clipboard_type = get_arg(args, "type");
    if (clipboard_type != "text"sv) {
      BOOST_LOG(debug) << "Clipboard type [" << clipboard_type << "] is not supported!";

      response->write(SimpleWeb::StatusCode::client_error_bad_request);
      response->close_connection_after_response = true;
      return;
    }

    std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

    bool found = !connected_uuids.empty();

    if (found) {
      found = (std::find(connected_uuids.begin(), connected_uuids.end(), named_cert_p->uuid) != connected_uuids.end());
    }

    if (!found) {
      BOOST_LOG(debug) << "Client ["<< named_cert_p->name << "] trying to set clipboard is not connected to a stream";

      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      response->close_connection_after_response = true;
      return;
    }

    std::string content = request->content.string();

    bool success = platf::set_clipboard(content);

    if (!success) {
      BOOST_LOG(debug) << "Setting clipboard failed!";

      response->write(SimpleWeb::StatusCode::server_error_internal_server_error);
      response->close_connection_after_response = true;
    }

    response->write();
    return;
  }

  void setup(const std::string &pkey, const std::string &cert) {
    conf_intern.pkey = pkey;
    conf_intern.servercert = cert;
  }

  bool verify_paired_client_certificate(X509 *certificate, crypto::p_named_cert_t &named_cert_out) {
    return certificate != nullptr && cert_chain.verify(certificate, named_cert_out) == nullptr;
  }

  void store_hestia_session_prepare(const std::string &client_uuid, hestia_session_prepare_t prepare) {
    std::lock_guard lock(pending_hestia_session_prepares_mutex);
    pending_hestia_session_prepares[client_uuid] = {
      .prepare = std::move(prepare),
      .expires_at = std::chrono::steady_clock::now() + 60s,
    };
  }

  std::optional<hestia_session_prepare_t> take_hestia_session_prepare(const std::string &client_uuid) {
    std::lock_guard lock(pending_hestia_session_prepares_mutex);
    const auto it = pending_hestia_session_prepares.find(client_uuid);
    if (it == pending_hestia_session_prepares.end()) {
      return std::nullopt;
    }

    if (it->second.expires_at < std::chrono::steady_clock::now()) {
      pending_hestia_session_prepares.erase(it);
      return std::nullopt;
    }

    auto prepare = std::move(it->second.prepare);
    pending_hestia_session_prepares.erase(it);
    return prepare;
  }

  void clear_hestia_session_prepare(const std::string &client_uuid) {
    std::lock_guard lock(pending_hestia_session_prepares_mutex);
    pending_hestia_session_prepares.erase(client_uuid);
  }

  void start() {
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);

    auto port_http = net::map_port(PORT_HTTP);
    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);

    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];

    if (!clean_slate) {
      load_state();
    }

    auto pkey = file_handler::read_file(config::nvhttp.pkey.c_str());
    auto cert = file_handler::read_file(config::nvhttp.cert.c_str());
    setup(pkey, cert);

    // resume doesn't always get the parameter "localAudioPlayMode"
    // launch will store it in host_audio
    bool host_audio {};

    https_server_t https_server {config::nvhttp.cert, config::nvhttp.pkey};
    http_server_t http_server;

    // Verify certificates after establishing connection
    https_server.verify = [](req_https_t req, SSL *ssl) {
      crypto::x509_t x509 {
#if OPENSSL_VERSION_MAJOR >= 3
        SSL_get1_peer_certificate(ssl)
#else
        SSL_get_peer_certificate(ssl)
#endif
      };
      if (!x509) {
        BOOST_LOG(info) << "unknown -- denied"sv;
        return false;
      }

      bool verified = false;
      p_named_cert_t named_cert_p;

      auto fg = util::fail_guard([&]() {
        char subject_name[256];

        X509_NAME_oneline(X509_get_subject_name(x509.get()), subject_name, sizeof(subject_name));

        if (verified) {
          BOOST_LOG(debug) << subject_name << " -- "sv << "verified, device name: "sv << named_cert_p->name;
        } else {
          BOOST_LOG(debug) << subject_name << " -- "sv << "denied"sv;
        }

      });

      auto err_str = cert_chain.verify(x509.get(), named_cert_p);
      if (err_str) {
        BOOST_LOG(warning) << "SSL Verification error :: "sv << err_str;
        return verified;
      }

      verified = true;
      req->userp = named_cert_p;

      return true;
    };

    https_server.on_verify_failed = [](resp_https_t resp, req_https_t req) {
      pt::ptree tree;
      auto g = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        resp->write(data.str());
        resp->close_connection_after_response = true;
      });

      tree.put("root.<xmlattr>.status_code"s, 401);
      tree.put("root.<xmlattr>.query"s, req->path);
      tree.put("root.<xmlattr>.status_message"s, "The client is not authorized. Certificate verification failed."s);
    };

    https_server.default_resource["GET"] = not_found<SunshineHTTPS>;
    https_server.resource["^/serverinfo$"]["GET"] = serverinfo<SunshineHTTPS>;
    https_server.resource["^/pair$"]["GET"] = pair<SunshineHTTPS>;
    https_server.resource["^/applist$"]["GET"] = require_paired_client_origin(applist);
    https_server.resource["^/appasset$"]["GET"] = require_paired_client_origin(appasset);
    https_server.resource["^/launch$"]["GET"] = require_paired_client_origin([&host_audio](auto resp, auto req) {
      launch(host_audio, resp, req);
    });
    https_server.resource["^/resume$"]["GET"] = require_paired_client_origin([&host_audio](auto resp, auto req) {
      resume(host_audio, resp, req);
    });
    https_server.resource["^/cancel$"]["GET"] = require_paired_client_origin(cancel);
    https_server.resource["^/actions/clipboard$"]["GET"] = require_paired_client_origin(getClipboard);
    https_server.resource["^/actions/clipboard$"]["POST"] = require_paired_client_origin(setClipboard);

    https_server.config.reuse_address = true;
    https_server.config.address = net::af_to_any_address_string(address_family);
    https_server.config.port = port_https;

    http_server.default_resource["GET"] = not_found<SimpleWeb::HTTP>;
    http_server.resource["^/serverinfo$"]["GET"] = serverinfo<SimpleWeb::HTTP>;
    http_server.resource["^/pair$"]["GET"] = pair<SimpleWeb::HTTP>;
    http_server.resource["^/unpair$"]["GET"] = cancel_pairing_request;

    http_server.config.reuse_address = true;
    http_server.config.address = net::af_to_any_address_string(address_family);
    http_server.config.port = port_http;

    auto accept_and_run = [&](auto *http_server) {
      try {
        http_server->start();
      } catch (boost::system::system_error &err) {
        // It's possible the exception gets thrown after calling http_server->stop() from a different thread
        if (shutdown_event->peek()) {
          return;
        }

        BOOST_LOG(fatal) << "Couldn't start http server on ports ["sv << port_http << ", "sv << port_https << "]: "sv << err.what();
        BOOST_LOG(fatal) << "Another host is most likely already bound to them. Hermes, Apollo and Sunshine all use these ports, so only one of them can run at a time."sv;
        shutdown_event->raise(true);
        return;
      }
    };
    std::thread ssl {accept_and_run, &https_server};
    std::thread tcp {accept_and_run, &http_server};

    // Wait for any event
    shutdown_event->view();

    {
      std::lock_guard lock {pair_session_mutex};
      clear_pending_pairs();
      map_id_sess.clear();
    }

    https_server.stop();
    http_server.stop();

    ssl.join();
    tcp.join();
  }

  std::string request_otp(const std::string& passphrase, const std::string& deviceName) {
    if (passphrase.size() < 4) {
      return "";
    }

    one_time_pin = crypto::rand_alphabet(4, "0123456789"sv);
    otp_passphrase = passphrase;
    otp_device_name = deviceName;
    otp_creation_time = std::chrono::steady_clock::now();

    return one_time_pin;
  }

  void
  erase_all_clients() {
    for (const auto &device : client_root.named_devices) {
      device->allow_direct_internet = false;
    }
    client_t client;
    client_root = client;
    cert_chain.clear();
    save_state();
    load_state();
  }

  void stop_session(stream::session_t& session, bool graceful) {
    if (graceful) {
      stream::session::graceful_stop(session);
    } else {
      stream::session::stop(session, stream::session::termination_reason_e::SERVER_STOPPED);
    }
  }

  bool find_and_stop_session(const std::string& uuid, bool graceful) {
    auto session = rtsp_stream::find_session(uuid);
    if (session) {
      stop_session(*session, graceful);
      return true;
    }
    return false;
  }

  void update_session_info(stream::session_t& session, const std::string& name, const crypto::PERM newPerm) {
    stream::session::update_device_info(session, name, newPerm);
  }

  bool find_and_udpate_session_info(const std::string& uuid, const std::string& name, const crypto::PERM newPerm) {
    auto session = rtsp_stream::find_session(uuid);
    if (session) {
      update_session_info(*session, name, newPerm);
      return true;
    }
    return false;
  }

  bool update_device_info(
    const std::string& uuid,
    const std::string& name,
    const std::string& display_mode,
    const cmd_list_t& do_cmds,
    const cmd_list_t& undo_cmds,
    const crypto::PERM newPerm,
    const bool enable_legacy_ordering,
    const bool allow_client_commands,
    const bool always_use_virtual_display,
    std::optional<bool> allow_direct_internet
  ) {
    find_and_udpate_session_info(uuid, name, newPerm);

    client_t &client = client_root;
    auto it = client.named_devices.begin();
    for (; it != client.named_devices.end(); ++it) {
      auto named_cert_p = *it;
      if (named_cert_p->uuid == uuid) {
        named_cert_p->name = name;
        named_cert_p->display_mode = display_mode;
        named_cert_p->perm = newPerm;
        named_cert_p->do_cmds = do_cmds;
        named_cert_p->undo_cmds = undo_cmds;
        named_cert_p->enable_legacy_ordering = enable_legacy_ordering;
        named_cert_p->allow_client_commands = allow_client_commands;
        named_cert_p->always_use_virtual_display = always_use_virtual_display;
        if (allow_direct_internet.has_value()) {
          named_cert_p->allow_direct_internet = *allow_direct_internet;
        }
        save_state();
        return true;
      }
    }

    return false;
  }

  bool unpair_client(const std::string_view uuid) {
    bool removed = false;
    client_t &client = client_root;
    for (auto it = client.named_devices.begin(); it != client.named_devices.end();) {
      if ((*it)->uuid == uuid) {
        (*it)->allow_direct_internet = false;
        it = client.named_devices.erase(it);
        removed = true;
      } else {
        ++it;
      }
    }

    save_state();
    load_state();

    if (removed) {
      auto session = rtsp_stream::find_session(uuid);
      if (session) {
        stop_session(*session, true);
      }

      if (client.named_devices.empty()) {
        proc::proc.terminate();
      }
    }

    return removed;
  }
}  // namespace nvhttp
