/**
 * @file src/config.cpp
 * @brief Definitions for the configuration of Sunshine.
 */
// standard includes
#include <algorithm>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <functional>
#include <iostream>
#include <thread>
#include <unordered_map>
#include <utility>

// lib includes
#include <boost/asio.hpp>
#include <boost/filesystem.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

// local includes
#include "config.h"
#include "entry_handler.h"
#include "file_handler.h"
#include "logging.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "rtsp.h"
#include "video.h"

#ifdef __linux__
  #include <unistd.h>

  #include "platform/linux/misc.h"
  #include "platform/linux/virtual_display.h"
#endif
#include "utility.h"


// For NVENC legacy constants
#include <ffnvcodec/nvEncodeAPI.h>

namespace fs = std::filesystem;
using namespace std::literals;

#define CA_DIR "credentials"
#define PRIVATE_KEY_FILE CA_DIR "/cakey.pem"
#define CERTIFICATE_FILE CA_DIR "/cacert.pem"

#define APPS_JSON_PATH platf::appdata().string() + "/apps.json"

namespace config {

  namespace nv {

    nvenc::nvenc_two_pass twopass_from_view(const ::std::string_view &preset) {
      if (preset == "disabled") {
        return nvenc::nvenc_two_pass::disabled;
      }
      if (preset == "quarter_res") {
        return nvenc::nvenc_two_pass::quarter_resolution;
      }
      if (preset == "full_res") {
        return nvenc::nvenc_two_pass::full_resolution;
      }
      BOOST_LOG(warning) << "config: unknown nvenc_twopass value: " << preset;
      return nvenc::nvenc_two_pass::quarter_resolution;
    }

  }  // namespace nv

  namespace sw {
    int svtav1_preset_from_view(const ::std::string_view &preset) {
#define _CONVERT_(x, y) \
  if (preset == #x##sv) \
  return y
      _CONVERT_(veryslow, 1);
      _CONVERT_(slower, 2);
      _CONVERT_(slow, 4);
      _CONVERT_(medium, 5);
      _CONVERT_(fast, 7);
      _CONVERT_(faster, 9);
      _CONVERT_(veryfast, 10);
      _CONVERT_(superfast, 11);
      _CONVERT_(ultrafast, 12);
#undef _CONVERT_
      return 11;  // Default to superfast
    }
  }  // namespace sw

