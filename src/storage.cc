// SPDX-License-Identifier: AGPL-3.0-only
// pb.storage: browser profile persistence (prefs.json, bookmarks.json,
// history.json, session.json) with XDG profile directories, 0700/0600
// permissions, and atomic tmp+rename writes in pure C++26.
export module pb.storage;

import std;
import pb.core;

export namespace pb::storage {

namespace fs = std::filesystem;

namespace detail {

struct json_val {
  enum class kind { null_v, bool_v, int_v, str_v, arr_v, obj_v };
  kind type = kind::null_v;
  bool flag = false;
  std::int64_t num = 0;
  std::string str;
  std::vector<json_val> arr;
  std::vector<std::pair<std::string, json_val>> obj;

  [[nodiscard]] const json_val *get(std::string_view key) const noexcept {
    if (type != kind::obj_v)
      return nullptr;
    for (const auto &[k, v] : obj)
      if (k == key)
        return &v;
    return nullptr;
  }

  [[nodiscard]] std::optional<std::string> as_string() const {
    if (type == kind::str_v)
      return str;
    return std::nullopt;
  }

  [[nodiscard]] std::optional<bool> as_bool() const noexcept {
    if (type == kind::bool_v)
      return flag;
    return std::nullopt;
  }

  [[nodiscard]] std::optional<std::int64_t> as_int() const noexcept {
    if (type == kind::int_v)
      return num;
    return std::nullopt;
  }
};

struct json_parser {
  std::string_view src;
  std::size_t pos = 0;

  void skip_ws() noexcept {
    while (pos < src.size()) {
      const char c = src[pos];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        ++pos;
      else
        break;
    }
  }

