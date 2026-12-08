/**
 * @file src/nvhttp.h
 * @brief Declarations for the nvhttp (GameStream) server.
 */
// macros
#pragma once

// standard includes
#include <string>
#include <chrono>
#include <list>
#include <optional>

// lib includes
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include "crypto.h"
#include "rtsp.h"
#include "thread_safe.h"

using namespace std::chrono_literals;

/**
 * @brief Contains all the functions and variables related to the nvhttp (GameStream) server.
 */
namespace nvhttp {

  using args_t = SimpleWeb::CaseInsensitiveMultimap;
  using cmd_list_t = std::list<crypto::command_entry_t>;

  /**
   * @brief The protocol version.
   * @details The version of the GameStream protocol we are mocking.
   * @note The negative 4th number indicates to Moonlight that this is Sunshine.
   */
  constexpr auto VERSION = "7.1.431.-1";

  /**
   * @brief The GFE version we are replicating.
   */
  constexpr auto GFE_VERSION = "3.23.0.74";

  /**
   * @brief The HTTP port, as a difference from the config port.
   */
  constexpr auto PORT_HTTP = 0;

  /**
   * @brief The HTTPS port, as a difference from the config port.
   */
  constexpr auto PORT_HTTPS = -5;

  constexpr auto OTP_EXPIRE_DURATION = 180s;

  /**
   * @brief Start the nvhttp server.
   * @examples
   * nvhttp::start();
   * @examples_end
   */
  void start();

  /**
   * @brief How many launch and resume requests have been accepted so far.
   *
   * A request counted here is not a streaming session until its RTSP handshake
   * completes; a caller waiting for a quiet moment compares two readings.
   */
  uint32_t launch_count();

  std::string
  get_arg(const args_t &args, const char *name, const char *default_value = nullptr);

  // Helper function to extract command entries
  cmd_list_t
  extract_command_entries(const nlohmann::json& j, const std::string& key);

  std::shared_ptr<rtsp_stream::launch_session_t>
  make_launch_session(bool host_audio, bool input_only, const args_t &args, const crypto::named_cert_t* named_cert_p);

  /**
   * @brief Setup the nvhttp server.
   * @param pkey
   * @param cert
   */
  void setup(const std::string &pkey, const std::string &cert);

  /**
   * @brief Verify a TLS client certificate against the paired-client store.
   * @param certificate The peer certificate obtained from a TLS connection.
   * @param named_cert_out The paired-client record when verification succeeds.
   * @return True when the certificate belongs to a paired client.
   */
  bool verify_paired_client_certificate(X509 *certificate, crypto::p_named_cert_t &named_cert_out);

  struct hestia_session_prepare_t {
    bool virtual_display = false;
    int width = 0;
    int height = 0;
    int fps = 0;
    bool hdr = false;
    uint32_t scale_factor = 100;
    std::string launch_mode = "normal";
  };

  /** Store preparation hints for a paired client's next GameStream launch. */
  void store_hestia_session_prepare(const std::string &client_uuid, hestia_session_prepare_t prepare);

  /** Consume unexpired preparation hints for a paired client's next launch. */
  std::optional<hestia_session_prepare_t> take_hestia_session_prepare(const std::string &client_uuid);

  /**
   * What the next launch of app `app_id` will apply for the settings a client
   * asks for, and who decides each one: {"virtual_display": {"requested",
   * "effective", "source"}, "scale_factor": {...}}. Sources: "client",
   * "app_forced", "app", "host_default", "headless", "isolated_session".
   * Null when no app has that id.
   */
  nlohmann::json describe_applied_settings(const std::string &app_id, bool virtual_display, int scale_factor);

  /** Remove any unconsumed preparation hints for a paired client. */
  void clear_hestia_session_prepare(const std::string &client_uuid);

  class SunshineHTTPS: public SimpleWeb::HTTPS {
  public:
    SunshineHTTPS(boost::asio::io_context &io_context, boost::asio::ssl::context &ctx):
        SimpleWeb::HTTPS(io_context, ctx) {
    }

    virtual ~SunshineHTTPS() {
      // Gracefully shutdown the TLS connection
      SimpleWeb::error_code ec;
      shutdown(ec);
    }
  };

  enum class PAIR_PHASE {
    NONE,  ///< Sunshine is not in a pairing phase
    GETSERVERCERT,  ///< Sunshine is in the get server certificate phase
    CLIENTCHALLENGE,  ///< Sunshine is in the client challenge phase
    SERVERCHALLENGERESP,  ///< Sunshine is in the server challenge response phase
    CLIENTPAIRINGSECRET  ///< Sunshine is in the client pairing secret phase
  };

