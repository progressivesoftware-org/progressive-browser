// SPDX-License-Identifier: AGPL-3.0-only
// pb.app.program: owns browser state, drains typed UI requests, and drives the
// skiff window scene between frames.
export module pb.app.program;

import std;
import splice;
import skiff.scene;
import pb.core;
import pb.requests;
import pb.engine;
import pb.ui;

export namespace pb::app {

using window_scene = skiff::scene::Scene<ui::browser_window>;

struct launch_options {
  ui_era era = ui_era::proton;
  color_scheme scheme = color_scheme::dark;
  ui_density density = ui_density::normal;
  int width = 1280;
  int height = 800;
  bool force_software = false;
  bool open_menu = false;
  bool open_find = false;
  bool open_sidebar = false;
  std::string initial_url;
};

struct program {
  browser_state state;
  requests queue;
  engine::stub_backend engine;
  window_scene scene{std::in_place};
  skiff::scene::detail::PlainPaint paint;
  float initial_width = 1280.0f;
  float initial_height = 800.0f;

  explicit program(const launch_options &opts)
      : state(initial_state()),
        initial_width(static_cast<float>(opts.width)),
        initial_height(static_cast<float>(opts.height)) {
    state.era = opts.era;
    state.scheme = opts.scheme;
    state.density = opts.density;
    state.app_menu_open = opts.open_menu;
    state.find.open = opts.open_find;
    state.sidebar_open = opts.open_sidebar;
    if (!opts.initial_url.empty()) {
      if (tab *active = state.current_tab()) {
        active->url = opts.initial_url;
        active->title = opts.initial_url;
        active->history = {opts.initial_url};
        active->history_index = 0;
      }
    }
    if (const tab *active = state.current_tab())
      engine.navigate(active->id, active->url);
  }

  [[nodiscard]] window_scene &window() noexcept { return scene; }
  [[nodiscard]] skiff::scene::detail::PlainPaint &painting() noexcept {
    return paint;
  }

  void navigate_active(std::string target) {
    if (target.empty())
      return;
    if (tab *active = state.current_tab()) {
      if (target.find("://") == std::string::npos &&
          !target.starts_with("about:"))
        target = "https://" + target;
      if (active->history_index + 1 < active->history.size())
        active->history.resize(active->history_index + 1);
      active->history.push_back(target);
      active->history_index = active->history.size() - 1;
      active->url = target;
      active->title = target;
      active->secure =
          target.starts_with("https://") || target.starts_with("about:");
      state.status_text = target;
      state.app_menu_open = false;
      engine.navigate(active->id, active->url);
    }
  }

  void apply_request(const request &one) {
    spl::visit(
        spl::overloaded{
            [&](const select_tab &r) {
              state.active_tab = r.id;
              state.app_menu_open = false;
              if (const tab *active = state.current_tab()) {
                state.status_text = active->url;
                engine.navigate(active->id, active->url);
              }
            },
            [&](const new_tab &r) {
              const tab_id id{state.next_tab_id++};
              const std::string target = r.url.empty() ? "about:newtab" : r.url;
              state.tabs.push_back(tab{.id = id,
                                       .title = r.url.empty() ? "New Tab" : target,
                                       .url = target,
                                       .history = {target},
                                       .history_index = 0,
                                       .secure = true});
              state.active_tab = id;
              state.status_text = target;
              state.app_menu_open = false;
              engine.navigate(id, target);
            },
            [&](const close_tab &r) {
              if (state.tabs.size() <= 1)
                return;
              std::size_t removed = state.tabs.size();
              for (std::size_t i = 0; i < state.tabs.size(); ++i) {
                if (state.tabs[i].id == r.id) {
                  removed = i;
                  state.tabs.erase(state.tabs.begin() +
                                   static_cast<std::ptrdiff_t>(i));
                  break;
                }
              }
              if (removed < state.tabs.size() && state.active_tab == r.id)
                state.active_tab = state.tabs[removed].id;
              else if (state.active_tab == r.id)
                state.active_tab = state.tabs.back().id;
            },
            [&](const go_back &) {
              if (tab *active = state.current_tab();
                  active && active->can_go_back()) {
                --active->history_index;
                active->url = active->history[active->history_index];
                active->title = active->url;
                state.status_text = active->url;
                engine.navigate(active->id, active->url);
              }
            },
            [&](const go_forward &) {
              if (tab *active = state.current_tab();
                  active && active->can_go_forward()) {
                ++active->history_index;
                active->url = active->history[active->history_index];
                active->title = active->url;
                state.status_text = active->url;
                engine.navigate(active->id, active->url);
              }
            },
            [&](const reload_tab &) {
              if (const tab *active = state.current_tab())
                engine.navigate(active->id, active->url);
            },
            [&](const navigate &r) { navigate_active(r.input); },
            [&](const search_submit &r) {
              if (!r.query.empty())
                navigate_active("https://duckduckgo.com/?q=" + r.query);
            },
            [&](const toggle_bookmark &) {
              if (tab *active = state.current_tab())
                active->bookmarked = !active->bookmarked;
            },
            [&](const toggle_bookmarks_bar &) {
              state.show_bookmarks_bar = !state.show_bookmarks_bar;
              state.app_menu_open = false;
            },
            [&](const toggle_sidebar &) {
              state.sidebar_open = !state.sidebar_open;
              state.app_menu_open = false;
            },
            [&](const toggle_app_menu &) {
              state.app_menu_open = !state.app_menu_open;
            },
            [&](const toggle_find &) {
              state.find.open = !state.find.open;
              state.app_menu_open = false;
            },
            [&](const close_find &) { state.find.open = false; },
            [&](const find_query_submit &r) {
              state.find.query = r.query;
              state.find.current_match = r.query.empty() ? 0 : 1;
              state.find.total_matches = r.query.empty() ? 0 : 1;
            },
            [&](const find_step &r) {
              if (state.find.total_matches <= 0)
                return;
              if (r.forward)
                state.find.current_match =
                    (state.find.current_match % state.find.total_matches) + 1;
              else
                state.find.current_match =
                    state.find.current_match > 1 ? state.find.current_match - 1
                                                 : state.find.total_matches;
            },
            [&](const toggle_find_opt &r) {
              switch (r.opt) {
              case find_option::highlight_all:
                state.find.highlight_all = !state.find.highlight_all;
                break;
              case find_option::match_case:
                state.find.match_case = !state.find.match_case;
                break;
              case find_option::match_diacritics:
                state.find.match_diacritics = !state.find.match_diacritics;
                break;
              case find_option::whole_words:
                state.find.whole_words = !state.find.whole_words;
                break;
              }
            },
            [&](const close_popups &) { state.app_menu_open = false; },
            [&](const set_era &r) {
              state.era = r.era;
              state.app_menu_open = false;
            },
            [&](const toggle_scheme &) {
              state.scheme = state.scheme == color_scheme::dark
                                 ? color_scheme::light
                                 : color_scheme::dark;
              state.app_menu_open = false;
            },
            [&](const zoom_change &r) {
              if (tab *active = state.current_tab()) {
                active->zoom_percent =
                    r.delta == 0 ? 100
                                 : std::clamp(active->zoom_percent + r.delta,
                                              30, 300);
              }
            },
        },
        one);
  }

  void before_frame() {
    for (const request &one : queue.drain())
      apply_request(one);
    const auto &bounds = scene.root().fState.fBounds;
    const float w = bounds.width() > 1.0f ? bounds.width() : initial_width;
    const float h = bounds.height() > 1.0f ? bounds.height() : initial_height;
    scene.root().sync(state, w, h, &queue);
  }
};

} // namespace pb::app
