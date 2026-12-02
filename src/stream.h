/**
 * @file src/stream.h
 * @brief Declarations for the streaming protocols.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

// lib includes
#include <boost/asio.hpp>

// local includes
#include "audio.h"
#include "crypto.h"
#include "video.h"

namespace stream {
  constexpr auto VIDEO_STREAM_PORT = 9;
  constexpr auto CONTROL_PORT = 10;
  constexpr auto AUDIO_STREAM_PORT = 11;
  constexpr auto MIC_STREAM_PORT = 12;

// Client microphone encryption, from Apollo's mic passthrough
// (logabell/moonlight-common-c-mic); upstream moonlight-common-c lacks it.
#ifndef SS_ENC_MICROPHONE
  #define SS_ENC_MICROPHONE 0x08
#endif

  struct session_t;
  struct client_stream_history_t;

  struct config_t {
    audio::config_t audio;
    video::config_t monitor;

    int packetsize;
    int minRequiredFecPackets;
    int mlFeatureFlags;
    int controlProtocolType;
    int audioQosType;
    int videoQosType;

    uint32_t encryptionFlagsEnabled;

    std::optional<int> gcmap;

    /// The session mic the client's microphone plays into; empty for none.
    std::string mic_source;
  };

  namespace session {
    enum class state_e : int {
      STOPPED,  ///< The session is stopped
      STOPPING,  ///< The session is stopping
      STARTING,  ///< The session is starting
      RUNNING,  ///< The session is running
    };

    /**
     * @brief Why a streaming session ended.
     *
     * Lets the host distinguish a client that dropped (network loss, crash)
     * from one the user or server stopped on purpose, instead of collapsing
     * every path into an indistinct "CLIENT DISCONNECTED".
     */
    enum class termination_reason_e : int {
      UNKNOWN,  ///< No reason recorded yet
      CLIENT_QUIT,  ///< Client closed the stream (ENet disconnect)
      CLIENT_LOST,  ///< Client stopped responding (ping timeout / network loss)
      HANDSHAKE_FAILED,  ///< Video/audio handshake never completed
      PROTOCOL_ERROR,  ///< Malformed/failed control-stream exchange
      SERVER_STOPPED,  ///< Host stopped the session (API stop, shutdown)
      PERMISSION_REVOKED,  ///< View permission was revoked mid-session
    };

    std::string_view termination_reason_str(termination_reason_e reason);
    termination_reason_e last_termination_reason();

    /**
     * @brief Aggregate reconnection/termination stats for diagnostics.
     *
     * Lets the UI distinguish "a client just dropped" from "the last session
     * ended cleanly a while ago", and surface how often clients are dropping
     * (a network-quality signal) without scraping logs.
     */
    struct termination_stats_t {
      termination_reason_e last_reason {termination_reason_e::UNKNOWN};
      /// Steady-clock ms since the last session ended; 0 if none has ended yet.
      uint64_t ms_since_last_end {0};
      uint64_t total_ended {0};  ///< Sessions that have ended this run.
      uint64_t client_lost_count {0};  ///< Of those, ended by client loss (drops).
    };

    /** @brief Snapshot of the termination/reconnection stats. */
    termination_stats_t termination_stats();

    struct video_traffic_t {
      std::uint32_t id;
      std::string client_name;
      /// Video datagram payload accepted by the socket, including FEC.
      std::uint64_t bytes_sent;
      std::string client_id;
      std::int64_t connected_at_ms;
      int format, width, height, fps;
      std::int64_t rtt_ms, rtt_variation_ms;  ///< Negative until ENet has a reading.
      std::uint64_t frames_sent, reported_lost_frames, reported_blocks;
      bool recent_loss;
    };

    /// Available once a running session has sent video.
    std::optional<video_traffic_t> video_traffic(const session_t &session);

    std::optional<client_stream_history_t> video_history(const std::string &client_id);

    std::shared_ptr<session_t> alloc(config_t &config, rtsp_stream::launch_session_t &launch_session);
    std::string uuid(const session_t& session);
    bool uuid_match(const session_t& session, const std::string_view& uuid);
    bool isolated(const session_t &session);
    bool update_device_info(session_t& session, const std::string& name, const crypto::PERM& newPerm);
    int start(session_t &session, const std::string &addr_string);
    void stop(session_t &session, termination_reason_e reason = termination_reason_e::UNKNOWN);
    void graceful_stop(session_t& session);
    void join(session_t &session);
    state_e state(session_t &session);
    inline bool send(session_t& session, const std::string_view &payload);
  }  // namespace session
}  // namespace stream