  namespace dd {
    video_t::dd_t::config_option_e config_option_from_view(const ::std::string_view value) {
#define _CONVERT_(x) \
  if (value == #x##sv) \
  return video_t::dd_t::config_option_e::x
      _CONVERT_(disabled);
      _CONVERT_(verify_only);
      _CONVERT_(ensure_active);
      _CONVERT_(ensure_primary);
      _CONVERT_(ensure_only_display);
#undef _CONVERT_
      return video_t::dd_t::config_option_e::disabled;  // Default to this if value is invalid
    }

    video_t::dd_t::resolution_option_e resolution_option_from_view(const ::std::string_view value) {
#define _CONVERT_2_ARG_(str, val) \
  if (value == #str##sv) \
  return video_t::dd_t::resolution_option_e::val
#define _CONVERT_(x) _CONVERT_2_ARG_(x, x)
      _CONVERT_(disabled);
      _CONVERT_2_ARG_(auto, automatic);
      _CONVERT_(manual);
#undef _CONVERT_
#undef _CONVERT_2_ARG_
      return video_t::dd_t::resolution_option_e::disabled;  // Default to this if value is invalid
    }

    video_t::dd_t::refresh_rate_option_e refresh_rate_option_from_view(const ::std::string_view value) {
#define _CONVERT_2_ARG_(str, val) \
  if (value == #str##sv) \
  return video_t::dd_t::refresh_rate_option_e::val
#define _CONVERT_(x) _CONVERT_2_ARG_(x, x)
      _CONVERT_(disabled);
      _CONVERT_2_ARG_(auto, automatic);
      _CONVERT_(manual);
#undef _CONVERT_
#undef _CONVERT_2_ARG_
      return video_t::dd_t::refresh_rate_option_e::disabled;  // Default to this if value is invalid
    }

    video_t::dd_t::hdr_option_e hdr_option_from_view(const ::std::string_view value) {
#define _CONVERT_2_ARG_(str, val) \
  if (value == #str##sv) \
  return video_t::dd_t::hdr_option_e::val
#define _CONVERT_(x) _CONVERT_2_ARG_(x, x)
      _CONVERT_(disabled);
      _CONVERT_2_ARG_(auto, automatic);
#undef _CONVERT_
#undef _CONVERT_2_ARG_
      return video_t::dd_t::hdr_option_e::disabled;  // Default to this if value is invalid
    }

    video_t::dd_t::mode_remapping_t mode_remapping_from_view(const ::std::string_view value) {
      const auto parse_entry_list {[](const auto &entry_list, auto &output_field) {
        for (auto &[_, entry] : entry_list) {
          auto requested_resolution = entry.template get_optional<std::string>("requested_resolution"s);
          auto requested_fps = entry.template get_optional<std::string>("requested_fps"s);
          auto final_resolution = entry.template get_optional<std::string>("final_resolution"s);
          auto final_refresh_rate = entry.template get_optional<std::string>("final_refresh_rate"s);

          output_field.push_back(video_t::dd_t::mode_remapping_entry_t {requested_resolution.value_or(""), requested_fps.value_or(""), final_resolution.value_or(""), final_refresh_rate.value_or("")});
        }
      }};

      // We need to add a wrapping object to make it valid JSON, otherwise ptree cannot parse it.
      std::stringstream json_stream;
      json_stream << "{\"dd_mode_remapping\":" << value << "}";

      boost::property_tree::ptree json_tree;
      boost::property_tree::read_json(json_stream, json_tree);

      video_t::dd_t::mode_remapping_t output;
      parse_entry_list(json_tree.get_child("dd_mode_remapping.mixed"), output.mixed);
      parse_entry_list(json_tree.get_child("dd_mode_remapping.resolution_only"), output.resolution_only);
      parse_entry_list(json_tree.get_child("dd_mode_remapping.refresh_rate_only"), output.refresh_rate_only);

      return output;
    }
  }  // namespace dd

  video_t video {
    false, // headless_mode
    true, // limit_framerate
    false, // double_refreshrate

    28,  // qp

    0,  // hevc_mode
    0,  // av1_mode
    false,  // hevc_dolby_vision
    false,  // hevc_hdr10plus

    2,  // min_threads
    100,  // default_scale_factor
    {
      "superfast"s,  // preset
      "zerolatency"s,  // tune
      11,  // superfast
    },  // software

    {},  // nv
    {},  // nv_legacy

    {
      false,  // strict_rc_buffer
      -1,  // quality
      true,  // intra_refresh
    },  // vaapi

    {},  // capture
    {},  // encoder
    {},  // adapter_name
    {},  // output_name
    "evdi"s,  // virtual_display_backend
    false,  // hermes_kms_multi_output
    false,  // hermes_kms_isolated_sessions
    "auto"s,  // gamescope_backend
    "plasma"s,  // hermes_kms_session_compositor
    false,  // hermes_kms_detached_drm
    "/usr/lib/hermes-kms/libhermes-kms-gpu-pair.so"s,  // hermes_kms_detached_drm_preload
    "/usr/lib/hermes-kms/hermes-kms-kwin"s,  // hermes_kms_detached_drm_launcher
    false,  // hermes_kms_plasma_gpu_pairing
    "gamescope"s,  // isolation_method

    {
      video_t::dd_t::config_option_e::disabled,  // configuration_option
      video_t::dd_t::resolution_option_e::automatic,  // resolution_option
      {},  // manual_resolution
      video_t::dd_t::refresh_rate_option_e::automatic,  // refresh_rate_option
      {},  // manual_refresh_rate
      video_t::dd_t::hdr_option_e::automatic,  // hdr_option
      3s,  // config_revert_delay
      {},  // config_revert_on_disconnect
      {},  // mode_remapping
      {}  // wa
    },  // display_device

    0,  // max_bitrate
    0,  // minimum_fps_target (0 = framerate)

    "1920x1080x60",  // fallback_mode
    false, // isolated Display
    false, // ignore_encoder_probe_failure
    false, // pyrowave (experimental, opt-in)
  };

  audio_t audio {
    {},  // audio_sink
    true,  // stream audio
    false,  // stream_mic
    true, // keep_sink_default
    true, // auto_capture
  };

  stream_t stream {
    10s,  // ping_timeout

    APPS_JSON_PATH,

    20,  // fecPercentage

    true,  // adaptive_fec
    50,  // adaptive_fec_max_percentage

    ENCRYPTION_MODE_NEVER,  // lan_encryption_mode
    ENCRYPTION_MODE_OPPORTUNISTIC,  // wan_encryption_mode
  };

  nvhttp_t nvhttp {
    "lan",  // origin web manager

    PRIVATE_KEY_FILE,
    CERTIFICATE_FILE,

    platf::get_host_name(),  // sunshine_name,
    "hermes_state.json"s,  // file_state
    {},  // external_ip
  };

  input_t input {
    {
      {0x10, 0xA0},
      {0x11, 0xA2},
      {0x12, 0xA4},
    },
    -1ms,  // back_button_timeout
    500ms,  // key_repeat_delay
    std::chrono::duration<double> {1 / 24.9},  // key_repeat_period

    {
      platf::supported_gamepads(nullptr).front().name.data(),
      platf::supported_gamepads(nullptr).front().name.size(),
    },  // Default gamepad
    "auto"s,  // Linux: preserve evdev rumble for Xbox; native HID for PlayStation/Switch
    true,  // Back as PlayStation touchpad click (DS4/DS5)
    true,  // client gamepads with motion events are emulated as DS4
    true,  // client gamepads with touchpads are emulated as DS4
    true,  // virtualhid_randomize_mac

    true,  // keyboard enabled
    true,  // mouse enabled
    true,  // controller enabled
    true,  // high resolution scrolling
    true,  // native pen/touch support
    true,  // isolated_ignore_mouse_wiggle
    false,  // isolated_hide_hid_gamepads
    true,  // virtualhid_stable_mac
    false, // enable input only mode
    true, // forward_rumble
  };

  sunshine_t sunshine {
    false, // hide_tray_controls
    true, // enable_pairing
    true, // enable_discovery
    false, // envvar_compatibility_mode
    false, // appliance_mode (dormant; parsed but no runtime effect yet)
    "en",  // locale
    2,  // min_log_level
    0,  // flags
    {},  // User file
    {},  // Username
    {},  // Password
    {},  // Password Salt
    platf::appdata().string() + "/hermes.conf",  // config file
    {},  // cmd args
    47989,  // Base port number
    // Default to dual-stack. On modern distros `localhost` often resolves to
    // ::1 (IPv6) first, so an IPv4-only bind makes the web UI fail
    // intermittently with "Failed to fetch" (the browser tries ::1, which
    // nothing is listening on, before falling back to 127.0.0.1). "both" binds
    // "::" dual-stack so localhost works regardless of how it resolves.
    "both",  // Address family
    platf::appdata().string() + "/hermes.log",  // log file
    false,  // notify_pre_releases
    true,  // announcements
    false,  // legacy_ordering
    true,  // system_tray
    false,  // keep_running
    {},  // prep commands
    {},  // state commands
    {},  // server commands
    false,  // inhibit screen locking while a client is connected
    false,  // inhibit system sleep and idle actions while a client is connected
    false,  // inhibit system shutdown while a client is connected
  };

  bool endline(char ch) {
    return ch == '\r' || ch == '\n';
  }

  bool space_tab(char ch) {
    return ch == ' ' || ch == '\t';
  }

  bool whitespace(char ch) {
    return space_tab(ch) || endline(ch);
  }

  std::string to_string(const char *begin, const char *end) {
    std::string result;

    KITTY_WHILE_LOOP(auto pos = begin, pos != end, {
      auto comment = std::find(pos, end, '#');
      auto endl = std::find_if(comment, end, endline);

      result.append(pos, comment);

      pos = endl;
    })

    return result;
  }

  template<class It>
  It skip_list(It skipper, It end) {
    int stack = 1;
    while (skipper != end && stack) {
      if (*skipper == '[') {
        ++stack;
      }
      if (*skipper == ']') {
        --stack;
      }

      ++skipper;
    }

    return skipper;
  }

  std::pair<
    ::std::string_view::const_iterator,
    ::std::optional<std::pair<std::string, std::string>>>
    parse_option(::std::string_view::const_iterator begin, ::std::string_view::const_iterator end) {
    begin = std::find_if_not(begin, end, whitespace);
    auto endl = std::find_if(begin, end, endline);
    auto endc = std::find(begin, endl, '#');
    endc = std::find_if(std::make_reverse_iterator(endc), std::make_reverse_iterator(begin), std::not_fn(whitespace)).base();

    auto eq = std::find(begin, endc, '=');
    if (eq == endc || eq == begin) {
      return std::make_pair(endl, std::nullopt);
    }

    auto end_name = std::find_if_not(std::make_reverse_iterator(eq), std::make_reverse_iterator(begin), space_tab).base();
    auto begin_val = std::find_if_not(eq + 1, endc, space_tab);

    if (begin_val == endl) {
      return std::make_pair(endl, std::nullopt);
    }

    // Lists might contain newlines
    if (*begin_val == '[') {
      endl = skip_list(begin_val + 1, end);

      // Check if we reached the end of the file without finding a closing bracket
      // We know we have a valid closing bracket if:
      // 1. We didn't reach the end, or
      // 2. We reached the end but the last character was the matching closing bracket
      if (endl == end && end == begin_val + 1) {
        BOOST_LOG(warning) << "config: Missing ']' in config option: " << to_string(begin, end_name);
        return std::make_pair(endl, std::nullopt);
      }
    }

    return std::make_pair(
      endl,
      std::make_pair(to_string(begin, end_name), to_string(begin_val, endl))
    );
  }

  const std::set<std::string> &server_computed_keys() {
    static const std::set<std::string> keys {
      "clipboardInfo",
      "evdiDiagnostic",
      "evdiInfo",
      "evdiSetupRequired",
      "hermesKmsDiagnostic",
      "hermesKmsInfo",
      "platform",
      "powerInhibitors",
      "preloginInfo",
      "status",
      "streamPorts",
      "vdisplayStatus",
      "version",
      "version_commit",
    };
    return keys;
  }

  static void normalize_input_config_alias(std::unordered_map<std::string, std::string> &vars) {
    for (const auto alias : {"ds5_virtualhid_randomize_mac", "ds5_inputtino_randomize_mac"}) {
      auto legacy = vars.extract(alias);
      if (!legacy.empty()) {
        legacy.key() = "virtualhid_randomize_mac";
        // Canonical wins; otherwise prefer the newer alias over Inputtino.
        vars.insert(std::move(legacy));
      }
    }
  }

  std::unordered_map<std::string, std::string> parse_config(const ::std::string_view &file_content) {
    std::unordered_map<std::string, std::string> vars;

    auto pos = std::begin(file_content);
    auto end = std::end(file_content);

    while (pos < end) {
      // auto newline = std::find_if(pos, end, [](auto ch) { return ch == '\n' || ch == '\r'; });
      TUPLE_2D(endl, var, parse_option(pos, end));

      pos = endl;
      if (pos != end) {
        pos += (*pos == '\r') ? 2 : 1;
      }

      if (!var) {
        continue;
      }

      vars.emplace(std::move(*var));
    }

    // Canonicalize here as well as at apply time so the configuration UI sees
    // an older saved value instead of silently showing the new key's default.
    normalize_input_config_alias(vars);
    return vars;
  }

  void string_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input) {
    auto it = vars.find(name);
    if (it == std::end(vars)) {
      return;
    }

    input = std::move(it->second);

    vars.erase(it);
  }

  template<typename T, typename F>
  void generic_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, T &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  void string_restricted_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input, const std::vector<::std::string_view> &allowed_vals) {
    std::string temp;
    string_f(vars, name, temp);

    for (auto &allowed_val : allowed_vals) {
      if (temp == allowed_val) {
        input = std::move(temp);
        return;
      }
    }

    // A value that is set but not recognized used to be dropped without a word.
    // The config file then said one thing and every consumer downstream behaved
    // according to another, with nothing anywhere to connect the two - a typo,
    // or a value written by a different version of Hermes, was indistinguishable
    // from never having set the key at all.
    if (!temp.empty()) {
      std::string allowed;
      for (const auto &allowed_val : allowed_vals) {
        if (!allowed.empty()) {
          allowed += ", ";
        }
        allowed += allowed_val;
      }
      BOOST_LOG(warning) << name << " = " << temp << " is not a recognized value; keeping "
                         << (input.empty() ? std::string {"the default"} : input)
                         << " instead. Valid values: " << allowed << '.';
    }
  }

  void path_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, fs::path &input) {
    // appdata needs to be retrieved once only
    static auto appdata = platf::appdata();

    std::string temp;
    string_f(vars, name, temp);

    if (!temp.empty()) {
      input = temp;
    }

    if (input.is_relative()) {
      input = appdata / input;
    }

    auto dir = input;
    dir.remove_filename();

    // Ensure the directories exists
    if (!fs::exists(dir)) {
      fs::create_directories(dir);
    }
  }

