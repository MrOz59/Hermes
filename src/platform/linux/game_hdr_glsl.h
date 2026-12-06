#pragma once

#include <string_view>

namespace egl {
  // Called only for PQ BT.2020 inputs with a measured HDR display peak. The
  // shoulder starts at half the target luminance and meets it at the source
  // peak. Scaling all linear RGB components equally preserves their ratios.
  inline constexpr std::string_view game_hdr_glsl = R"GLSL(
precision highp float;
uniform vec2 game_hdr_peaks;

vec3 game_hdr_rgb(vec3 pq) {
  if (game_hdr_peaks.y <= 0.0) {
    return pq;
  }
  const float m1 = 2610.0 / 16384.0;
  const float m2 = 2523.0 / 32.0;
  const float c1 = 3424.0 / 4096.0;
  const float c2 = 2413.0 / 128.0;
  const float c3 = 2392.0 / 128.0;
  vec3 p = pow(clamp(pq, 0.0, 1.0), vec3(1.0 / m2));
  vec3 linear_rgb = pow(max(p - c1, vec3(0.0)) / (c2 - c3 * p), vec3(1.0 / m1));
  float peak = max(max(linear_rgb.r, linear_rgb.g), linear_rgb.b);
  float knee = game_hdr_peaks.y * 0.5;
  if (peak <= knee) {
    return pq;
  }
  float strength = 1.0 / (game_hdr_peaks.y - knee) - 1.0 / (game_hdr_peaks.x - knee);
  float above = peak - knee;
  float mapped = min(game_hdr_peaks.y, knee + above / (1.0 + strength * above));
  vec3 light = pow(linear_rgb * (mapped / peak), vec3(m1));
  return pow((c1 + c2 * light) / (1.0 + c3 * light), vec3(m2));
}
)GLSL";
}  // namespace egl
