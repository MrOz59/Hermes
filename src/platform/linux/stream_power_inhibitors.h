/**
 * @file src/platform/linux/stream_power_inhibitors.h
 * @brief Linux power protection during active streams.
 */
#pragma once

namespace platf {
  struct stream_power_inhibitor_status_t {
    bool supported;
    bool sleep_idle;
    bool shutdown;
  };

  void set_stream_power_inhibitors(bool sleep_idle, bool shutdown);
  stream_power_inhibitor_status_t stream_power_inhibitor_status();
}  // namespace platf
