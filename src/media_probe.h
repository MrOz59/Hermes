/**
 * @file src/media_probe.h
 * @brief One short authenticated UDP bandwidth test, requested over paired HTTPS.
 */
#pragma once

#include <array>
#include <boost/asio.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

#include <openssl/rand.h>

#include "crypto.h"

namespace media_probe {
  using namespace std::chrono_literals;
  using boost::asio::ip::udp;
  using clock_t = std::chrono::steady_clock;

  constexpr std::array rates {50u, 75u, 100u};
  constexpr auto interval = 400ms;
  constexpr int port_offset = 13;
  constexpr std::uint32_t max_kbps = 100000;
  constexpr std::size_t tag_size = crypto::cipher::tag_size;
  constexpr std::string_view start_marker = "HSPROBE2";
  constexpr auto proof_size = tag_size + start_marker.size();

  struct offer_t {
    std::uint16_t port;
    std::array<std::uint8_t, 16> key;
    std::array<std::uint32_t, rates.size()> packets;
  };

  inline void write_u32(std::uint8_t *out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
      out[i] = static_cast<std::uint8_t>(value >> (24 - i * 8));
    }
  }

  inline void run(
    udp::socket &socket, const boost::asio::ip::address &expected, const offer_t &offer,
    std::size_t packet_size, std::stop_token stop
  ) {
    crypto::aes_t key(offer.key.begin(), offer.key.end());
    crypto::cipher::gcm_t cipher {key, false};
    crypto::aes_t iv(12, 0);
    std::vector<std::uint8_t> clear;
    std::array<char, proof_size + 1> request;
    std::array<char, start_marker.size()> token;
    std::array<std::uint8_t, proof_size> challenge;
    if (RAND_bytes(reinterpret_cast<unsigned char *>(token.data()), token.size()) != 1) {
      return;
    }
    iv.back() = 'S';
    if (cipher.encrypt({token.data(), token.size()}, challenge.data(), &iv) != static_cast<int>(token.size())) {
      return;
    }

    std::optional<udp::endpoint> candidate;
    const auto expires = clock_t::now() + 2s;
    boost::system::error_code error;
    while (!stop.stop_requested() && clock_t::now() < expires) {
      udp::endpoint sender;
      const auto size = socket.receive_from(boost::asio::buffer(request), sender, 0, error);
      if (error == boost::asio::error::would_block || error == boost::asio::error::try_again) {
        std::this_thread::sleep_for(2ms);
        continue;
      }
      if (error && error != boost::asio::error::message_size) {
        return;
      }
      if (error || size != proof_size || sender.address() != expected || (candidate && sender != *candidate)) {
        continue;
      }
      if (candidate) {
        iv.back() = 'A';
        if (cipher.decrypt({request.data(), size}, clear, &iv) >= 0 &&
            std::string_view(reinterpret_cast<const char *>(clear.data()), clear.size()) ==
              std::string_view(token.data(), token.size())) {
          break;
        }
      }
      iv.back() = 'C';
      if (cipher.decrypt({request.data(), size}, clear, &iv) >= 0 &&
          std::string_view(reinterpret_cast<const char *>(clear.data()), clear.size()) == start_marker) {
        candidate = sender;
        // Identical retries reuse the original ciphertext. Bulk data waits for
        // a valid answer from this exact endpoint.
        socket.send_to(boost::asio::buffer(challenge), sender, 0, error);
        if (error && error != boost::asio::error::would_block && error != boost::asio::error::try_again) {
          return;
        }
      }
    }
    if (!candidate || stop.stop_requested() || clock_t::now() >= expires) {
      return;
    }
    const auto &peer = *candidate;

    constexpr auto header_size = sizeof(std::uint32_t);
    std::vector<std::uint8_t> packet(packet_size);
    std::vector<char> payload(packet_size - header_size - tag_size);
    iv.back() = 'H';
    std::uint32_t seq = 0;
    const auto began = clock_t::now();
    for (const auto count : offer.packets) {
      const auto stage_start = clock_t::now();
      const auto step = std::chrono::duration_cast<clock_t::duration>(interval) / count;
      auto next = stage_start;
      for (std::uint32_t sent = 0; sent < count; ++sent) {
        if (stop.stop_requested() || clock_t::now() - began > 2s) {
          return;
        }
        std::this_thread::sleep_until(next);
        const auto actual = clock_t::now();
        next += step;
        // Avoid a large catch-up burst after the sender was descheduled.
        if (actual > next + step * 2) {
          next = actual + step;
        }
        write_u32(packet.data(), seq);
        write_u32(iv.data(), seq++);
        write_u32(reinterpret_cast<std::uint8_t *>(payload.data()),
                  std::chrono::duration_cast<std::chrono::microseconds>(actual - began).count());
        if (cipher.encrypt({payload.data(), payload.size()}, packet.data() + header_size, &iv) !=
            static_cast<int>(payload.size())) {
          return;
        }
        socket.send_to(boost::asio::buffer(packet), peer, 0, error);
        if (error && error != boost::asio::error::would_block && error != boost::asio::error::try_again) {
          return;
        }
      }
    }
  }

  // Tests are opt-in and limited to one worker. Hold the gate until the
  // send window ends, including when the client never returns its challenge.
  inline std::optional<offer_t> start(
    const boost::asio::ip::address &local, const boost::asio::ip::address &peer,
    std::uint32_t kbps, std::size_t packet_size, std::uint16_t port
  ) {
    if (local.is_unspecified() || peer.is_unspecified() || local.is_v4() != peer.is_v4() || kbps < 1000 || kbps > max_kbps ||
        (packet_size != 1024 && packet_size != 1392)) {
      return std::nullopt;
    }
    struct worker_t {
      std::mutex mutex;
      bool active = false;
      std::jthread thread;
    };
    static worker_t worker;
    std::lock_guard lock {worker.mutex};
    if (worker.active) {
      return std::nullopt;
    }
    struct socket_t {
      boost::asio::io_context context;
      udp::socket socket {context};
    };
    auto udp_state = std::make_shared<socket_t>();
    auto &socket = udp_state->socket;
    boost::system::error_code error;
    const udp::endpoint source {local, port};
    socket.open(source.protocol(), error);
    if (!error) {
      socket.bind(source, error);
    }
    if (!error) {
      socket.non_blocking(true, error);
    }
    if (error) {
      return std::nullopt;
    }
    offer_t offer {};
    offer.port = socket.local_endpoint(error).port();
    if (error || RAND_bytes(offer.key.data(), offer.key.size()) != 1) {
      return std::nullopt;
    }
    for (std::size_t i = 0; i < rates.size(); ++i) {
      offer.packets[i] = kbps * interval.count() * rates[i] / (100 * 8 * packet_size);
    }
    worker.thread = std::jthread([udp_state, peer, offer, packet_size](std::stop_token stop) {
      try {
        run(udp_state->socket, peer, offer, packet_size, stop);
      } catch (const std::exception &) {
        // A failed test must leave the host ready for a later attempt.
      }
      boost::system::error_code close_error;
      udp_state->socket.close(close_error);
      std::lock_guard done {worker.mutex};
      worker.active = false;
    });
    worker.active = true;
    return offer;
  }
}  // namespace media_probe
