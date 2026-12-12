/**
 * @file tests/unit/test_network.cpp
 * @brief Test src/network.*
 */
#include <gtest/gtest.h>
#include <src/config.h>
#include <src/network.h>
#include <src/thread_safe.h>
#include <string>
#include <vector>

  #include <fcntl.h>
  #include <poll.h>

  #include "../helpers/executed_helper.h"

namespace {
  std::uint16_t bound_port(ENetHost &host) {
    ENetAddress address {};
    if (enet_socket_get_address(host.socket, &address) != 0) {
      return 0;
    }
    if (address.address.ss_family == AF_INET) {
      return ntohs(reinterpret_cast<const sockaddr_in *>(&address.address)->sin_port);
    }
    return ntohs(reinterpret_cast<const sockaddr_in6 *>(&address.address)->sin6_port);
  }
}  // namespace

TEST(MediaEncryptionPolicy, EnforcesAdminChoiceAcrossAllClientMediaCombinations) {
  for (const bool video : {false, true}) {
    for (const bool audio : {false, true}) {
      EXPECT_EQ(net::media_encryption_rejection(config::ENCRYPTION_MODE_NEVER, video, audio).empty(), !video);
      EXPECT_TRUE(net::media_encryption_rejection(config::ENCRYPTION_MODE_OPPORTUNISTIC, video, audio).empty());
      EXPECT_EQ(net::media_encryption_rejection(config::ENCRYPTION_MODE_MANDATORY, video, audio).empty(), video && audio);
    }
  }
}

TEST(PairedClientOrigin, RequiresApprovalForPublicIpv4AndIpv6) {
  using boost::asio::ip::make_address;
  for (const auto *remote : {"192.0.2.24", "::ffff:192.0.2.24", "2001:db8:ffff::24"}) {
    EXPECT_FALSE(net::paired_client_origin_allowed(false, make_address(remote)));
    EXPECT_TRUE(net::paired_client_origin_allowed(true, make_address(remote)));
  }
}

TEST(PairedClientOrigin, KeepsLocalAndVpnRoutesEligible) {
  using boost::asio::ip::make_address;
  for (const auto *local : {"127.0.0.1", "192.168.1.24", "100.100.0.24", "::1", "fd7a:115c:a1e0::24"}) {
    EXPECT_TRUE(net::paired_client_origin_allowed(false, make_address(local)));
    EXPECT_TRUE(net::paired_client_origin_allowed(true, make_address(local)));
  }
}

struct MdnsInstanceNameTest: testing::TestWithParam<std::tuple<std::string, std::string>> {};

TEST_P(MdnsInstanceNameTest, Run) {
  auto [input, expected] = GetParam();
  ASSERT_EQ(net::mdns_instance_name(input), expected);
}

INSTANTIATE_TEST_SUITE_P(
  MdnsInstanceNameTests,
  MdnsInstanceNameTest,
  testing::Values(
    std::make_tuple("shortname-123", "shortname-123"),
    std::make_tuple("space 123", "space-123"),
    std::make_tuple("hostname.domain.test", "hostname"),
    std::make_tuple("&", "Hermes"),
    std::make_tuple("", "Hermes"),
    std::make_tuple("😁", "Hermes"),
    std::make_tuple(std::string(128, 'a'), std::string(63, 'a'))
  )
);

/**
 * A host that cannot be created must come back null, not crash.
 *
 * enet returns null when it cannot create or bind the socket, and the port
 * already being taken is the ordinary way that happens. `host_create` used to
 * set a socket option on the result before checking it, so a bind failure at
 * session start was a segfault rather than the "couldn't bind" the caller is
 * written to report — the crash in #33.
 */
struct HostCreateTest: testing::TestWithParam<net::af_e> {};