  void path_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input) {
    fs::path temp = input;

    path_f(vars, name, temp);

    input = temp.string();
  }

  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input) {
    auto it = vars.find(name);

    if (it == std::end(vars)) {
      return;
    }

    ::std::string_view val = it->second;

    // If value is something like: "756" instead of 756
    if (val.size() >= 2 && val[0] == '"') {
      val = val.substr(1, val.size() - 2);
    }

    // If that integer is in hexadecimal
    if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
      input = util::from_hex<int>(val.substr(2));
    } else {
      input = util::from_view(val);
    }

    vars.erase(it);
  }

  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, ::std::optional<int> &input) {
    auto it = vars.find(name);

    if (it == std::end(vars)) {
      return;
    }

    ::std::string_view val = it->second;

    // If value is something like: "756" instead of 756
    if (val.size() >= 2 && val[0] == '"') {
      val = val.substr(1, val.size() - 2);
    }

    // If that integer is in hexadecimal
    if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
      input = util::from_hex<int>(val.substr(2));
    } else {
      input = util::from_view(val);
    }

    vars.erase(it);
  }

  template<class F>
  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  template<class F>
  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, ::std::optional<int> &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  void int_between_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input, const std::pair<int, int> &range) {
    int temp = input;

    int_f(vars, name, temp);

    TUPLE_2D_REF(lower, upper, range);
    if (temp >= lower && temp <= upper) {
      input = temp;
    }
  }

  bool to_bool(std::string &boolean) {
    std::for_each(std::begin(boolean), std::end(boolean), [](char ch) {
      return (char) std::tolower(ch);
    });

    return boolean == "true"sv ||
           boolean == "yes"sv ||
           boolean == "enable"sv ||
           boolean == "enabled"sv ||
           boolean == "on"sv ||
           (std::find(std::begin(boolean), std::end(boolean), '1') != std::end(boolean));
  }

  void bool_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, bool &input) {
    std::string tmp;
    string_f(vars, name, tmp);

    if (tmp.empty()) {
      return;
    }

    input = to_bool(tmp);
  }

  void double_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, double &input) {
    std::string tmp;
    string_f(vars, name, tmp);

    if (tmp.empty()) {
      return;
    }

    char *c_str_p;
    auto val = std::strtod(tmp.c_str(), &c_str_p);

    if (c_str_p == tmp.c_str()) {
      return;
    }

    input = val;
  }

  void double_between_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, double &input, const std::pair<double, double> &range) {
    double temp = input;

    double_f(vars, name, temp);

    TUPLE_2D_REF(lower, upper, range);
    if (temp >= lower && temp <= upper) {
      input = temp;
    }
  }

  void list_string_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<std::string> &input) {
    std::string string;
    string_f(vars, name, string);

    if (string.empty()) {
      return;
    }

    input.clear();

    auto begin = std::cbegin(string);
    if (*begin == '[') {
      ++begin;
    }

    begin = std::find_if_not(begin, std::cend(string), whitespace);
    if (begin == std::cend(string)) {
      return;
    }

    auto pos = begin;
    while (pos < std::cend(string)) {
      if (*pos == '[') {
        pos = skip_list(pos + 1, std::cend(string)) + 1;
      } else if (*pos == ']') {
        break;
      } else if (*pos == ',') {
        input.emplace_back(begin, pos);
        pos = begin = std::find_if_not(pos + 1, std::cend(string), whitespace);
      } else {
        ++pos;
      }
    }

    if (pos != begin) {
      input.emplace_back(begin, pos);
    }
  }

  void list_prep_cmd_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<prep_cmd_t> &input) {
    std::string string;
    string_f(vars, name, string);

    std::stringstream jsonStream;

    // check if string is empty, i.e. when the value doesn't exist in the config file
    if (string.empty()) {
      return;
    }

    // We need to add a wrapping object to make it valid JSON, otherwise ptree cannot parse it.
    jsonStream << "{\"prep_cmd\":" << string << "}";

    boost::property_tree::ptree jsonTree;
    boost::property_tree::read_json(jsonStream, jsonTree);

    for (auto &[_, prep_cmd] : jsonTree.get_child("prep_cmd"s)) {
      auto do_cmd = prep_cmd.get_optional<std::string>("do"s);
      auto undo_cmd = prep_cmd.get_optional<std::string>("undo"s);
      auto elevated = prep_cmd.get_optional<bool>("elevated"s);

      input.emplace_back(do_cmd.value_or(""), undo_cmd.value_or(""), elevated.value_or(false));
    }
  }

  void list_server_cmd_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<server_cmd_t> &input) {
    std::string string;
    string_f(vars, name, string);

    std::stringstream jsonStream;

    // check if string is empty, i.e. when the value doesn't exist in the config file
    if (string.empty()) {
      return;
    }

    // We need to add a wrapping object to make it valid JSON, otherwise ptree cannot parse it.
    jsonStream << "{\"server_cmd\":" << string << "}";

    boost::property_tree::ptree jsonTree;
    boost::property_tree::read_json(jsonStream, jsonTree);

    for (auto &[_, prep_cmd] : jsonTree.get_child("server_cmd"s)) {
      auto cmd_name = prep_cmd.get_optional<std::string>("name"s);
      auto cmd_val = prep_cmd.get_optional<std::string>("cmd"s);
      auto elevated = prep_cmd.get_optional<bool>("elevated"s);

      input.emplace_back(cmd_name.value_or(""), cmd_val.value_or(""), elevated.value_or(false));
    }
  }

  void list_int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<int> &input) {
    std::vector<std::string> list;
    list_string_f(vars, name, list);

    // check if list is empty, i.e. when the value doesn't exist in the config file
    if (list.empty()) {
      return;
    }

    // The framerate list must be cleared before adding values from the file configuration.
    // If the list is not cleared, then the specified parameters do not affect the behavior of the sunshine server.
    // That is, if you set only 30 fps in the configuration file, it will not work because by default, during initialization the list includes 10, 30, 60, 90 and 120 fps.
    input.clear();
    for (auto &el : list) {
      ::std::string_view val = el;

      // If value is something like: "756" instead of 756
      if (val.size() >= 2 && val[0] == '"') {
        val = val.substr(1, val.size() - 2);
      }

      int tmp;

      // If the integer is a hexadecimal
      if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
        tmp = util::from_hex<int>(val.substr(2));
      } else {
        tmp = util::from_view(val);
      }
      input.emplace_back(tmp);
    }
  }

  void map_int_int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::unordered_map<int, int> &input) {
    std::vector<int> list;
    list_int_f(vars, name, list);

    // The list needs to be a multiple of 2
    if (list.size() % 2) {
      BOOST_LOG(warning) << "config: expected "sv << name << " to have a multiple of two elements --> not "sv << list.size();
      return;
    }

    int x = 0;
    while (x < list.size()) {
      auto key = list[x++];
      auto val = list[x++];

      input.emplace(key, val);
    }
  }

  int apply_flags(const char *line) {
    int ret = 0;
    while (*line != '\0') {
      switch (*line) {
        case '0':
          config::sunshine.flags[config::flag::PIN_STDIN].flip();
          break;
        case '1':
          config::sunshine.flags[config::flag::FRESH_STATE].flip();
          break;
        case '2':
          config::sunshine.flags[config::flag::FORCE_VIDEO_HEADER_REPLACE].flip();
          break;
        case 'p':
          config::sunshine.flags[config::flag::UPNP].flip();
          break;
        default:
          BOOST_LOG(warning) << "config: Unrecognized flag: ["sv << *line << ']' << std::endl;
          ret = -1;
      }

      ++line;
    }

    return ret;
  }

  std::vector<::std::string_view> &get_supported_gamepad_options() {
    const auto options = platf::supported_gamepads(nullptr);
    static std::vector<::std::string_view> opts {};
    opts.reserve(options.size());
    for (auto &opt : options) {
      opts.emplace_back(opt.name);
    }
    return opts;
  }

  void apply_config(std::unordered_map<std::string, std::string> &&vars) {
    normalize_input_config_alias(vars);
    if (!fs::exists(stream.file_apps.c_str())) {
      fs::copy_file(HERMES_ASSETS_DIR "/apps.json", stream.file_apps);
    }

    for (auto &[name, val] : vars) {
      BOOST_LOG(info) << "config: ["sv << name << "] -- ["sv << val << ']';
      modified_config_settings[name] = val;
    }

    bool_f(vars, "headless_mode", video.headless_mode);
    bool_f(vars, "limit_framerate", video.limit_framerate);
    bool_f(vars, "double_refreshrate", video.double_refreshrate);
    int_f(vars, "qp", video.qp);
    int_between_f(vars, "hevc_mode", video.hevc_mode, {0, 3});
    int_between_f(vars, "av1_mode", video.av1_mode, {0, 3});
    bool_f(vars, "hevc_hdr10plus", video.hevc_hdr10plus);
    bool_f(vars, "hevc_dolby_vision", video.hevc_dolby_vision);
    int_f(vars, "min_threads", video.min_threads);
    string_f(vars, "sw_preset", video.sw.sw_preset);
    if (!video.sw.sw_preset.empty()) {
      video.sw.svtav1_preset = sw::svtav1_preset_from_view(video.sw.sw_preset);
    }
    string_f(vars, "sw_tune", video.sw.sw_tune);

    int_between_f(vars, "nvenc_preset", video.nv.quality_preset, {1, 7});
    int_between_f(vars, "nvenc_vbv_increase", video.nv.vbv_percentage_increase, {0, 400});
    bool_f(vars, "nvenc_spatial_aq", video.nv.adaptive_quantization);
    generic_f(vars, "nvenc_twopass", video.nv.two_pass, nv::twopass_from_view);
    bool_f(vars, "nvenc_h264_cavlc", video.nv.h264_cavlc);
    bool_f(vars, "nvenc_intra_refresh", video.nv.intra_refresh);

    video.nv_legacy.preset = video.nv.quality_preset + 11;
    video.nv_legacy.multipass = video.nv.two_pass == nvenc::nvenc_two_pass::quarter_resolution ? NV_ENC_TWO_PASS_QUARTER_RESOLUTION :
                                video.nv.two_pass == nvenc::nvenc_two_pass::full_resolution    ? NV_ENC_TWO_PASS_FULL_RESOLUTION :
                                                                                                 NV_ENC_MULTI_PASS_DISABLED;
    video.nv_legacy.h264_coder = video.nv.h264_cavlc ? NV_ENC_H264_ENTROPY_CODING_MODE_CAVLC : NV_ENC_H264_ENTROPY_CODING_MODE_CABAC;
    video.nv_legacy.aq = video.nv.adaptive_quantization;
    video.nv_legacy.vbv_percentage_increase = video.nv.vbv_percentage_increase;

    int_between_f(vars, "default_scale_factor", video.default_scale_factor, {20, 200});

    bool_f(vars, "vaapi_strict_rc_buffer", video.vaapi.strict_rc_buffer);
    int_between_f(vars, "vaapi_quality", video.vaapi.quality, {-1, 8});
    bool_f(vars, "vaapi_intra_refresh", video.vaapi.intra_refresh);

    string_f(vars, "capture", video.capture);
    string_f(vars, "encoder", video.encoder);
    string_f(vars, "adapter_name", video.adapter_name);
    string_f(vars, "output_name", video.output_name);
    string_restricted_f(vars, "virtual_display_backend", video.virtual_display_backend, {"evdi"sv, "hermes_kms"sv, "none"sv, "headless"sv});
    // The container image wrote "headless" for the wlroots-headless fallback
    // before there was a value for "this host has no virtual-display device".
    // It was never accepted, so those installs silently ran as EVDI and were
    // told to install a driver they had no use for. Keep reading it, under the
    // one name the rest of Hermes has to know.
    if (video.virtual_display_backend == "headless") {
      video.virtual_display_backend = "none";
    }
    bool_f(vars, "hermes_kms_multi_output", video.hermes_kms_multi_output);
    bool_f(vars, "hermes_kms_isolated_sessions", video.hermes_kms_isolated_sessions);
    string_restricted_f(vars, "gamescope_backend", video.gamescope_backend, {"auto"sv, "wayland"sv, "sdl"sv, "drm"sv});
    // Deliberately unrestricted: plasma is the user's own desktop, weston and
    // labwc are the profiles Hermes ships as opt-in fallbacks, and any other
    // name is a profile the administrator dropped in themselves.
    string_f(vars, "hermes_kms_session_compositor", video.hermes_kms_session_compositor);
    bool_f(vars, "hermes_kms_detached_drm", video.hermes_kms_detached_drm);
    string_f(vars, "hermes_kms_detached_drm_preload", video.hermes_kms_detached_drm_preload);
    string_f(vars, "hermes_kms_detached_drm_launcher", video.hermes_kms_detached_drm_launcher);
    bool_f(vars, "hermes_kms_plasma_gpu_pairing", video.hermes_kms_plasma_gpu_pairing);
    string_restricted_f(vars, "isolation_method", video.isolation_method, {"gamescope"sv, "kwin_virtual"sv});

    generic_f(vars, "dd_configuration_option", video.dd.configuration_option, dd::config_option_from_view);
    generic_f(vars, "dd_resolution_option", video.dd.resolution_option, dd::resolution_option_from_view);
    string_f(vars, "dd_manual_resolution", video.dd.manual_resolution);
    generic_f(vars, "dd_refresh_rate_option", video.dd.refresh_rate_option, dd::refresh_rate_option_from_view);
    string_f(vars, "dd_manual_refresh_rate", video.dd.manual_refresh_rate);
    generic_f(vars, "dd_hdr_option", video.dd.hdr_option, dd::hdr_option_from_view);
    {
      int value = -1;
      int_between_f(vars, "dd_config_revert_delay", value, {0, std::numeric_limits<int>::max()});
      if (value >= 0) {
        video.dd.config_revert_delay = std::chrono::milliseconds {value};
      }
    }
    bool_f(vars, "dd_config_revert_on_disconnect", video.dd.config_revert_on_disconnect);
    generic_f(vars, "dd_mode_remapping", video.dd.mode_remapping, dd::mode_remapping_from_view);
    {
      int value = 0;
      int_between_f(vars, "dd_wa_hdr_toggle_delay", value, {0, 3000});
      video.dd.wa.hdr_toggle_delay = std::chrono::milliseconds {value};
    }

    int_f(vars, "max_bitrate", video.max_bitrate);
    double_between_f(vars, "minimum_fps_target", video.minimum_fps_target, {0.0, 1000.0});

    string_f(vars, "fallback_mode", video.fallback_mode);
    bool_f(vars, "isolated_virtual_display_option", video.isolated_virtual_display_option);
    bool_f(vars, "ignore_encoder_probe_failure", video.ignore_encoder_probe_failure);
    bool_f(vars, "pyrowave", video.pyrowave);

    path_f(vars, "pkey", nvhttp.pkey);
    path_f(vars, "cert", nvhttp.cert);
    string_f(vars, "sunshine_name", nvhttp.sunshine_name);
    path_f(vars, "log_path", config::sunshine.log_file);
    path_f(vars, "file_state", nvhttp.file_state);

    // Must be run after "file_state"
    config::sunshine.credentials_file = config::nvhttp.file_state;
    path_f(vars, "credentials_file", config::sunshine.credentials_file);

    string_f(vars, "external_ip", nvhttp.external_ip);
    list_prep_cmd_f(vars, "global_prep_cmd", config::sunshine.prep_cmds);
    list_prep_cmd_f(vars, "global_state_cmd", config::sunshine.state_cmds);
    list_server_cmd_f(vars, "server_cmd", config::sunshine.server_cmds);

    string_f(vars, "audio_sink", audio.sink);
    bool_f(vars, "stream_audio", audio.stream);
    bool_f(vars, "stream_mic", audio.stream_mic);
    bool_f(vars, "keep_sink_default", audio.keep_default);
    bool_f(vars, "auto_capture_sink", audio.auto_capture);

    string_restricted_f(vars, "origin_web_ui_allowed", nvhttp.origin_web_ui_allowed, {"pc"sv, "lan"sv, "wan"sv});

    int to = -1;
    int_between_f(vars, "ping_timeout", to, {-1, std::numeric_limits<int>::max()});
    if (to != -1) {
      stream.ping_timeout = std::chrono::milliseconds(to);
    }

    int_between_f(vars, "lan_encryption_mode", stream.lan_encryption_mode, {0, 2});
    int_between_f(vars, "wan_encryption_mode", stream.wan_encryption_mode, {0, 2});

    path_f(vars, "file_apps", stream.file_apps);
    int_between_f(vars, "fec_percentage", stream.fec_percentage, {1, 255});
    bool_f(vars, "adaptive_fec", stream.adaptive_fec);
    int_between_f(vars, "adaptive_fec_max_percentage", stream.adaptive_fec_max_percentage, {1, 50});

    map_int_int_f(vars, "keybindings"s, input.keybindings);

    // This config option will only be used by the UI
    // When editing in the config file itself, use "keybindings"
    bool map_rightalt_to_win = false;
    bool_f(vars, "key_rightalt_to_key_win", map_rightalt_to_win);

    if (map_rightalt_to_win) {
      input.keybindings.emplace(0xA5, 0x5B);
    }

    to = std::numeric_limits<int>::min();
    int_f(vars, "back_button_timeout", to);

    if (to > std::numeric_limits<int>::min()) {
      input.back_button_timeout = std::chrono::milliseconds {to};
    }

    double repeat_frequency {0};
    double_between_f(vars, "key_repeat_frequency", repeat_frequency, {0, std::numeric_limits<double>::max()});

    if (repeat_frequency > 0) {
      config::input.key_repeat_period = std::chrono::duration<double> {1 / repeat_frequency};
    }

    to = -1;
    int_f(vars, "key_repeat_delay", to);
    if (to >= 0) {
      input.key_repeat_delay = std::chrono::milliseconds {to};
    }

    string_restricted_f(vars, "gamepad"s, input.gamepad, get_supported_gamepad_options());
    string_restricted_f(vars, "linux_gamepad_backend"s, input.linux_gamepad_backend, {"auto"sv, "native"sv, "uinput"sv});
    bool_f(vars, "ds4_back_as_touchpad_click", input.ds4_back_as_touchpad_click);
    bool_f(vars, "motion_as_ds4", input.motion_as_ds4);
    bool_f(vars, "touchpad_as_ds4", input.touchpad_as_ds4);
    bool_f(vars, "virtualhid_randomize_mac", input.virtualhid_randomize_mac);

    bool_f(vars, "mouse", input.mouse);
    bool_f(vars, "keyboard", input.keyboard);
    bool_f(vars, "controller", input.controller);


    bool_f(vars, "high_resolution_scrolling", input.high_resolution_scrolling);
    bool_f(vars, "native_pen_touch", input.native_pen_touch);
    bool_f(vars, "isolated_ignore_mouse_wiggle", input.isolated_ignore_mouse_wiggle);
    bool_f(vars, "isolated_hide_hid_gamepads", input.isolated_hide_hid_gamepads);
    bool_f(vars, "virtualhid_stable_mac", input.virtualhid_stable_mac);
    bool_f(vars, "enable_input_only_mode", input.enable_input_only_mode);

    bool_f(vars, "system_tray", sunshine.system_tray);
    bool_f(vars, "keep_running", sunshine.keep_running);
    bool_f(vars, "hide_tray_controls", sunshine.hide_tray_controls);
    bool_f(vars, "inhibit_screen_lock", sunshine.inhibit_screen_lock);
    bool_f(vars, "inhibit_sleep_idle", sunshine.inhibit_sleep_idle);
    bool_f(vars, "inhibit_shutdown", sunshine.inhibit_shutdown);
    bool_f(vars, "enable_pairing", sunshine.enable_pairing);
    bool_f(vars, "enable_discovery", sunshine.enable_discovery);
    bool_f(vars, "envvar_compatibility_mode", sunshine.envvar_compatibility_mode);
    bool_f(vars, "appliance_mode", sunshine.appliance_mode);
    bool_f(vars, "notify_pre_releases", sunshine.notify_pre_releases);
    bool_f(vars, "announcements", sunshine.announcements);
    bool_f(vars, "legacy_ordering", sunshine.legacy_ordering);
    bool_f(vars, "forward_rumble", input.forward_rumble);

    int port = sunshine.port;
    int_between_f(vars, "port"s, port, {1024 + nvhttp::PORT_HTTPS, 65535 - rtsp_stream::RTSP_SETUP_PORT});
    sunshine.port = (std::uint16_t) port;

    string_restricted_f(vars, "address_family", sunshine.address_family, {"ipv4"sv, "both"sv});

    bool upnp = false;
    bool_f(vars, "upnp"s, upnp);

    if (upnp) {
      config::sunshine.flags[config::flag::UPNP].flip();
    }

    string_restricted_f(vars, "locale", config::sunshine.locale, {
                                                                   "bg"sv,  // Bulgarian
                                                                   "cs"sv,  // Czech
                                                                   "de"sv,  // German
                                                                   "en"sv,  // English
                                                                   "en_GB"sv,  // English (UK)
                                                                   "en_US"sv,  // English (US)
                                                                   "es"sv,  // Spanish
                                                                   "fr"sv,  // French
                                                                   "hu"sv,  // Hungarian
                                                                   "it"sv,  // Italian
                                                                   "ja"sv,  // Japanese
                                                                   "ko"sv,  // Korean
                                                                   "pl"sv,  // Polish
                                                                   "pt"sv,  // Portuguese
                                                                   "pt_BR"sv,  // Portuguese (Brazilian)
                                                                   "ru"sv,  // Russian
                                                                   "sv"sv,  // Swedish
                                                                   "tr"sv,  // Turkish
                                                                   "uk"sv,  // Ukrainian
                                                                   "vi"sv,  // Vietnamese
                                                                   "zh"sv,  // Chinese
                                                                   "zh_TW"sv,  // Chinese (Traditional)
                                                                 });

    std::string log_level_string;
    string_f(vars, "min_log_level", log_level_string);

    if (!log_level_string.empty()) {
      if (log_level_string == "verbose"sv) {
        sunshine.min_log_level = 0;
      } else if (log_level_string == "debug"sv) {
        sunshine.min_log_level = 1;
      } else if (log_level_string == "info"sv) {
        sunshine.min_log_level = 2;
      } else if (log_level_string == "warning"sv) {
        sunshine.min_log_level = 3;
      } else if (log_level_string == "error"sv) {
        sunshine.min_log_level = 4;
      } else if (log_level_string == "fatal"sv) {
        sunshine.min_log_level = 5;
      } else if (log_level_string == "none"sv) {
        sunshine.min_log_level = 6;
      } else {
        // accept digit directly
        auto val = log_level_string[0];
        if (val >= '0' && val < '7') {
          sunshine.min_log_level = val - '0';
        }
      }
    }

    auto it = vars.find("flags"s);
    if (it != std::end(vars)) {
      apply_flags(it->second.c_str());

      vars.erase(it);
    }

    for (const auto &key : server_computed_keys()) {
      vars.erase(key);
    }

    if (sunshine.min_log_level <= 3) {
      for (auto &[var, _] : vars) {
        std::cout << "Warning: Unrecognized configurable option ["sv << var << ']' << std::endl;
      }
    }

    ::video::active_hevc_mode = video.hevc_mode;
    ::video::active_av1_mode = video.av1_mode;
  }

  int parse(int argc, char *argv[]) {
    std::unordered_map<std::string, std::string> cmd_vars;

    for (auto x = 1; x < argc; ++x) {
      auto line = argv[x];

      if (line == "--help"sv) {
        logging::print_help(*argv);
        return 1;
      }
      else if (*line == '-') {
        if (*(line + 1) == '-') {
          sunshine.cmd.name = line + 2;
          sunshine.cmd.argc = argc - x - 1;
          sunshine.cmd.argv = argv + x + 1;

          break;
        }
        if (apply_flags(line + 1)) {
          logging::print_help(*argv);
          return -1;
        }
      } else {
        auto line_end = line + strlen(line);

        auto pos = std::find(line, line_end, '=');
        if (pos == line_end) {
          sunshine.config_file = line;
        } else {
          TUPLE_EL(var, 1, parse_option(line, line_end));
          if (!var) {
            logging::print_help(*argv);
            return -1;
          }

          TUPLE_EL_REF(name, 0, *var);

          auto it = cmd_vars.find(name);
          if (it != std::end(cmd_vars)) {
            cmd_vars.erase(it);
          }

          cmd_vars.emplace(std::move(*var));
        }
      }
    }

    bool config_loaded = false;
    try {
      // Create appdata folder if it does not exist
      file_handler::make_directory(platf::appdata().string());

      // Create empty config file if it does not exist
      if (!fs::exists(sunshine.config_file)) {
        auto cfg_file = std::ofstream {sunshine.config_file};
      }

      // Read config file
      auto vars = parse_config(file_handler::read_file(sunshine.config_file.c_str()));

      for (auto &[name, value] : cmd_vars) {
        vars.insert_or_assign(std::move(name), std::move(value));
      }

      // Apply the config. Note: This will try to create any paths
      // referenced in the config, so we may receive exceptions if
      // the path is incorrect or inaccessible.
      apply_config(std::move(vars));
      config_loaded = true;
      sync_plasma_gpu_pairing(video.hermes_kms_plasma_gpu_pairing);
      sync_keep_running(sunshine.keep_running);
    } catch (const std::filesystem::filesystem_error &err) {
      BOOST_LOG(fatal) << "Failed to apply config: "sv << err.what();
    } catch (const boost::filesystem::filesystem_error &err) {
      BOOST_LOG(fatal) << "Failed to apply config: "sv << err.what();
    }

    if (!config_loaded) {
      return -1;
    }


    return 0;
  }
  namespace {
    /** ~/.config/hermes-kms/kwin-session, which hermes-kms-kwin --session reads. */
    std::optional<std::filesystem::path> plasma_gpu_pairing_switch_path() {
      std::filesystem::path dir;
      if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] == '/') {
        dir = xdg;
      } else if (const char *home = std::getenv("HOME"); home && home[0] == '/') {
        dir = std::filesystem::path {home} / ".config";
      } else {
        return std::nullopt;
      }
      return dir / "hermes-kms" / "kwin-session";
    }
  }  // namespace

  std::optional<bool> plasma_gpu_pairing_switch() {
#ifdef __linux__
    const auto path = plasma_gpu_pairing_switch_path();
    if (!path) {
      return std::nullopt;
    }
    std::ifstream in {*path};
    if (!in) {
      return std::nullopt;
    }
    std::string first;
    std::getline(in, first);
    // The launcher pairs only when the first line is exactly "enabled".
    return first == "enabled";
#else
    return std::nullopt;
#endif
  }

  void sync_keep_running(bool enabled) {
#ifdef __linux__
    // Only the user's own Hermes manages its user service; a command run as
    // root (sudo -E hermes --creds ...) must not leave root-owned files there.
    if (::geteuid() == 0) {
      return;
    }
    std::filesystem::path dir;
    if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] == '/') {
      dir = xdg;
    } else if (const char *home = std::getenv("HOME"); home && home[0] == '/') {
      dir = std::filesystem::path {home} / ".config";
    } else {
      return;
    }
    // The unit this Hermes runs as; hermes.service when it is not a service
    // right now (a command-line run), which is what the packages install.
    auto unit = platf::own_user_service_unit();
    const bool is_service = !unit.empty();
    if (!is_service) {
      unit = "hermes.service";
    }
    const auto path = dir / "systemd" / "user" / (unit + ".d") / "50-hermes-keep-running.conf";
    // A limit only a tight loop reaches: a Hermes that cannot start (its
    // executable gone after an uninstall, a port taken) stops being retried
    // after 10 tries in 5 minutes instead of looping forever. 203 is systemd's
    // "executable not found".
    const std::string wanted =
      "# Written by Hermes (keep_running = enabled). Hermes removes it when the setting is off.\n"
      "# Restarts Hermes whenever it ends. `systemctl --user stop " + unit + "` still stops it.\n"
      "[Unit]\n"
      "StartLimitIntervalSec=300\n"
      "StartLimitBurst=10\n"
      "\n"
      "[Service]\n"
      "Restart=always\n"
      "RestartSec=5s\n"
      "RestartPreventExitStatus=203\n";
    std::error_code ec;
    bool changed = false;
    if (enabled) {
      std::string current;
      if (std::ifstream in {path}; in) {
        current.assign(std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {});
      }
      if (current != wanted) {
        std::filesystem::create_directories(path.parent_path(), ec);
        const auto tmp = path.string() + ".new";
        {
          std::ofstream out {tmp, std::ios::trunc};
          out << wanted;
          if (!out) {
            BOOST_LOG(warning) << "Keep Hermes running: could not write "sv << tmp;
            return;
          }
        }
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
          BOOST_LOG(warning) << "Keep Hermes running: could not write "sv << path.string() << ": "sv << ec.message();
          return;
        }
        changed = true;
      }
    } else if (std::filesystem::exists(path, ec)) {
      std::filesystem::remove(path, ec);
      if (ec) {
        BOOST_LOG(warning) << "Keep Hermes running: could not remove "sv << path.string() << ": "sv << ec.message()
                           << ". Remove it by hand and run `systemctl --user daemon-reload`."sv;
        return;
      }
      changed = true;
    }
    if (!changed) {
      return;
    }
    // systemd reads the drop-in at the next daemon-reload; it applies to the
    // running Hermes at once, no restart needed. Bounded, and through the
    // helper that keeps the app reaper from taking the child's exit status.
    bool timed_out = false;
    if (!VDISPLAY::boundedCommandOutput("systemctl --user daemon-reload >/dev/null 2>&1", 30s, &timed_out)) {
      BOOST_LOG(warning) << "Keep Hermes running "sv << (enabled ? "turned on"sv : "turned off"sv)
                         << ", but `systemctl --user daemon-reload` "sv << (timed_out ? "timed out"sv : "failed"sv)
                         << "; run it to apply."sv;
      return;
    }
    if (enabled && !is_service) {
      BOOST_LOG(info) << "Keep Hermes running on for "sv << unit << ". This Hermes is not running as that service, so it applies when the service runs."sv;
      return;
    }
    BOOST_LOG(info) << "Keep Hermes running "sv << (enabled ? "on"sv : "off"sv) << " for "sv << unit << '.';
