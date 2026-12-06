/**
 * @file tests/unit/test_media_probe.cpp
 * @brief Tests the paired probe's UDP return-path confirmation.
 */
#include <gtest/gtest.h>

#include <poll.h>

#include "src/media_probe.h"

namespace {
  TEST(MediaProbe, RequiresConfirmationFromTheChallengedPortBeforeBulkTraffic) {
    using namespace std::chrono_literals;
    using boost::asio::ip::address_v4;
    using boost::asio::ip::udp;

    const auto loopback = address_v4::loopback();
    boost::asio::io_context context;
    udp::socket reservation {context, {loopback, 0}};
    const auto port = reservation.local_endpoint().port();
    EXPECT_FALSE(media_probe::start(loopback, loopback, 1000, 1024, port));
    reservation.close();
    const auto offer = media_probe::start(loopback, loopback, 1000, 1024, port);
    ASSERT_TRUE(offer);
    EXPECT_EQ(offer->port, port);

    udp::socket client {context, {loopback, 0}};
    udp::socket other {context, {loopback, 0}};
    const udp::endpoint server {loopback, offer->port};
    client.connect(server);
    other.connect(server);

    crypto::aes_t key(offer->key.begin(), offer->key.end());
    crypto::cipher::gcm_t cipher {key, false};
    crypto::aes_t iv(12, 0);
    std::array<std::uint8_t, media_probe::proof_size> request {};
    iv.back() = 'C';
    ASSERT_EQ(
      cipher.encrypt(media_probe::start_marker, request.data(), &iv),
      static_cast<int>(media_probe::start_marker.size())
    );
    ASSERT_EQ(client.send(boost::asio::buffer(request)), request.size());

    const auto readable = [](udp::socket &socket, std::chrono::milliseconds timeout) {
      pollfd file {socket.native_handle(), POLLIN, 0};
      return ::poll(&file, 1, timeout.count());
    };
    ASSERT_EQ(readable(client, 1000ms), 1);
    std::array<char, 1500> reply {};
    const auto size = client.receive(boost::asio::buffer(reply));
    ASSERT_EQ(size, request.size());

    std::vector<std::uint8_t> token;
    iv.back() = 'S';
    ASSERT_GE(cipher.decrypt({reply.data(), size}, token, &iv), 0);
    ASSERT_EQ(token.size(), media_probe::start_marker.size());
    iv.back() = 'A';
    ASSERT_EQ(
      cipher.encrypt({reinterpret_cast<const char *>(token.data()), token.size()}, request.data(), &iv),
      static_cast<int>(token.size())
    );

    EXPECT_EQ(readable(client, 50ms), 0) << "Only the challenge may be sent before confirmation";
    ASSERT_EQ(other.send(boost::asio::buffer(request)), request.size());
    EXPECT_EQ(readable(client, 50ms), 0);
    EXPECT_EQ(readable(other, 50ms), 0);

    ASSERT_EQ(client.send(boost::asio::buffer(request)), request.size());
    ASSERT_EQ(readable(client, 1000ms), 1);
    EXPECT_EQ(client.receive(boost::asio::buffer(reply)), 1024);
  }
}  // namespace
