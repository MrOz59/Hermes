/**
 * @file src/http_listener.h
 * @brief Socket startup for Hermes's Simple-Web-Server listeners.
 */
#pragma once

#include <functional>
#include <memory>
#include <mutex>

#include "network.h"

namespace http {
  template <class Server>
  class listener_t: public Server {
  public:
    using Server::Server;

    void start(net::af_e af, const std::function<void(unsigned short)> &on_ready = {}) {
      namespace asio = boost::asio;
      using asio::ip::tcp;

      {
        std::lock_guard lock(this->start_stop_mutex);
        if (stopping_) {
          return;
        }

        // Simple-Web-Server only exposes a hook after bind. Set the address
        // family policy here, then let it own TLS and the request lifecycle.
        const auto protocol = af == net::IPV4 ? tcp::v4() : tcp::v6();
        this->io_service = std::make_shared<asio::io_context>();
        this->internal_io_service = true;
        this->acceptor = std::make_unique<tcp::acceptor>(*this->io_service);
        this->acceptor->open(protocol);

        boost::system::error_code ec;
        net::configure_listener(af, this->acceptor->native_handle(), ec);
        if (ec) {
          throw boost::system::system_error(ec);
        }
        this->acceptor->set_option(asio::socket_base::reuse_address(this->config.reuse_address));
        this->acceptor->bind(tcp::endpoint(protocol, this->config.port));
        this->after_bind();
        this->acceptor->listen();
        this->accept();
        if (on_ready) {
          const auto port = this->acceptor->local_endpoint().port();
          asio::post(*this->io_service, [on_ready, port] { on_ready(port); });
        }
      }

      this->io_service->run();
    }

    void stop() noexcept {
      {
        std::lock_guard lock(this->start_stop_mutex);
        stopping_ = true;
      }
      Server::stop();
    }

  private:
    bool stopping_ = false;
  };
}  // namespace http
