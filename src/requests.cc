// SPDX-License-Identifier: AGPL-3.0-only
// pb.requests: typed UI actions queued by controls and drained between frames.
export module pb.requests;

import std;
import splice;
import pb.core;

export namespace pb {

struct select_tab {
  tab_id id{};
};
struct new_tab {
  std::string url;
};
struct close_tab {
  tab_id id{};
};
struct pin_tab {
  tab_id id{};
};
struct duplicate_tab {
  tab_id id{};
};
struct move_tab {
  tab_id id{};
  int delta = 0; // -1 left/up, +1 right/down
};
struct close_other_tabs {
  tab_id keep_id{};
};
struct reopen_closed_tab {};
struct cycle_tab {
  int delta = 1;
};
struct scroll_tabs {
  int delta = 0;
};
struct go_back {};
struct go_forward {};
struct reload_tab {};
struct stop_load {};
struct navigate {
  std::string input;
};
struct search_submit {
  std::string query;
};
struct toggle_bookmark {};
struct toggle_bookmarks_bar {};
struct toggle_sidebar {};
struct toggle_sidebar_expand {};
struct toggle_vertical_tabs {};
struct set_sidebar_panel {
  sidebar_panel panel = sidebar_panel::none;
};
struct toggle_app_menu {};
struct open_urlbar {};
struct close_urlbar {};
struct open_tab_context_menu {
  tab_id id{};
  float x = 0.0f;
  float y = 0.0f;
};
struct open_page_context_menu {
  float x = 0.0f;
  float y = 0.0f;
  std::string link_url;
  std::string selection;
  bool is_editable = false;
};
struct copy_text {
  std::string text;
};
struct page_copy {};
struct page_paste {};
struct page_select_all {};
struct toggle_find {};
struct close_find {};
struct find_query_submit {
  std::string query;
};
struct find_step {
  bool forward = true;
};
struct toggle_find_opt {
  find_option opt = find_option::highlight_all;
};
struct close_popups {};
struct set_era {
  ui_era era = ui_era::proton;
};
struct toggle_scheme {};
struct zoom_change {
  int delta = 0; // 0 resets to 100%
};
struct window_minimize {};
struct window_maximize {};
struct window_close {};

using request = spl::variant<
    select_tab,
    new_tab,
    close_tab,
    pin_tab,
    duplicate_tab,
    move_tab,
    close_other_tabs,
    reopen_closed_tab,
    cycle_tab,
    scroll_tabs,
    go_back,
    go_forward,
    reload_tab,
    stop_load,
    navigate,
    search_submit,
    toggle_bookmark,
    toggle_bookmarks_bar,
    toggle_sidebar,
    toggle_sidebar_expand,
    toggle_vertical_tabs,
    set_sidebar_panel,
    toggle_app_menu,
    open_urlbar,
    close_urlbar,
    open_tab_context_menu,
    open_page_context_menu,
    copy_text,
    page_copy,
    page_paste,
    page_select_all,
    toggle_find,
    close_find,
    find_query_submit,
    find_step,
    toggle_find_opt,
    close_popups,
    set_era,
    toggle_scheme,
    zoom_change,
    window_minimize,
    window_maximize,
    window_close>;

class requests {
public:
  void ask(request one) { fQueue.push_back(std::move(one)); }

  [[nodiscard]] std::vector<request> drain() {
    std::vector<request> out;
    out.swap(fQueue);
    return out;
  }

  [[nodiscard]] bool empty() const noexcept { return fQueue.empty(); }

private:
  std::vector<request> fQueue;
};

} // namespace pb
