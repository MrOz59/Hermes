/**
 * @file src/httpcommon.cpp
 * @brief Definitions for common HTTP.
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <utility>

// lib includes
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <curl/curl.h>
#include <Simple-Web-Server/server_http.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include "config.h"
#include "crypto.h"
#include "file_handler.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "utility.h"

namespace http {
  using namespace std::literals;
  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  int reload_user_creds(const std::string &file);
  bool user_creds_exist(const std::string &file);

  std::string unique_id;
  uuid_util::uuid_t uuid;
  net::net_e origin_web_ui_allowed;

  int init() {
    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];
    origin_web_ui_allowed = net::from_enum_string(config::nvhttp.origin_web_ui_allowed);

    if (clean_slate) {
      uuid = uuid_util::uuid_t::generate();
      unique_id = uuid.string();
      auto dir = std::filesystem::temp_directory_path() / "Sunshine"sv;
      config::nvhttp.cert = (dir / ("cert-"s + unique_id)).string();
      config::nvhttp.pkey = (dir / ("pkey-"s + unique_id)).string();
    }

    if ((!fs::exists(config::nvhttp.pkey) || !fs::exists(config::nvhttp.cert)) &&
        create_creds(config::nvhttp.pkey, config::nvhttp.cert)) {
      return -1;
    }
    if (!user_creds_exist(config::sunshine.credentials_file)) {
      BOOST_LOG(info) << "Open the Web UI to set your new username and password and getting started";
    } else if (reload_user_creds(config::sunshine.credentials_file)) {
      return -1;
    }
    return 0;
  }

  int save_user_creds(const std::string &file, const std::string &username, const std::string &password, bool run_our_mouth) {
    nlohmann::json outputTree;

    if (fs::exists(file)) {
      try {
        std::ifstream in(file);
        in >> outputTree;
      } catch (std::exception &e) {
        // Setting credentials is the way out of a broken state file, so it must
        // not be blocked by the state file being broken — that locks the user
        // out of the exact recovery path they were told to use. Move the
        // unreadable file aside and start from an empty tree. Paired clients
        // live in this file too, so it is preserved rather than overwritten:
        // that copy is the only chance of getting them back.
        std::error_code ec;
        const std::string salvaged = file + ".unreadable";
        fs::rename(file, salvaged, ec);
        BOOST_LOG(error) << "Couldn't read the state file: "sv << e.what();
        if (ec) {
          BOOST_LOG(error) << "Couldn't move it aside either ("sv << ec.message()
                           << "); the new credentials will overwrite it."sv;
        } else {
          BOOST_LOG(warning) << "Moved it to "sv << salvaged
                             << " and started a fresh one. Paired clients are in that copy."sv;
        }
        outputTree = nlohmann::json::object();
      }
    }

    auto salt = crypto::rand_alphabet(16);
    outputTree["username"] = username;
    outputTree["salt"] = salt;
    outputTree["password"] = util::hex(crypto::hash(password + salt)).to_string();
    try {
      std::ofstream out(file);
      out << outputTree.dump(4);  // Pretty-print with an indent of 4 spaces.
    } catch (std::exception &e) {
      BOOST_LOG(error) << "error writing to the credentials file, perhaps try this again as an administrator? Details: "sv << e.what();
      return -1;
    }

    BOOST_LOG(info) << "New credentials have been created"sv;
    return 0;
  }

  bool user_creds_exist(const std::string &file) {
    if (!fs::exists(file)) {
      return false;
    }

    pt::ptree inputTree;
    try {
      pt::read_json(file, inputTree);
      return inputTree.find("username") != inputTree.not_found() &&
             inputTree.find("password") != inputTree.not_found() &&
             inputTree.find("salt") != inputTree.not_found();
    } catch (std::exception &e) {
      BOOST_LOG(error) << "validating user credentials: "sv << e.what();
    }

    return false;
  }

  int reload_user_creds(const std::string &file) {
    pt::ptree inputTree;
    try {
      pt::read_json(file, inputTree);
      config::sunshine.username = inputTree.get<std::string>("username");
      config::sunshine.password = inputTree.get<std::string>("password");
      config::sunshine.salt = inputTree.get<std::string>("salt");
    } catch (std::exception &e) {
      BOOST_LOG(error) << "loading user credentials: "sv << e.what();
      return -1;
    }
    return 0;
  }

  int create_creds(const std::string &pkey, const std::string &cert) {
    fs::path pkey_path = pkey;
    fs::path cert_path = cert;

    auto creds = crypto::gen_creds("Sunshine Gamestream Host"sv, 2048);

    auto pkey_dir = pkey_path;
    auto cert_dir = cert_path;
    pkey_dir.remove_filename();
    cert_dir.remove_filename();

    std::error_code err_code {};
    fs::create_directories(pkey_dir, err_code);
    if (err_code) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << pkey_dir << "] :"sv << err_code.message();
      return -1;
    }

    fs::create_directories(cert_dir, err_code);
    if (err_code) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << cert_dir << "] :"sv << err_code.message();
      return -1;
    }

    if (file_handler::write_file(pkey.c_str(), creds.pkey)) {
      BOOST_LOG(error) << "Couldn't open ["sv << config::nvhttp.pkey << ']';
      return -1;
    }

    if (file_handler::write_file(cert.c_str(), creds.x509)) {
      BOOST_LOG(error) << "Couldn't open ["sv << config::nvhttp.cert << ']';
      return -1;
    }

    fs::permissions(pkey_path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, err_code);

    if (err_code) {
      BOOST_LOG(error) << "Couldn't change permissions of ["sv << config::nvhttp.pkey << "] :"sv << err_code.message();
      return -1;
    }

    fs::permissions(cert_path, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read | fs::perms::owner_write, fs::perm_options::replace, err_code);

    if (err_code) {
      BOOST_LOG(error) << "Couldn't change permissions of ["sv << config::nvhttp.cert << "] :"sv << err_code.message();
      return -1;
    }

    return 0;
  }

  bool download_file(const std::string &url, const std::string &file, long ssl_version) {
    // sonar complains about weak ssl and tls versions; however sonar cannot detect the fix
    util::safe_ptr<CURL, curl_easy_cleanup> curl {curl_easy_init()};  // NOSONAR
    if (!curl) {
      BOOST_LOG(error) << "Couldn't create CURL instance";
      return false;
    }

    const fs::path destination {file};
    const auto directory = destination.parent_path();
    std::error_code ec;
    if (!directory.empty()) {
      fs::create_directories(directory, ec);
    }
    if (ec) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << directory << "]: "sv << ec.message();
      return false;
    }

    // Create a separate file on the destination filesystem for each download.
    const auto temporary = directory / (".hermes-download-"s + uuid_util::uuid_t::generate().string());
    util::safe_ptr_v2<std::FILE, int, std::fclose> output {std::fopen(temporary.string().c_str(), "wbx")};
    if (!output) {
      BOOST_LOG(error) << "Couldn't open temporary download for ["sv << file << ']';
      return false;
    }
    auto cleanup = util::fail_guard([&]() {
      output.reset();
      std::error_code ignored;
      fs::remove(temporary, ignored);
    });

    const curl_write_callback write_body = [](char *data, std::size_t size, std::size_t count, void *stream) {
      return std::fwrite(data, 1, size * count, static_cast<std::FILE *>(stream));
    };
    curl_easy_setopt(curl.get(), CURLOPT_SSLVERSION, ssl_version);  // NOSONAR
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_body);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, output.get());
    curl_easy_setopt(curl.get(), CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    // The cover endpoint checks the requested host before calling this helper.
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);

    const auto result = curl_easy_perform(curl.get());
    long status = 0;
    curl_off_t bytes = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(curl.get(), CURLINFO_SIZE_DOWNLOAD_T, &bytes);
    if (result != CURLE_OK || status != 200 || bytes <= 0) {
      BOOST_LOG(error) << "Couldn't download ["sv << url << "]: HTTP "sv << status << ", "sv << bytes
                       << " bytes, curl: "sv << curl_easy_strerror(result);
      return false;
    }

    if (std::fclose(output.release()) != 0) {
      BOOST_LOG(error) << "Couldn't finish writing the download for ["sv << file << ']';
      return false;
    }

    fs::rename(temporary, destination, ec);
    if (ec) {
      BOOST_LOG(error) << "Couldn't replace ["sv << file << "]: "sv << ec.message();
      return false;
    }
    cleanup.disable();
    return true;
  }

  std::string url_escape(const std::string &url) {
    char *string = curl_easy_escape(nullptr, url.c_str(), static_cast<int>(url.length()));
    std::string result(string);
    curl_free(string);
    return result;
  }

  std::string url_get_host(const std::string &url) {
    CURLU *curlu = curl_url();
    curl_url_set(curlu, CURLUPART_URL, url.c_str(), static_cast<unsigned int>(url.length()));
    char *host;
    if (curl_url_get(curlu, CURLUPART_HOST, &host, 0) != CURLUE_OK) {
      curl_url_cleanup(curlu);
      return "";
    }
    std::string result(host);
    curl_free(host);
    curl_url_cleanup(curlu);
    return result;
  }
}  // namespace http