TEST_P(HostCreateTest, SurvivesAPortThatIsAlreadyTaken) {
  const auto af = GetParam();
  ENetAddress first_addr {};
  ENetAddress second_addr {};

  // A port in the ephemeral range, so this does not collide with a real
  // Hermes on the machine running the tests.
  constexpr std::uint16_t port = 47989 + 10 + 1000;

  auto first = net::host_create(af, first_addr, port);
  if (!first) {
    GTEST_SKIP() << "could not bind the probe port; nothing to contend with";
  }

  // The second bind fails, and that has to be survivable.
  auto second = net::host_create(af, second_addr, port);
  EXPECT_FALSE(static_cast<bool>(second));
}

INSTANTIATE_TEST_SUITE_P(
  HostCreateTests,
  HostCreateTest,
  testing::Values(net::IPV4, net::BOTH),
  [](const auto &info) {
    return info.param == net::IPV4 ? "ipv4" : "both";
  }
);

TEST(DualStackListener, ReceivesIpv4AndIpv6DatagramsOnTheSameMediaSocket) {
  namespace ip = boost::asio::ip;
  boost::asio::io_context io;
  boost::system::error_code ec;
  ip::udp::socket socket {io};
  socket.open(ip::udp::v6(), ec);
  if (ec == boost::asio::error::address_family_not_supported) {
    GTEST_SKIP() << "IPv6 is unavailable";
  }
  ASSERT_FALSE(ec) << ec.message();
  socket.set_option(ip::v6_only(true));
  net::configure_listener(net::BOTH, socket.native_handle(), ec);
  ASSERT_FALSE(ec) << ec.message();
  socket.bind({ip::udp::v6(), 0}, ec);
  ASSERT_FALSE(ec) << ec.message();
  const auto port = socket.local_endpoint().port();
  const std::array<ip::address, 2> loopbacks {ip::address_v4::loopback(), ip::address_v6::loopback()};
  for (const auto &address : loopbacks) {
    ip::udp::socket sender {io, address.is_v4() ? ip::udp::v4() : ip::udp::v6()};
    const auto tag = std::uint8_t(address.is_v4() ? 4 : 6);
    ASSERT_EQ(sender.send_to(boost::asio::buffer(&tag, 1), {address, port}, 0, ec), 1);
    ASSERT_FALSE(ec) << ec.message();
    pollfd ready {socket.native_handle(), POLLIN, 0};
    ASSERT_EQ(poll(&ready, 1, 1000), 1) << address;
    ip::udp::endpoint sender_endpoint;
    std::uint8_t received {};
    ASSERT_EQ(socket.receive_from(boost::asio::buffer(&received, 1), sender_endpoint, 0, ec), 1);
    ASSERT_FALSE(ec) << ec.message();
    EXPECT_EQ(received, tag);
    EXPECT_EQ(net::addr_to_normalized_string(sender_endpoint.address()), address.to_string());
  }
}

TEST(DualStackListener, OverridesAnIpv6OnlySocketBeforeBind) {
  namespace ip = boost::asio::ip;
  boost::asio::io_context io;
  boost::system::error_code ec;
  ip::udp::socket socket {io};
  socket.open(ip::udp::v6(), ec);
  if (ec == boost::asio::error::address_family_not_supported) {
    GTEST_SKIP() << "IPv6 is unavailable";
  }
  ASSERT_FALSE(ec) << ec.message();
  socket.set_option(ip::v6_only(true));
  net::configure_listener(net::BOTH, socket.native_handle(), ec);
  ASSERT_FALSE(ec) << ec.message();
  ip::v6_only ipv6_only;
  socket.get_option(ipv6_only);
  EXPECT_FALSE(ipv6_only.value());
}

/**
 * The port probe the Web UI asks, so a conflict is visible before anyone tries
 * to play rather than as a stream that fails for no stated reason.
 */
struct UdpPortAvailableTest: testing::TestWithParam<net::af_e> {};

TEST_P(UdpPortAvailableTest, ReportsAPortThatSomethingElseHolds) {
  const auto af = GetParam();
  constexpr std::uint16_t port = 47989 + 9 + 1000;

  ENetAddress addr {};
  auto holder = net::host_create(af, addr, port);
  if (!holder) {
    GTEST_SKIP() << "could not bind the probe port; nothing to contend with";
  }
  EXPECT_FALSE(net::udp_port_available(af, port));

  holder.reset();
  EXPECT_TRUE(net::udp_port_available(af, port));
}