  [[nodiscard]] bool parse_string(std::string &out) {
    skip_ws();
    if (pos >= src.size() || src[pos] != '"')
      return false;
    ++pos;
    out.clear();
    while (pos < src.size()) {
      const char c = src[pos++];
      if (c == '"')
        return true;
      if (c == '\\') {
        if (pos >= src.size())
          return false;
        const char e = src[pos++];
        switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (pos + 4 > src.size())
            return false;
          unsigned code = 0;
          const auto [p, ec] =
              std::from_chars(src.data() + pos, src.data() + pos + 4, code, 16);
          if (ec != std::errc{})
            return false;
          pos += 4;
          if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (code >> 6)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          } else {
            out.push_back(static_cast<char>(0xE0u | (code >> 12)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          }
          break;
        }
        default:
          return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  [[nodiscard]] bool parse_value(json_val &out, int depth = 0) {
    if (depth > 32)
      return false;
    skip_ws();
    if (pos >= src.size())
      return false;
    const char c = src[pos];
    if (c == '"') {
      out.type = json_val::kind::str_v;
      return parse_string(out.str);
    }
    if (c == '{') {
      ++pos;
      out.type = json_val::kind::obj_v;
      out.obj.clear();
      skip_ws();
      if (pos < src.size() && src[pos] == '}') {
        ++pos;
        return true;
      }
      while (pos < src.size()) {
        std::string key;
        if (!parse_string(key))
          return false;
        skip_ws();
        if (pos >= src.size() || src[pos] != ':')
          return false;
        ++pos;
        json_val val;
        if (!parse_value(val, depth + 1))
          return false;
        out.obj.emplace_back(std::move(key), std::move(val));
        skip_ws();
        if (pos < src.size() && src[pos] == ',') {
          ++pos;
          continue;
        }
        if (pos < src.size() && src[pos] == '}') {
          ++pos;
          return true;
        }
        return false;
      }
      return false;
    }
    if (c == '[') {
      ++pos;
      out.type = json_val::kind::arr_v;
      out.arr.clear();
      skip_ws();
      if (pos < src.size() && src[pos] == ']') {
        ++pos;
        return true;
      }
      while (pos < src.size()) {
        json_val elem;
        if (!parse_value(elem, depth + 1))
          return false;
        out.arr.push_back(std::move(elem));
        skip_ws();
        if (pos < src.size() && src[pos] == ',') {
          ++pos;
          continue;
        }
        if (pos < src.size() && src[pos] == ']') {
          ++pos;
          return true;
        }
        return false;
      }
      return false;
    }
    if (src.substr(pos).starts_with("true")) {
      pos += 4;
      out.type = json_val::kind::bool_v;
      out.flag = true;
      return true;
    }
    if (src.substr(pos).starts_with("false")) {
      pos += 5;
      out.type = json_val::kind::bool_v;
      out.flag = false;
      return true;
    }
    if (src.substr(pos).starts_with("null")) {
      pos += 4;
      out.type = json_val::kind::null_v;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      std::size_t end = pos;
      if (src[end] == '-')
        ++end;
      while (end < src.size() && src[end] >= '0' && src[end] <= '9')
        ++end;
      std::int64_t val = 0;
      const auto [ptr, ec] =
          std::from_chars(src.data() + pos, src.data() + end, val);
      if (ec != std::errc{})
        return false;
      pos = static_cast<std::size_t>(ptr - src.data());
      out.type = json_val::kind::int_v;
      out.num = val;
      return true;
    }
    return false;
  }
};

[[nodiscard]] inline std::string escape_json(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\b': out += "\\b"; break;
    case '\f': out += "\\f"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20u) {
        static constexpr char hex[] = "0123456789abcdef";
        out += "\\u00";
        out.push_back(hex[(c >> 4) & 0xFu]);
        out.push_back(hex[c & 0xFu]);
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
  }
  out.push_back('"');
  return out;
}

[[nodiscard]] inline std::optional<json_val> read_json_file(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return std::nullopt;
  std::string content((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
  json_parser parser{content};
  json_val root;
  if (!parser.parse_value(root))
    return std::nullopt;
  return root;
}

inline bool write_atomic_file(const fs::path &target, std::string_view data) {
  std::error_code ec;
  fs::create_directories(target.parent_path(), ec);
  fs::permissions(target.parent_path(), fs::perms::owner_all,
                  fs::perm_options::replace, ec);
  fs::path tmp = target;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.flush();
    if (!out)
      return false;
  }
  fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
  fs::rename(tmp, target, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

inline void append_tab_json(std::string &out, const tab &t,
                            std::string_view indent) {
  out += indent;
  out += "{ \"title\": " + escape_json(t.title);
  out += ", \"url\": " + escape_json(t.url);
  out += ", \"pinned\": " + std::string(t.pinned ? "true" : "false");
  out += ", \"zoom_percent\": " + std::to_string(t.zoom_percent);
  out += ", \"container\": " + escape_json(container_key(t.container));
  out += " }";
}

} // namespace detail

[[nodiscard]] inline std::string default_profile_dir() {
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0')
    return (fs::path(xdg) / "progressive-browser" / "default").string();
  if (const char *home = std::getenv("HOME"); home && home[0] != '\0')
    return (fs::path(home) / ".config" / "progressive-browser" / "default")
        .string();
  return "/tmp/progressive-browser-profile";
}

inline bool load_profile(const std::string &dir_str, browser_state &state) {
  if (dir_str.empty())
    return false;
  const fs::path dir(dir_str);
  bool loaded_any = false;

  // 1. prefs.json
  if (const auto root = detail::read_json_file(dir / "prefs.json")) {
    loaded_any = true;
    if (const auto *v = root->get("era"); v && v->as_string()) {
      if (const auto parsed = era_of(*v->as_string()))
        state.era = *parsed;
    }
    if (const auto *v = root->get("scheme"); v && v->as_string()) {
      if (const auto parsed = scheme_of(*v->as_string()))
        state.scheme = *parsed;
    }
    if (const auto *v = root->get("density"); v && v->as_string()) {
      if (const auto parsed = density_of(*v->as_string()))
        state.density = *parsed;
    }
    if (const auto *v = root->get("show_bookmarks_bar"); v && v->as_bool())
      state.show_bookmarks_bar = *v->as_bool();
    if (const auto *v = root->get("vertical_tabs"); v && v->as_bool())
      state.vertical_tabs = *v->as_bool();
    if (const auto *v = root->get("sidebar_expanded"); v && v->as_bool())
      state.sidebar_expanded = *v->as_bool();
    if (const auto *v = root->get("restore_session"); v && v->as_bool())
      state.prefs.restore_session = *v->as_bool();
    if (const auto *v = root->get("save_history"); v && v->as_bool())
      state.prefs.save_history = *v->as_bool();
    if (const auto *v = root->get("ephemeral_engine_cache"); v && v->as_bool())
      state.prefs.ephemeral_engine_cache = *v->as_bool();
    if (const auto *v = root->get("block_hyperlink_auditing"); v && v->as_bool())
      state.prefs.block_hyperlink_auditing = *v->as_bool();
    if (const auto *v = root->get("block_third_party_cookies"); v && v->as_bool())
      state.prefs.block_third_party_cookies = *v->as_bool();
    if (state.vertical_tabs)
      state.sidebar_open = true;
  }

  // 2. bookmarks.json
  if (const auto root = detail::read_json_file(dir / "bookmarks.json");
      root && root->type == detail::json_val::kind::arr_v) {
    loaded_any = true;
    std::vector<bookmark_item> loaded;
    for (const auto &item : root->arr) {
      const auto *t = item.get("title");
      const auto *u = item.get("url");
      if (u && u->as_string() && !u->as_string()->empty()) {
        loaded.push_back(bookmark_item{
            .title = (t && t->as_string() && !t->as_string()->empty())
                         ? *t->as_string()
                         : *u->as_string(),
            .url = *u->as_string(),
        });
      }
    }
    state.bookmarks = std::move(loaded);
  }

  // 3. history.json
  if (state.prefs.save_history) {
    if (const auto root = detail::read_json_file(dir / "history.json");
        root && root->type == detail::json_val::kind::arr_v) {
      loaded_any = true;
      std::vector<history_entry> loaded;
      for (const auto &item : root->arr) {
        const auto *t = item.get("title");
        const auto *u = item.get("url");
        if (u && u->as_string() && !u->as_string()->empty()) {
          loaded.push_back(history_entry{
              .title = (t && t->as_string()) ? *t->as_string() : *u->as_string(),
              .url = *u->as_string(),
          });
        }
      }
      state.history_log = std::move(loaded);
    }
  }

  // 4. session.json (only restored when restore_session is enabled)
  if (state.prefs.restore_session) {
    if (const auto root = detail::read_json_file(dir / "session.json");
        root && root->type == detail::json_val::kind::obj_v) {
      if (const auto *tabs_arr = root->get("tabs");
          tabs_arr && tabs_arr->type == detail::json_val::kind::arr_v &&
          !tabs_arr->arr.empty()) {
        loaded_any = true;
        std::vector<tab> restored;
        std::uint64_t next_id = 1;
        for (const auto &item : tabs_arr->arr) {
          const auto *u = item.get("url");
          if (!u || !u->as_string() || u->as_string()->empty())
            continue;
          const std::string url = *u->as_string();
          const auto *t = item.get("title");
          const auto *pin = item.get("pinned");
          const auto *zoom = item.get("zoom_percent");
          const auto *cont = item.get("container");
          bool is_bm = false;
          for (const auto &bm : state.bookmarks)
            if (bm.url == url)
              is_bm = true;
          restored.push_back(tab{
              .id = {next_id++},
              .title = (t && t->as_string() && !t->as_string()->empty())
                           ? *t->as_string()
                           : url,
              .url = url,
              .history = {url},
              .history_index = 0,
              .pinned = pin && pin->as_bool() ? *pin->as_bool() : false,
              .secure = url.starts_with("https://") || url.starts_with("about:"),
              .bookmarked = is_bm,
              .zoom_percent =
                  zoom && zoom->as_int()
                      ? static_cast<int>(std::clamp<std::int64_t>(*zoom->as_int(),
                                                                  30, 300))
                      : 100,
              .container = cont && cont->as_string()
                               ? container_of(*cont->as_string())
                               : tab_container::none,
          });
        }
        if (!restored.empty()) {
          state.tabs = std::move(restored);
          state.next_tab_id = next_id;
          std::size_t active_idx = 0;
          if (const auto *ai = root->get("active_index"); ai && ai->as_int()) {
            const auto raw = *ai->as_int();
            if (raw >= 0 && static_cast<std::size_t>(raw) < state.tabs.size())
              active_idx = static_cast<std::size_t>(raw);
          }
          state.active_tab = state.tabs[active_idx].id;
          state.status_text = state.tabs[active_idx].url;
        }
      }
      if (const auto *closed_arr = root->get("recently_closed");
          closed_arr && closed_arr->type == detail::json_val::kind::arr_v) {
        state.recently_closed.clear();
        for (const auto &item : closed_arr->arr) {
          const auto *u = item.get("url");
          const auto *t = item.get("title");
          const auto *cont = item.get("container");
          if (u && u->as_string() && !u->as_string()->empty()) {
            state.recently_closed.push_back(tab{
                .title = (t && t->as_string()) ? *t->as_string() : *u->as_string(),
                .url = *u->as_string(),
                .history = {*u->as_string()},
                .container = cont && cont->as_string()
                                 ? container_of(*cont->as_string())
                                 : tab_container::none,
            });
          }
        }
      }
    }
  }

  return loaded_any;
}

inline bool save_profile(const std::string &dir_str,
                         const browser_state &state) {
  if (dir_str.empty() || state.ephemeral_mode)
    return false;
  const fs::path dir(dir_str);

  // 1. prefs.json
  std::string prefs_json = "{\n";
  prefs_json += "  \"era\": " + detail::escape_json(era_key(state.era)) + ",\n";
  prefs_json += "  \"scheme\": " + detail::escape_json(scheme_key(state.scheme)) + ",\n";
  prefs_json += "  \"density\": " + detail::escape_json(density_key(state.density)) + ",\n";
  prefs_json += "  \"show_bookmarks_bar\": " + std::string(state.show_bookmarks_bar ? "true" : "false") + ",\n";
  prefs_json += "  \"vertical_tabs\": " + std::string(state.vertical_tabs ? "true" : "false") + ",\n";
  prefs_json += "  \"sidebar_expanded\": " + std::string(state.sidebar_expanded ? "true" : "false") + ",\n";
  prefs_json += "  \"restore_session\": " + std::string(state.prefs.restore_session ? "true" : "false") + ",\n";
  prefs_json += "  \"save_history\": " + std::string(state.prefs.save_history ? "true" : "false") + ",\n";
  prefs_json += "  \"ephemeral_engine_cache\": " + std::string(state.prefs.ephemeral_engine_cache ? "true" : "false") + ",\n";
  prefs_json += "  \"block_hyperlink_auditing\": " + std::string(state.prefs.block_hyperlink_auditing ? "true" : "false") + ",\n";
  prefs_json += "  \"block_third_party_cookies\": " + std::string(state.prefs.block_third_party_cookies ? "true" : "false") + "\n";
  prefs_json += "}\n";
  if (!detail::write_atomic_file(dir / "prefs.json", prefs_json))
    return false;

  // 2. bookmarks.json
  std::string bm_json = "[\n";
  for (std::size_t i = 0; i < state.bookmarks.size(); ++i) {
    bm_json += "  { \"title\": " + detail::escape_json(state.bookmarks[i].title);
    bm_json += ", \"url\": " + detail::escape_json(state.bookmarks[i].url) + " }";
    if (i + 1 < state.bookmarks.size())
      bm_json.push_back(',');
    bm_json.push_back('\n');
  }
  bm_json += "]\n";
  if (!detail::write_atomic_file(dir / "bookmarks.json", bm_json))
    return false;

  // 3. history.json
  std::string hist_json = "[\n";
  if (state.prefs.save_history) {
    for (std::size_t i = 0; i < state.history_log.size(); ++i) {
      hist_json += "  { \"title\": " + detail::escape_json(state.history_log[i].title);
      hist_json += ", \"url\": " + detail::escape_json(state.history_log[i].url) + " }";
      if (i + 1 < state.history_log.size())
        hist_json.push_back(',');
      hist_json.push_back('\n');
    }
  }
  hist_json += "]\n";
  if (!detail::write_atomic_file(dir / "history.json", hist_json))
    return false;

  // 4. session.json
  std::size_t active_idx = 0;
  for (std::size_t i = 0; i < state.tabs.size(); ++i) {
    if (state.tabs[i].id == state.active_tab) {
      active_idx = i;
      break;
    }
  }
  std::string sess_json = "{\n";
  sess_json += "  \"active_index\": " + std::to_string(active_idx) + ",\n";
  sess_json += "  \"tabs\": [\n";
  for (std::size_t i = 0; i < state.tabs.size(); ++i) {
    detail::append_tab_json(sess_json, state.tabs[i], "    ");
    if (i + 1 < state.tabs.size())
      sess_json.push_back(',');
    sess_json.push_back('\n');
  }
  sess_json += "  ],\n";
  sess_json += "  \"recently_closed\": [\n";
  for (std::size_t i = 0; i < state.recently_closed.size(); ++i) {
    detail::append_tab_json(sess_json, state.recently_closed[i], "    ");
    if (i + 1 < state.recently_closed.size())
      sess_json.push_back(',');
    sess_json.push_back('\n');
  }
  sess_json += "  ]\n";
  sess_json += "}\n";
  return detail::write_atomic_file(dir / "session.json", sess_json);
}

} // namespace pb::storage
