/**
 * @file src/platform/linux/stream_power_inhibitors.cpp
 * @brief Manage logind inhibitor descriptors for active streams.
 */
#include "stream_power_inhibitors.h"

#include <mutex>

#include "src/logging.h"

#ifdef HERMES_BUILD_SDBUS
  #include <array>
  #include <cerrno>
  #include <chrono>
  #include <condition_variable>
  #include <cstdint>
  #include <cstring>
  #include <fcntl.h>
  #include <memory>
  #include <poll.h>
  #include <string>
  #include <system_error>
  #include <systemd/sd-bus.h>
  #include <thread>
  #include <unistd.h>
#endif

namespace platf {
#ifdef HERMES_BUILD_SDBUS
  namespace {
    using namespace std::chrono_literals;

    struct acquisition_t {
      int fd = -1;
      std::string error;
    };

    acquisition_t acquire_inhibitor(const char *what) {
      sd_bus *raw_bus = nullptr;
      const int opened = sd_bus_open_system(&raw_bus);
      if (opened < 0) {
        return {-1, std::strerror(-opened)};
      }
      const std::unique_ptr<sd_bus, decltype(&sd_bus_unref)> bus {raw_bus, sd_bus_unref};
      sd_bus_set_method_call_timeout(bus.get(), 1'000'000);
      sd_bus_set_allow_interactive_authorization(bus.get(), false);

      sd_bus_error error = SD_BUS_ERROR_NULL;
      sd_bus_message *raw_reply = nullptr;
      int status = sd_bus_call_method(
        bus.get(), "org.freedesktop.login1", "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager", "Inhibit", &error, &raw_reply,
        "ssss", what, "Hermes", "Remote streaming session active", "block"
      );
      const std::unique_ptr<sd_bus_message, decltype(&sd_bus_message_unref)> reply {raw_reply, sd_bus_message_unref};
      acquisition_t result;
      if (status >= 0) {
        int borrowed_fd = -1;
        status = sd_bus_message_read(reply.get(), "h", &borrowed_fd);
        if (status > 0) {
          // The reply owns the original descriptor. Keep a close-on-exec
          // copy so games cannot retain the inhibitor after Hermes releases it.
          result.fd = fcntl(borrowed_fd, F_DUPFD_CLOEXEC, 3);
          status = result.fd < 0 ? -errno : 0;
        } else if (status == 0) {
          status = -EBADMSG;
        }
      }
      if (status < 0) {
        result.error = error.message ? error.message : std::strerror(-status);
      }
      sd_bus_error_free(&error);
      return result;
    }

    struct inhibitor_t {
      const char *what;
      bool wanted = false;
      int fd = -1;
      bool warned = false;

      void release() {
        if (fd >= 0) {
          close(fd);
          fd = -1;
        }
      }

      bool active() const {
        if (fd < 0) {
          return false;
        }
        // logind supplies the write end of a FIFO. If its reader is gone,
        // the inhibitor can be reacquired when logind becomes available.
        pollfd check {fd, 0, 0};
        return poll(&check, 1, 0) <= 0;
      }
    };

    class stream_power_inhibitors_t {
    public:
      ~stream_power_inhibitors_t() {
        {
          std::lock_guard lock {mutex_};
          stopping_ = true;
          for (auto &inhibitor : inhibitors_) {
            inhibitor.release();
          }
        }
        changed_.notify_one();
        if (worker_.joinable()) {
          worker_.join();
        }
      }

      void set(bool sleep_idle, bool shutdown) {
        std::lock_guard lock {mutex_};
        if (inhibitors_[0].wanted != sleep_idle || inhibitors_[1].wanted != shutdown) {
          ++generation_;
          const std::array wanted {sleep_idle, shutdown};
          for (std::size_t i = 0; i < inhibitors_.size(); ++i) {
            auto &inhibitor = inhibitors_[i];
            inhibitor.wanted = wanted[i];
            if (!inhibitor.wanted) {
              inhibitor.release();
              inhibitor.warned = false;
            }
          }
          changed_.notify_one();
        }
        if ((sleep_idle || shutdown) && !worker_.joinable()) {
          try {
            worker_ = std::thread {[this] { run(); }};
          } catch (const std::system_error &error) {
            BOOST_LOG(warning) << "Could not start the streaming power inhibitor worker: " << error.what();
          }
        }
      }

      stream_power_inhibitor_status_t status() {
        std::lock_guard lock {mutex_};
        return {true, inhibitors_[0].active(), inhibitors_[1].active()};
      }

    private:
      void run() {
        std::unique_lock lock {mutex_};
        while (!stopping_) {
          const auto generation = generation_;
          const auto changed = [&] {
            return stopping_ || generation != generation_;
          };
          if (!inhibitors_[0].wanted && !inhibitors_[1].wanted) {
            changed_.wait(lock, changed);
            continue;
          }

          for (auto &inhibitor : inhibitors_) {
            if (!inhibitor.wanted || inhibitor.active()) {
              continue;
            }
            inhibitor.release();
            lock.unlock();
            auto result = acquire_inhibitor(inhibitor.what);
            lock.lock();
            // Stream teardown can run while logind is handling Inhibit.
            if (changed()) {
              if (result.fd >= 0) {
                close(result.fd);
              }
              break;
            }
            inhibitor.fd = result.fd;
            if (result.fd >= 0) {
              inhibitor.warned = false;
              BOOST_LOG(info) << "Inhibited systemd-logind " << inhibitor.what << " during streaming.";
            } else if (!inhibitor.warned) {
              inhibitor.warned = true;
              BOOST_LOG(warning) << "Could not inhibit systemd-logind " << inhibitor.what
                                 << " during streaming: " << result.error;
            }
          }
          changed_.wait_for(lock, 5s, changed);
        }
      }

      std::mutex mutex_;
      std::condition_variable changed_;
      std::array<inhibitor_t, 2> inhibitors_ {{{"sleep:idle"}, {"shutdown"}}};
      std::uint64_t generation_ = 0;
      bool stopping_ = false;
      std::thread worker_;
    };

    stream_power_inhibitors_t &power_inhibitors() {
      static stream_power_inhibitors_t inhibitors;
      return inhibitors;
    }
  }  // namespace
#endif

  void set_stream_power_inhibitors(bool sleep_idle, bool shutdown) {
#ifdef HERMES_BUILD_SDBUS
    power_inhibitors().set(sleep_idle, shutdown);
#else
    if (sleep_idle || shutdown) {
      static std::once_flag warned;
      std::call_once(warned, [] {
        BOOST_LOG(warning) << "Streaming power inhibition requires a Hermes build with libsystemd support.";
      });
    }
#endif
  }

  stream_power_inhibitor_status_t stream_power_inhibitor_status() {
#ifdef HERMES_BUILD_SDBUS
    return power_inhibitors().status();
#else
    return {false, false, false};
#endif
  }
}  // namespace platf
