/**
 * @file src/network.h
 * @brief Declarations for networking related functions.
 */
#pragma once

// standard includes
#include <span>
#include <tuple>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <enet/enet.h>

// local includes
#include "network_link.h"
#include "utility.h"

namespace net {
  void free_host(ENetHost *host);

  /**
   * @brief Map a specified port based on the base port.
   * @param port The port to map as a difference from the base port.
   * @return The mapped port number.
   * @examples
   * std::uint16_t mapped_port = net::map_port(1);
   * @examples_end
   * @todo Ensure port is not already in use by another application.
   */
  std::uint16_t map_port(int port);

  using host_t = util::safe_ptr<ENetHost, free_host>;
  using peer_t = ENetPeer *;
  using packet_t = util::safe_ptr<ENetPacket, enet_packet_destroy>;

  enum net_e : int {
    PC,  ///< PC
    LAN,  ///< LAN
    WAN  ///< WAN
  };

  enum af_e : int {
    IPV4,  ///< IPv4 only
    BOTH  ///< IPv4 and IPv6
  };

  // Call after opening the socket and before binding its wildcard address.
  void configure_listener(af_e af, boost::asio::ip::udp::socket::native_handle_type socket, boost::system::error_code &ec);

  net_e from_enum_string(const std::string_view &view);
  std::string_view to_enum_string(net_e net);

  /**
   * @brief Classify the network an address belongs to.
   * @details PC for loopback, LAN for the private, shared and link-local ranges
   * and for any address on a subnet this host is attached to (an IPv6 global
   * address of the home network, for one), WAN otherwise.
   * @param view The address.
   * @return The network type.
   */
  net_e from_address(const std::string_view &view);

  /** Apply WAN approval to the peer of a certificate-authenticated client. */
  bool paired_client_origin_allowed(bool allow_direct_internet, const boost::asio::ip::address &peer);

  /**
   * @brief Classify an address against the given interface subnets.
   * @details from_address() with the subnets passed in instead of read from
   * the host's interfaces.
   * @param view The address.
   * @param links The host's interface addresses and their prefixes.
   * @return The network type.
   */
  net_e from_address(const std::string_view &view, std::span<const interface_address_t> links);

  /**
   * @brief Classify an address by the fixed ranges alone.
   * @details PC or LAN only for loopback and the private, shared and link-local
   * ranges, whatever this host is attached to. For questions about an address
   * itself, such as whether a router's external address is private.
   * @param view The address.
   * @return The network type.
   */
  net_e from_address_ranges(const std::string_view &view);

  /**
   * @brief The addresses of every interface that is up, loopback aside, with their prefix lengths.
   * @return The addresses; empty when they cannot be listed, so nothing counts as on-link.
   */
  std::vector<interface_address_t> interface_addresses();

  /**
   * @brief The raw bytes of an address, IPv4-mapped IPv6 as IPv4, the IPv6 scope kept.
   * @param address The address.
   * @return The raw address.
   */
  raw_address_t to_raw_address(const boost::asio::ip::address &address);

  // Optional error output describes initialization/socket failures without
  // assuming that every ENet failure is a port conflict. Cleared on success.
  host_t host_create(af_e af, ENetAddress &addr, std::uint16_t port, boost::system::error_code *error = nullptr);

  // Apply to every streaming socket, including the Asio video/audio sockets.
  bool prevent_socket_inheritance(boost::asio::ip::udp::socket::native_handle_type socket, boost::system::error_code &error);

  /**
   * @brief Whether a UDP port can still be bound on this host.
   *
   * The streaming ports are only bound when a session starts, so a port another
   * program has taken is invisible until someone tries to play - at which point
   * the stream fails for a reason that is nowhere near where it is felt. This
   * answers the question ahead of time, by doing exactly what the stream will
   * do: bind the wildcard address on the same address family.
   *
   * @return false when the bind fails, which is what "in use" looks like from
   *         here; a port Hermes itself is already streaming on answers false
   *         too, so callers should ask only when nothing is streaming.
   */
  bool udp_port_available(af_e af, std::uint16_t port);

  /**
   * @brief Get the address family enum value from a string.
   * @param view The config option value.
   * @return The address family enum value.
   */
  af_e af_from_enum_string(const std::string_view &view);

  /**
   * @brief Get the wildcard binding address for a given address family.
   * @param af Address family.
   * @return Normalized address.
   */
  std::string_view af_to_any_address_string(af_e af);

  /**
   * @brief Convert an address to a normalized form.
   * @details Normalization converts IPv4-mapped IPv6 addresses into IPv4 addresses.
   * @param address The address to normalize.
   * @return Normalized address.
   */
  boost::asio::ip::address normalize_address(boost::asio::ip::address address);

  /**
   * @brief Get the given address in normalized string form.
   * @details Normalization converts IPv4-mapped IPv6 addresses into IPv4 addresses.
   * @param address The address to normalize.
   * @return Normalized address in string form.
   */
  std::string addr_to_normalized_string(boost::asio::ip::address address);

  /**
   * @brief Get the given address in a normalized form for the host portion of a URL.
   * @details Normalization converts IPv4-mapped IPv6 addresses into IPv4 addresses.
   * @param address The address to normalize and escape.
   * @return Normalized address in URL-escaped string.
   */
  std::string addr_to_url_escaped_string(boost::asio::ip::address address);

  /**
   * @brief Get the encryption mode for the given remote endpoint address.
   * @param address The address used to look up the desired encryption mode.
   * @return The WAN or LAN encryption mode, based on the provided address.
   */
  int encryption_mode_for_address(boost::asio::ip::address address);

  // Empty when the host policy permits the media requested in RTSP ANNOUNCE.
  std::string_view media_encryption_rejection(int mode, bool encrypted_video, bool encrypted_audio);

  /**
   * @brief Returns a string for use as the instance name for mDNS.
   * @param hostname The hostname to use for instance name generation.
   * @return Hostname-based instance name or "Hermes" if hostname is invalid.
   */
  std::string mdns_instance_name(const std::string_view &hostname);
}  // namespace net
