// SPDX-License-Identifier: AGPL-3.0-only
// pb.engine: boundary between the native C++26 UI shell and the Chromium engine.
// Stage 1a M0 provides a stub implementation; M3 connects Chromium/CEF OSR.
export module pb.engine;

import std;
import pb.core;

export namespace pb::engine {

struct viewport_size {
  int width = 0;
  int height = 0;
  float scale = 1.0f;
  friend constexpr bool operator==(viewport_size, viewport_size) = default;
};

struct stub_backend {
  viewport_size last_size{};
  std::string active_url;

  void resize(viewport_size size) noexcept { last_size = size; }
  void navigate(tab_id, std::string_view url) { active_url = std::string(url); }
  [[nodiscard]] static constexpr std::string_view backend_name() noexcept {
    return "stub (Stage 1a M0)";
  }
};

} // namespace pb::engine