  struct pair_session_t {
    struct {
      std::string uniqueID = {};
      std::string cert = {};
      std::string name = {};
    } client;

    std::unique_ptr<crypto::aes_t> cipher_key = {};
    std::vector<uint8_t> clienthash = {};

    std::string serversecret = {};
    std::string serverchallenge = {};

    struct {
      util::Either<
        std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response>,
        std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Response>>
        response;
      std::string salt = {};
    } async_insert_pin;

    /**
     * @brief used as a security measure to prevent out of order calls
     */
    PAIR_PHASE last_phase = PAIR_PHASE::NONE;

    /// Unguessable identifier the Web UI names when it submits this request's PIN.
    std::string request_id = {};
    /// Address the request came from, shown beside it so the user can tell requests apart.
    std::string address = {};
    /// When the request began waiting for its PIN.
    std::chrono::steady_clock::time_point pin_requested_at = {};
  };

  /**
   * @brief A pairing request waiting for a PIN, as the Web UI lists it.
   */
  struct pending_pair_t {
    std::string request_id;  ///< Identifier to submit the PIN for.
    std::string name;  ///< Device name the client reported (untrusted).
    std::string address;  ///< Address the request came from.
  };

  /**
   * @brief removes the temporary pairing session
   * @param sess
   */
  void remove_session(const pair_session_t &sess);

  /** Begin a fresh handshake, replacing a stale attempt for the same uniqueID. */
  pair_session_t &begin_pairing_session(pair_session_t session);

  /** Cancel only an incomplete handshake; never revoke an authorized client. */
  bool cancel_pending_pairing(const std::string &unique_id);


  /**
   * @brief Pair, phase 1
   *
   * Moonlight will send a salt and client certificate, we'll also need the user provided pin.
   *
   * PIN and SALT will be used to derive a shared AES key that needs to be stored
   * in order to be used to decrypt_symmetric in the next phases.
   *
   * At this stage we only have to send back our public certificate.
   */
  void getservercert(pair_session_t &sess, boost::property_tree::ptree &tree, const std::string &pin);

  /**
   * @brief Pair, phase 2
   *
   * Using the AES key that we generated in phase 1 we have to decrypt the client challenge,
   *
   * We generate a SHA256 hash with the following:
   *  - Decrypted challenge
   *  - Server certificate signature
   *  - Server secret: a randomly generated secret
   *
   * The hash + server_challenge will then be AES encrypted and sent as the `challengeresponse` in the returned XML
   */
  void clientchallenge(pair_session_t &sess, boost::property_tree::ptree &tree, const std::string &challenge);

  /**
   * @brief Pair, phase 3
   *
   * Moonlight will send back a `serverchallengeresp`: an AES encrypted client hash,
   * we have to send back the `pairingsecret`:
   * using our private key we have to sign the certificate_signature + server_secret (generated in phase 2)
   */
  void serverchallengeresp(pair_session_t &sess, boost::property_tree::ptree &tree, const std::string &encrypted_response);

  /**
   * @brief Pair, phase 4 (final)
   *
   * We now have to use everything we exchanged before in order to verify and finally pair the clients
   *
   * We'll check the client_hash obtained at phase 3, it should contain the following:
   *   - The original server_challenge
   *   - The signature of the X509 client_cert
   *   - The unencrypted client_pairing_secret
   * We'll check that SHA256(server_challenge + client_public_cert_signature + client_secret) == client_hash
   *
   * Then using the client certificate public key we should be able to verify that
   * the client secret has been signed by Moonlight
   */
  void clientpairingsecret(pair_session_t &sess, boost::property_tree::ptree &tree, const std::string &client_pairing_secret);

  /**
   * @brief The client whose pairing request is waiting for a PIN, if any.
   *
   * Empty whenever nothing is pending. The window is narrow on purpose: it
   * opens when a client's request parks itself waiting for four digits and
   * closes the moment any are submitted, so a caller polling this is asking
   * "does somebody need to type a PIN right now", not "has anyone ever tried
   * to pair".
   */
  std::optional<pending_pair_t> pending_pair_client();

  /**
   * @brief Every pairing request waiting for a PIN, oldest first is not guaranteed.
   */
  std::vector<pending_pair_t> pending_pair_requests();

  /**
   * @brief How long a request waiting for its PIN keeps other addresses from replacing or cancelling it.
   *
   * Long enough to read the PIN and type it in the Web UI; short enough that
   * a device that gave up does not keep every other one from pairing.
   */
  inline constexpr std::chrono::seconds pin_request_hold {120};

