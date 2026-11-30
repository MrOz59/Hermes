/**
 * @file tools/hermes-local-api.h
 * @brief How Hermes' own desktop programs reach the running Hermes.
 *
 * The Game Mode console and the tray are separate programs on purpose: the
 * host holds capabilities for capture, and a GUI toolkit loads code the user's
 * session chooses (plugins, GTK modules, themes). Both talk to Hermes the same
 * way, over the Web UI's HTTPS API on localhost, authenticated with the token
 * Hermes publishes in the user's runtime directory.
 */
#pragma once

// standard includes
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>

// lib includes
#include <curl/curl.h>
#include <nlohmann/json.hpp>

namespace hermes::local_api {

  constexpr int DEFAULT_BASE_PORT = 47989;
  constexpr int WEB_UI_PORT_OFFSET = 1;

  /**
   * @brief Where Hermes publishes the token a local process may authenticate with.
   *
   * The runtime directory is tmpfs and mode 0700, so the file is readable by
   * this user and gone at reboot. Its absence is the normal way to discover
   * that Hermes is not running, which is why a missing token is reported as
   * "not running" rather than as a permission problem.
   */
  inline std::optional<std::string> read_token() {
    const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime_dir || !*runtime_dir) {
      return std::nullopt;
    }
    std::ifstream in {std::string {runtime_dir} + "/hermes/local-api.token"};
    if (!in) {
      return std::nullopt;
    }
    std::string token;
    std::getline(in, token);
    if (token.empty()) {
      return std::nullopt;
    }
    return token;
  }

  /**
   * @brief The port the web UI is on, which is the configured port plus one.
   *
   * Read out of the config file rather than assumed, because somebody who moved
   * Hermes off 47989 to run two hosts on one machine would otherwise be handed
   * a program talking to the wrong one. A file that is missing or says nothing
   * about the port means the default is in force.
   */
  inline int web_ui_port() {
    std::string config_path;
    if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
      config_path = std::string {xdg} + "/hermes/hermes.conf";
    } else if (const char *home = std::getenv("HOME"); home && *home) {
      config_path = std::string {home} + "/.config/hermes/hermes.conf";
    } else {
      return DEFAULT_BASE_PORT + WEB_UI_PORT_OFFSET;
    }

    std::ifstream in {config_path};
    for (std::string line; std::getline(in, line);) {
      const auto equals = line.find('=');
      if (equals == std::string::npos) {
        continue;
      }
      auto trim = [](std::string value) {
        const auto first = value.find_first_not_of(" \t\r");
        const auto last = value.find_last_not_of(" \t\r");
        return first == std::string::npos ? std::string {} : value.substr(first, last - first + 1);
      };
      if (trim(line.substr(0, equals)) != "port") {
        continue;
      }
      try {
        return std::stoi(trim(line.substr(equals + 1))) + WEB_UI_PORT_OFFSET;
      } catch (const std::exception &) {
        break;
      }
    }
    return DEFAULT_BASE_PORT + WEB_UI_PORT_OFFSET;
  }

  inline size_t collect_body(char *data, size_t size, size_t count, void *userp) {
    static_cast<std::string *>(userp)->append(data, size * count);
    return size * count;
  }

  /**
   * @brief The outcome of one request to the local Hermes.
   */
  struct ApiResult {
    bool ok {false};
    long status {0};
    nlohmann::json body;
    std::string error;
  };

  /**
   * @brief One request to the local Hermes, authenticated with a token.
   *
   * The token is an argument, not a member: Hermes publishes a new one every
   * time it starts, so a token held for a program's whole life goes stale
   * the moment anybody restarts Hermes. Taking it per request lets the caller
   * re-read the file when it needs to.
   *
   * TLS verification is off because the only peer is this machine's own Hermes
   * behind a certificate it signed itself, and the token - not the certificate -
   * is what establishes who is asking. Anything positioned to intercept
   * loopback is already this user or root, and both can simply read the token
   * file. Verification here would buy nothing and would break every host that
   * has not been given a real certificate, which is all of them.
   */
  class Api {
  public:
    explicit Api(int port):
        base_ {"https://localhost:" + std::to_string(port)} {
    }

    ApiResult get(const std::string &path, const std::string &token) const {
      return request(path, std::nullopt, token);
    }

    ApiResult post(const std::string &path, const nlohmann::json &payload, const std::string &token) const {
      return request(path, payload.dump(), token);
    }

  private:
    ApiResult request(const std::string &path, const std::optional<std::string> &payload, const std::string &token) const {
      ApiResult result;

      CURL *curl = curl_easy_init();
      if (!curl) {
        result.error = "Could not initialise HTTP client";
        return result;
      }

      std::string response;
      const std::string url = base_ + path;
      const std::string authorization = "Authorization: Bearer " + token;

      curl_slist *headers = nullptr;
      headers = curl_slist_append(headers, authorization.c_str());
      if (payload) {
        headers = curl_slist_append(headers, "Content-Type: application/json");
      }

      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_body);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 4000L);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      if (payload) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload->size()));
      }

      const CURLcode code = curl_easy_perform(curl);
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.status);
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);

      if (code != CURLE_OK) {
        result.error = curl_easy_strerror(code);
        return result;
      }

      result.body = nlohmann::json::parse(response, nullptr, false);
      if (result.body.is_discarded()) {
        result.body = nlohmann::json::object();
      }
      result.ok = result.status >= 200 && result.status < 300;
      if (!result.ok && result.error.empty()) {
        result.error = "Hermes answered " + std::to_string(result.status);
      }
      return result;
    }

    std::string base_;
  };

  /**
   * @brief Send a request, and once more with the token as it is now if Hermes restarted in between.
   *
   * The token is read just before the request; Hermes coming up again between
   * that read and the request answers 401, and one retry covers it.
   */
  template<typename Send>
  ApiResult with_fresh_token(Send send) {
    ApiResult result = send(read_token().value_or(std::string {}));
    if (result.status == 401) {
      if (const auto fresh = read_token()) {
        result = send(*fresh);
      }
    }
    return result;
  }

}  // namespace hermes::local_api