INSTANTIATE_TEST_SUITE_P(
  UdpPortAvailableTests,
  UdpPortAvailableTest,
  testing::Values(net::IPV4, net::BOTH),
  [](const auto &info) {
    return info.param == net::IPV4 ? "ipv4" : "both";
  }
);

/**
 * The wildcard address must be built, not resolved.
 *
 * enet resolves names through getaddrinfo with AI_ADDRCONFIG, which refuses to
 * return "::" on a host whose only IPv6 address is on loopback — and reports
 * that through a return value the caller never read, leaving the address as it
 * found it. The bind then went out with a length of zero and failed, on a host
 * where binding the wildcard would have worked perfectly (#33).
 *
 * Poisoning the address first is the point: it has to be fully overwritten,
 * which a failed resolution would not do.
 */
TEST_P(HostCreateTest, BuildsTheWildcardAddressWithoutResolvingIt) {
  const auto af = GetParam();
  constexpr std::uint16_t port = 47989 + 10 + 1001;

  ENetAddress addr {};
  std::memset(&addr, 0xAB, sizeof(addr));

  auto host = net::host_create(af, addr, port);
  if (!host) {
    GTEST_SKIP() << "could not bind the probe port";
  }

  const auto expected_family = af == net::IPV4 ? AF_INET : AF_INET6;
  EXPECT_EQ(addr.address.ss_family, expected_family);
  EXPECT_EQ(addr.addressLength, af == net::IPV4 ? sizeof(sockaddr_in) : sizeof(sockaddr_in6));

  if (af == net::IPV4) {
    const auto *sin = reinterpret_cast<const sockaddr_in *>(&addr.address);
    EXPECT_EQ(ntohs(sin->sin_port), port);
    EXPECT_EQ(sin->sin_addr.s_addr, htonl(INADDR_ANY));
  } else {
    const auto *sin6 = reinterpret_cast<const sockaddr_in6 *>(&addr.address);
    EXPECT_EQ(ntohs(sin6->sin6_port), port);
    EXPECT_EQ(std::memcmp(&sin6->sin6_addr, &in6addr_any, sizeof(in6addr_any)), 0);
  }
}

TEST_P(HostCreateTest, ReportsTheSocketErrorAndClearsItOnRetry) {
  ENetAddress address {};
  boost::system::error_code error;
  auto holder = net::host_create(GetParam(), address, 0, &error);
  if (!holder) {
    GTEST_SKIP() << "address family unavailable: " << error.message();
  }
  const auto port = bound_port(*holder);
  ASSERT_NE(port, 0);
  auto conflict = net::host_create(GetParam(), address, port, &error);
  EXPECT_FALSE(static_cast<bool>(conflict));
  EXPECT_EQ(error, boost::asio::error::address_in_use);

  holder.reset();
  auto retry = net::host_create(GetParam(), address, port, &error);
  ASSERT_TRUE(static_cast<bool>(retry)) << error.message();
  EXPECT_FALSE(static_cast<bool>(error));
}

TEST_P(HostCreateTest, RepeatedlyReleasesAndRebindsTheSamePort) {
  ENetAddress address {};
  boost::system::error_code error;
  auto host = net::host_create(GetParam(), address, 0, &error);
  if (!host) {
    GTEST_SKIP() << "address family unavailable: " << error.message();
  }
  const auto port = bound_port(*host);
  ASSERT_NE(port, 0);
  for (int attempt = 0; attempt < 20; ++attempt) {
    host.reset();
    host = net::host_create(GetParam(), address, port, &error);
    ASSERT_TRUE(static_cast<bool>(host)) << "attempt " << attempt << ": " << error.message();
  }
}

