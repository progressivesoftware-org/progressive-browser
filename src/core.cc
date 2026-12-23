// SPDX-License-Identifier: AGPL-3.0-only
// pb.core: typed browser model independent of any UI era or engine backend.
export module pb.core;

import std;

export namespace pb {

enum class ui_era {
  proton,
  nova,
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

enum class sidebar_panel {
  none,
  bookmarks,
  history,
};

enum class context_menu_kind {
  none,
  tab,
  page,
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
  std::uint64_t last_context_menu_rev = 0;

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

struct history_entry {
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

struct context_menu_state {
  context_menu_kind kind = context_menu_kind::none;
  float x = 0.0f;
  float y = 0.0f;
  tab_id target_tab{};
  std::string link_url;
  std::string selection;
  bool is_editable = false;

  [[nodiscard]] bool open() const noexcept {
    return kind != context_menu_kind::none;
  }
};

struct browser_state {
  ui_era era = ui_era::proton;
  color_scheme scheme = color_scheme::dark;
  ui_density density = ui_density::normal;

  std::vector<tab> tabs;
  tab_id active_tab{};
  std::uint64_t next_tab_id = 1;
  int tab_scroll_offset = 0;
  std::vector<tab> recently_closed;

  std::vector<bookmark_item> bookmarks;
  std::vector<history_entry> history_log;

  bool show_bookmarks_bar = true;
  bool vertical_tabs = false;
  bool sidebar_open = false;
  bool sidebar_expanded = true;
  sidebar_panel active_sidebar_panel = sidebar_panel::none;

  bool app_menu_open = false;
  bool urlbar_open = false;
  std::string urlbar_query;
  std::optional<tab_id> forced_preview_tab;
  context_menu_state context_menu{};
  find_state find{};
  std::string status_text;

  [[nodiscard]] const tab *find_tab(tab_id id) const noexcept {
    for (const tab &one : tabs)
      if (one.id == id)
        return &one;
    return nullptr;
  }

  [[nodiscard]] tab *find_tab(tab_id id) noexcept {
    for (tab &one : tabs)
      if (one.id == id)
        return &one;
    return nullptr;
  }

  [[nodiscard]] const tab *current_tab() const noexcept {
    if (const tab *found = find_tab(active_tab))
      return found;
    return tabs.empty() ? nullptr : &tabs.front();
  }

  [[nodiscard]] tab *current_tab() noexcept {
    if (tab *found = find_tab(active_tab))
      return found;
    return tabs.empty() ? nullptr : &tabs.front();
  }
};

[[nodiscard]] constexpr std::string_view era_name(ui_era era) noexcept {
  switch (era) {
  case ui_era::proton:
    return "Proton (Firefox 136+)";
  case ui_era::nova:
    return "Nova (Firefox 2026)";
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
  static constexpr std::array<entry, 4> table{{
      {"proton", ui_era::proton},
      {"nova", ui_era::nova},
      {"photon", ui_era::photon},
      {"australis", ui_era::australis},
  }};
  for (const entry &one : table)
    if (one.key == text)
      return one.value;
  return std::nullopt;
}

// Splits a URL into (scheme_prefix, host, rest) for Firefox-style domain emphasis.
struct url_parts {
  std::string_view prefix;
  std::string_view host;
  std::string_view suffix;
};

[[nodiscard]] constexpr url_parts split_url_domain(std::string_view url) noexcept {
  const std::size_t sep = url.find("://");
  if (sep == std::string_view::npos)
    return {{}, url, {}};
  const std::size_t host_start = sep + 3;
  std::size_t host_end = url.find_first_of("/?#", host_start);
  if (host_end == std::string_view::npos)
    host_end = url.size();
  return {url.substr(0, host_start), url.substr(host_start, host_end - host_start),
          url.substr(host_end)};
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
          .url = "https://example.com",
          .history = {"https://example.com"},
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
  state.history_log = {
      {"Progressive Browser — GitHub", "https://github.com/progressivesoftware-org/progressive-browser"},
      {"Example Domain", "https://example.com"},
      {"ungoogled-chromium", "https://github.com/ungoogled-software/ungoogled-chromium"},
      {"j4niwzis/mux", "https://github.com/j4niwzis/mux"},
  };
  state.status_text = "https://github.com/progressivesoftware-org/progressive-browser";
  return state;
}

} // namespace pb
