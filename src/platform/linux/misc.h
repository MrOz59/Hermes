/**
 * @file src/platform/linux/misc.h
 * @brief Miscellaneous declarations for Linux.
 */
#pragma once

// standard includes
#include <unistd.h>
#include <vector>

// local includes
#include "src/utility.h"

KITTY_USING_MOVE_T(file_t, int, -1, {
  if (el >= 0) {
    close(el);
  }
});

enum class window_system_e {
  NONE,  ///< No window system
  X11,  ///< X11
  WAYLAND,  ///< Wayland
};

extern window_system_e window_system;

#ifdef HERMES_BUILD_SDBUS
struct sd_bus;
#endif

namespace platf {
  /**
   * @brief Open a DRM device node without becoming its DRM master.
   * @details The kernel makes whoever opens a primary node (`/dev/dri/cardN`)
   * while no one holds master that device's master. Hermes never sets modes,
   * but a master it holds keeps logind from handing the device back to the
   * compositor when its session becomes active again: switch to a text console
   * during a stream and back, and the compositor is locked out of that GPU
   * until the stream ends. So drop master straight away, as logind and KWin do
   * for the fds they open. The fd is close-on-exec, so launched apps cannot
   * inherit it.
   * @param path The device node.
   * @param flags open(2) flags; O_CLOEXEC is added.
   * @return An owned file descriptor, or -1 with errno set.
   */
  int open_drm_node(const char *path, int flags);

  /**
   * @brief Open the render node of the best GPU to encode a stream on.
   * @details adapter_name when it is set. Otherwise every real GPU is ranked
   * by the video it can encode - AV1, then HEVC Main10, HEVC, H.264 - with
   * more video memory breaking a tie, and the best one wins; for NVENC an
   * NVIDIA GPU comes first. The capture-only Hermes-KMS node never qualifies.
   * @param nvenc Whether the stream encodes with NVENC rather than VAAPI.
   * @return An owned file descriptor, or -1.
   */
  int open_encode_render_node(bool nvenc = false);

  /**
   * @brief Describe the GPU a stream encodes on, for logs and diagnostics:
   * its render node, driver and the name it is sold under, or its PCI id.
   * @param nvenc Whether the stream encodes with NVENC rather than VAAPI.
   * @return For example "/dev/dri/renderD128 (amdgpu, AMD Radeon RX 9070 XT)",
   * or "(amdgpu, AMD 1002:7550)" where the name is unknown, or an
   * empty string when no GPU qualifies.
   */
  std::string encode_gpu_description(bool nvenc = false);

  /**
   * @brief Record the GPU a VAAPI encoder actually opened, from its DRM fd.
   *
   * KMS capture hands the encoder the render node of the GPU the captured
   * display is on, which need not be the one adapter_name names. A negative
   * fd forgets the last one.
   */
  void note_vaapi_encode_gpu(int fd);

  /**
   * @brief The GPU the last VAAPI encoder opened, described as
   * encode_gpu_description() does, or an empty string.
   */
  std::string last_vaapi_encode_gpu();

  /**
   * @brief Describe every GPU render node, as encode_gpu_description() does,
   * the capture-only Hermes-KMS node included and marked as such.
   */
  std::vector<std::string> render_node_descriptions();

#ifdef HERMES_BUILD_SDBUS
  /**
   * @brief Open the desktop's D-Bus user bus.
   *
   * Tries libsystemd's normal discovery first, then the standard systemd user
   * bus socket. The fallback matters because Hermes may carry file
   * capabilities, which make libsystemd hide DBUS_SESSION_BUS_ADDRESS and
   * XDG_RUNTIME_DIR and leave discovery unable to find the bus.
   *
   * @param result Receives the connection; unref it with sd_bus_unref().
   * @return 0 on success, or a negative errno.
   */
  int open_user_bus(sd_bus **result);
#endif

}  // namespace platf

namespace dyn {
  typedef void (*apiproc)(void);

  int load(void *handle, const std::vector<std::tuple<apiproc *, const char *>> &funcs, bool strict = true);
  void *handle(const std::vector<const char *> &libs);

}  // namespace dyn

namespace platf {
  /** Ask the user manager to stop Hermes when Quit was selected inside its service. */
  bool request_user_service_stop();

  /**
   * The systemd user service Hermes runs as (hermes.service, or
   * sunshine.service where a package ships that name). Empty when it is not
   * running as one.
   */
  std::string own_user_service_unit();
}