TEST_P(HostCreateTest, MarksTheControlSocketCloseOnExec) {
  ENetAddress address {};
  auto host = net::host_create(GetParam(), address, 0);
  if (!host) {
    GTEST_SKIP() << "address family unavailable";
  }
  const int flags = fcntl(host->socket, F_GETFD);
  ASSERT_NE(flags, -1);
  EXPECT_NE(flags & FD_CLOEXEC, 0);
}

TEST_P(HostCreateTest, VideoAndAudioPortsAreReleasedWhileAnExecutedHelperLives) {
  namespace ip = boost::asio::ip;
  boost::asio::io_context io;
  ip::udp::socket video(io);
  ip::udp::socket audio(io);
  const auto protocol = GetParam() == net::IPV4 ? ip::udp::v4() : ip::udp::v6();
  std::array<ip::udp::socket *, 2> sockets {&video, &audio};
  std::array<std::uint16_t, 2> ports {};
  boost::system::error_code error;
  for (std::size_t i = 0; i < sockets.size(); ++i) {
    sockets[i]->open(protocol, error);
    if (error) {
      GTEST_SKIP() << "address family unavailable: " << error.message();
    }
    ASSERT_TRUE(net::prevent_socket_inheritance(sockets[i]->native_handle(), error)) << error.message();
    sockets[i]->bind(ip::udp::endpoint(protocol, 0), error);
    ASSERT_FALSE(static_cast<bool>(error)) << error.message();
    ports[i] = sockets[i]->local_endpoint().port();
    EXPECT_NE(fcntl(sockets[i]->native_handle(), F_GETFD) & FD_CLOEXEC, 0);
  }

  test::executed_helper_t helper;
  ASSERT_EQ(helper.start(), 0);
  ASSERT_TRUE(helper.running());

  video.close();
  audio.close();
  for (auto port : ports) {
    ip::udp::socket retry(io);
    retry.open(protocol, error);
    ASSERT_FALSE(static_cast<bool>(error)) << error.message();
    retry.bind(ip::udp::endpoint(protocol, port), error);
    EXPECT_FALSE(static_cast<bool>(error)) << "port " << port << ": " << error.message();
  }
  EXPECT_TRUE(helper.running()) << "executed helper exited during the port checks";
}

TEST_P(HostCreateTest, AnExecutedHelperDoesNotKeepTheControlPortAlive) {
  ENetAddress address {};
  auto host = net::host_create(GetParam(), address, 0);
  if (!host) {
    GTEST_SKIP() << "address family unavailable";
  }
  const auto port = bound_port(*host);
  ASSERT_NE(port, 0);

  test::executed_helper_t helper;
  ASSERT_EQ(helper.start(), 0);
  ASSERT_TRUE(helper.running());

  // The helper is still alive, but releasing Hermes' host must free the port.
  host.reset();
  boost::system::error_code error;
  auto retry = net::host_create(GetParam(), address, port, &error);
  EXPECT_TRUE(static_cast<bool>(retry)) << error.message();
  EXPECT_TRUE(helper.running()) << "executed helper exited during the control port check";
}

TEST_P(HostCreateTest, ExecutedHelperWithAnInheritedControlSocketStillHoldsThePort) {
  ENetAddress address {};
  auto host = net::host_create(GetParam(), address, 0);
  if (!host) {
    GTEST_SKIP() << "address family unavailable";
  }
  const auto port = bound_port(*host);
  ASSERT_NE(port, 0);
  const int flags = fcntl(host->socket, F_GETFD);
  ASSERT_NE(flags, -1);
  // Negative control: the exec acknowledgement must not hide a real leak.
  ASSERT_EQ(fcntl(host->socket, F_SETFD, flags & ~FD_CLOEXEC), 0);
  test::executed_helper_t helper;
  ASSERT_EQ(helper.start(), 0);
  ASSERT_TRUE(helper.running());
  host.reset();
  boost::system::error_code error;
  auto retry = net::host_create(GetParam(), address, port, &error);
  EXPECT_FALSE(static_cast<bool>(retry));
  EXPECT_EQ(error, boost::asio::error::address_in_use);
}

