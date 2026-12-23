// SPDX-License-Identifier: AGPL-3.0-only
// pb.core: typed browser model independent of any UI era or engine backend.
export module pb.core;

import std;

export namespace pb {

enum class ui_era {
  proton,
  photon,
  australis,
};

enum class color_scheme {
  dark,
  light,
};

enum class ui_density {
  compact,
  normal,
  touch,
};

enum class find_option {
  highlight_all,
  match_case,
  match_diacritics,
  whole_words,
};

struct tab_id {
  std::uint64_t value = 0;
  friend constexpr bool operator==(tab_id, tab_id) = default;
};

struct tab {
  tab_id id{};
  std::string title;
  std::string url;
  std::vector<std::string> history;
  std::size_t history_index = 0;
  bool pinned = false;
  bool loading = false;
  bool secure = true;
  bool bookmarked = false;
  bool engine_can_go_back = false;
  bool engine_can_go_forward = false;
  int zoom_percent = 100;

  [[nodiscard]] bool can_go_back() const noexcept {
    return engine_can_go_back || history_index > 0;
  }
  [[nodiscard]] bool can_go_forward() const noexcept {
    return engine_can_go_forward || history_index + 1 < history.size();
  }
};

struct bookmark_item {
  std::string title;
  std::string url;
};

struct find_state {
  bool open = false;
  std::string query;
  bool highlight_all = false;
  bool match_case = false;
  bool match_diacritics = false;
  bool whole_words = false;
  int current_match = 0;
  int total_matches = 0;
};

struct browser_state {
  ui_era era = ui_era::proton;
  color_scheme scheme = color_scheme::dark;
  ui_density density = ui_density::normal;

  std::vector<tab> tabs;
  tab_id active_tab{};
  std::uint64_t next_tab_id = 1;

  std::vector<bookmark_item> bookmarks;
  bool show_bookmarks_bar = true;
  bool sidebar_open = false;
  bool app_menu_open = false;
  find_state find{};
  std::string status_text;

  [[nodiscard]] const tab *current_tab() const noexcept {
    for (const tab &one : tabs)
      if (one.id == active_tab)
        return &one;
    return tabs.empty() ? nullptr : &tabs.front();
  }

  [[nodiscard]] tab *current_tab() noexcept {
    for (tab &one : tabs)
      if (one.id == active_tab)
        return &one;
    return tabs.empty() ? nullptr : &tabs.front();
  }
};

[[nodiscard]] constexpr std::string_view era_name(ui_era era) noexcept {
  switch (era) {
  case ui_era::proton:
    return "Proton (Firefox 136+)";
  case ui_era::photon:
    return "Photon (Firefox 57-88)";
  case ui_era::australis:
    return "Australis (Firefox 29-56)";
  }
  return "Proton";
}

[[nodiscard]] constexpr std::string_view scheme_name(color_scheme scheme) noexcept {
  switch (scheme) {
  case color_scheme::dark:
    return "Dark";
  case color_scheme::light:
    return "Light";
  }
  return "Dark";
}

[[nodiscard]] constexpr std::string_view density_name(ui_density density) noexcept {
  switch (density) {
  case ui_density::compact:
    return "Compact";
  case ui_density::normal:
    return "Normal";
  case ui_density::touch:
    return "Touch";
  }
  return "Normal";
}

[[nodiscard]] inline std::optional<ui_era> era_of(std::string_view text) noexcept {
  struct entry {
    std::string_view key;
    ui_era value;
  };
  static constexpr std::array<entry, 3> table{{
      {"proton", ui_era::proton},
      {"photon", ui_era::photon},
      {"australis", ui_era::australis},
  }};
  for (const entry &one : table)
    if (one.key == text)
      return one.value;
  return std::nullopt;
}

[[nodiscard]] inline browser_state initial_state() {
  browser_state state;
  state.tabs = {
      tab{.id = {1},
          .title = "Progressive Browser — Stage 1a",
          .url = "https://github.com/progressivesoftware-org/progressive-browser",
          .history = {"https://github.com/progressivesoftware-org/progressive-browser"},
          .history_index = 0,
          .secure = true,
          .bookmarked = true},
      tab{.id = {2},
          .title = "GUI Specification — Multi-Era Firefox",
          .url = "about:progressive",
          .history = {"about:progressive"},
          .history_index = 0,
          .secure = true,
          .bookmarked = false},
      tab{.id = {3},
          .title = "j4niwzis/mux — C++26 Skia Stack",
          .url = "https://github.com/j4niwzis/mux",
          .history = {"https://github.com/j4niwzis/mux"},
          .history_index = 0,
          .secure = true,
          .bookmarked = true},
  };
  state.active_tab = {1};
  state.next_tab_id = 4;
  state.bookmarks = {
      {"Progressive Browser", "https://github.com/progressivesoftware-org/progressive-browser"},
      {"ungoogled-chromium", "https://github.com/ungoogled-software/ungoogled-chromium"},
      {"Cromite", "https://github.com/uazo/cromite"},
      {"mux", "https://github.com/j4niwzis/mux"},
      {"Firefox Source", "https://searchfox.org/mozilla-central/source/browser/themes/shared"},
  };
  state.status_text = "https://github.com/progressivesoftware-org/progressive-browser";
  return state;
}

} // namespace pb