  /**
   * @brief Whether a request waiting for its PIN keeps a request from `address` away.
   * @param waiting_address The address the waiting request came from.
   * @param waiting_since When it began waiting.
   * @param address The address of the request that would replace or cancel it.
   * @param now The current time.
   * @return `true` while the waiting request is recent and from another address.
   */
  bool holds_pin_request(const std::string &waiting_address, std::chrono::steady_clock::time_point waiting_since, const std::string &address, std::chrono::steady_clock::time_point now);

  /**
   * @brief Whether a new pairing request must wait because another device is mid-request.
   *
   * Moonlight-based clients send the same uniqueid, so a second request with
   * it would replace the first. A request still waiting for its PIN is only
   * replaced from the address it came from (the same device retrying) for
   * pin_request_hold, so nobody else on the network can swap their request in
   * for one the user is about to approve. The unauthenticated /unpair obeys the
   * same rule, or anyone could cancel the request and then send theirs.
   * @param unique_id The new request's client ID.
   * @param address The new request's address.
   * @return `true` when the new request must be refused.
   */
  bool pairing_request_conflicts(const std::string &unique_id, const std::string &address);

  /**
   * @brief Submit the user's PIN to one waiting pairing request.
   * @param pin The user supplied pin.
   * @param name The user supplied name.
   * @param request_id The waiting request the PIN is for, from pending_pair_requests().
   * @return `true` when the PIN was handed to that request; whether it was
   *         right is settled by the client's challenge that follows.
   * @examples
   * bool pin_status = nvhttp::pin("1234", "laptop", request.request_id);
   * @examples_end
   */
  bool pin(std::string pin, std::string name, const std::string &request_id);

  std::string request_otp(const std::string& passphrase, const std::string& deviceName);

  /**
   * @brief Remove single client.
   * @param uuid The UUID of the client to remove.
   * @examples
   * nvhttp::unpair_client("4D7BB2DD-5704-A405-B41C-891A022932E1");
   * @examples_end
   */
  bool unpair_client(std::string_view uuid);

  /**
   * @brief Get all paired clients.
   * @return The list of all paired clients.
   * @examples
   * nlohmann::json clients = nvhttp::get_all_clients();
   * @examples_end
   */
  nlohmann::json get_all_clients();

  /**
   * @brief Remove all paired clients.
   * @examples
   * nvhttp::erase_all_clients();
   * @examples_end
   */
  void erase_all_clients();

  /**
   * @brief      Stops a session.
   *
   * @param      session   The session
   * @param[in]  graceful  Whether to stop gracefully
   */
  void stop_session(stream::session_t& session, bool graceful);

  /**
   * @brief      Finds and stop session.
   *
   * @param[in]  uuid      The uuid string
   * @param[in]  graceful  Whether to stop gracefully
   */
  bool find_and_stop_session(const std::string& uuid, bool graceful);

  /**
   * @brief      Update device info associated to the session
   *
   * @param      session  The session
   * @param[in]  name     New name
   * @param[in]  newPerm  New permission
   */
  void update_session_info(stream::session_t& session, const std::string& name, const crypto::PERM newPerm);

  /**
   * @brief      Finds and udpate session information.
   *
   * @param[in]  uuid     The uuid string
   * @param[in]  name     New name
   * @param[in]  newPerm  New permission
   */
  bool find_and_udpate_session_info(const std::string& uuid, const std::string& name, const crypto::PERM newPerm);

  /**
   * @brief      Update device info
   *
   * @param[in]  uuid       The uuid string
   * @param[in]  name       New name
   * @param[in]  do_cmds    The do commands
   * @param[in]  undo_cmds  The undo commands
   * @param[in]  newPerm    New permission
   * @param[in]  allow_direct_internet  Update WAN approval if supplied
   * @param[in]  enable_legacy_ordering  Enable legacy ordering
   * @param[in]  allow_client_commands  Allow client commands
   * @param[in]  always_use_virtual_display  Always use virtual display
   * 
   * @return     Whether the update is successful
   */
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
  );

  /**
   * @brief Image bytes and HTTP status for an `/appasset` response.
   */
  struct app_asset_t {
    SimpleWeb::StatusCode status;  ///< Status to send to the client.
    std::string image;  ///< PNG bytes when `status` is `success_ok`, otherwise empty.
  };

  /**
   * @brief Read an app image for `/appasset`.
   * @details The whole file is read before anything is sent, so the response
   * always carries a Content-Length that matches its body.
   * @param path Image path chosen by `proc::proc_t::get_app_image()`.
   * @return `success_ok` with the bytes, `client_error_not_found` if the file
   * is missing, or `server_error_internal_server_error` if it exists but
   * can't be read as a regular file.
   */
  app_asset_t read_app_asset(const std::string &path);
}  // namespace nvhttp