TEST(NetworkStartupRollbackTest, FailedSharedInitializationReleasesAnAcquiredPort) {
  struct context_t {
    net::host_t host;
  };

  ENetAddress address {};
  std::uint16_t port = 0;
  bool acquired = false;
  bool fail = true;
  int shutdowns = 0;
  auto shared = safe::make_shared<context_t>([&](context_t &context) {
    context.host = net::host_create(net::IPV4, address, port);
    if (!context.host) {
      return -1;
    }
    acquired = true;
    port = bound_port(*context.host);
    return fail ? -1 : 0;
  },
                                             [&](context_t &) {
                                               ++shutdowns;
                                             });

  auto failed = shared.ref();
  ASSERT_TRUE(acquired);
  ASSERT_NE(port, 0);
  EXPECT_FALSE(static_cast<bool>(failed));
  EXPECT_EQ(shutdowns, 0);  // Full shutdown requires a completed startup.
  EXPECT_TRUE(net::udp_port_available(net::IPV4, port));

  fail = false;
  auto retry = shared.ref();
  ASSERT_TRUE(static_cast<bool>(retry));
  auto second_reference = retry;
  retry.release();
  EXPECT_FALSE(net::udp_port_available(net::IPV4, port));
  EXPECT_EQ(shutdowns, 0);
  second_reference.release();
  EXPECT_TRUE(net::udp_port_available(net::IPV4, port));
  EXPECT_EQ(shutdowns, 1);
}

namespace {
  net::interface_address_t interface_address(const std::string &address, unsigned prefix) {
    return {net::to_raw_address(boost::asio::ip::make_address(address)), prefix};
  }
}  // namespace

TEST(NetworkFromAddress, AnAddressOnTheHostsSubnetIsLan) {
  // Hestia RS streams to an IPv6 global address of the home network as LAN;
  // the host must agree, or it picks the WAN encryption mode and the Web UI
  // turns the client away.
  const std::vector links {interface_address("2001:db8:1:2::10", 64), interface_address("203.0.113.10", 24)};
  EXPECT_EQ(net::from_address("2001:db8:1:2::99", links), net::LAN);
  EXPECT_EQ(net::from_address("203.0.113.200", links), net::LAN);
  EXPECT_EQ(net::from_address("::ffff:203.0.113.201", links), net::LAN);
  EXPECT_EQ(net::from_address("2001:db8:1:3::99", links), net::WAN);
  EXPECT_EQ(net::from_address("198.51.100.1", links), net::WAN);
}

TEST(NetworkFromAddress, TheFixedRangesDoNotDependOnTheInterfaces) {
  const std::vector<net::interface_address_t> none;
  EXPECT_EQ(net::from_address("127.0.0.1", none), net::PC);
  EXPECT_EQ(net::from_address("::1", none), net::PC);
  EXPECT_EQ(net::from_address("192.168.1.5", none), net::LAN);
  EXPECT_EQ(net::from_address("fd00::5", none), net::LAN);
  EXPECT_EQ(net::from_address("fe80::5", none), net::LAN);
  EXPECT_EQ(net::from_address("2001:db8::5", none), net::WAN);
}

TEST(NetworkFromAddress, RangesAloneIgnoreTheHostsSubnets) {
  // UPnP asks whether a router's external address is private; sharing a
  // subnet with this host does not make it so.
  EXPECT_EQ(net::from_address_ranges("10.1.2.3"), net::LAN);
  EXPECT_EQ(net::from_address_ranges("203.0.113.200"), net::WAN);
}

TEST(NetworkFromAddress, RawAddressesKeepTheLinkLocalScope) {
  const auto raw = net::to_raw_address(boost::asio::ip::make_address("fe80::1%7"));
  EXPECT_TRUE(raw.v6);
  EXPECT_EQ(raw.scope, 7u);
  const auto mapped = net::to_raw_address(boost::asio::ip::make_address("::ffff:192.0.2.7"));
  EXPECT_FALSE(mapped.v6);
  EXPECT_EQ(mapped.bytes[0], 192);
  EXPECT_EQ(mapped.bytes[3], 7);
}