#else
    (void) enabled;
#endif
  }

  void sync_plasma_gpu_pairing(bool enabled) {
#ifdef __linux__
    const auto switch_path = plasma_gpu_pairing_switch_path();
    if (!switch_path) {
      return;
    }
    const auto &path = *switch_path;
    const std::string wanted = enabled ? "enabled" : "disabled";
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (!exists && !std::filesystem::exists("/usr/lib/hermes-kms/hermes-kms-kwin", ec)) {
      return;
    }
    if (exists) {
      std::ifstream in {path};
      std::string first;
      std::getline(in, first);
      if (first == wanted) {
        return;
      }
    }
    std::filesystem::create_directories(path.parent_path(), ec);
    const auto tmp = path.string() + ".new";
    {
      std::ofstream out {tmp, std::ios::trunc};
      out << wanted << '\n'
          << "# Written by Hermes (hermes_kms_plasma_gpu_pairing). Read by hermes-kms-kwin --session\n"
          << "# at login: only \"enabled\" starts Plasma's KWin with the Hermes-KMS GPU pairing.\n";
      if (!out) {
        BOOST_LOG(warning) << "Could not write "sv << tmp;
        return;
      }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
      BOOST_LOG(warning) << "Could not write "sv << path.string() << ": "sv << ec.message();
      return;
    }
    BOOST_LOG(info) << "Plasma 10-bit desktop on Hermes-KMS "sv << (enabled ? "enabled"sv : "disabled"sv)
                    << "; it applies at the next login."sv;
#else
    (void) enabled;
#endif
  }
}  // namespace config

