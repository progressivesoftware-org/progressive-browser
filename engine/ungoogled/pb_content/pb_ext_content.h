// SPDX-License-Identifier: AGPL-3.0-only
// pb_ext_content.h: Native PB-GeckoExt WebExtension runtime for Progressive
// Browser's pure AGPL-3.0-only direct //content/ engine (Linux & Android).
// Reuses our pure-C11 manifest/XPI/DNR/store/shim stack so Firefox .xpi
// extensions work identically without BSD CEF.
#pragma once

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <string>

#include "pb_engine_capi.h"
#include "pb_ext_manifest.h"
#include "pb_ext_shim.h"
#include "pb_ext_store.h"
#include "pb_zip.h"

namespace pb_content {

struct ExtSlot {
  pb_ext_manifest m;
  int enabled = 1;
  int blocked_count = 0;
  char token[33] = "";
};

struct ExtRuntime {
  pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  char ext_root[768] = "";
  ExtSlot* slots = nullptr;
  int count = 0;
  bool initialized = false;
};

inline ExtRuntime& GetExtRuntime() {
  static ExtRuntime rt;
  return rt;
}

inline int ExtReadEnabledMarker(const char* ext_dir) {
  char p[PATH_MAX];
  snprintf(p, sizeof(p), "%s/.pb_disabled", ext_dir);
  struct stat st;
  return (stat(p, &st) == 0) ? 0 : 1;
}

inline void ExtWriteEnabledMarker(const char* ext_dir, int enabled) {
  char p[PATH_MAX];
  snprintf(p, sizeof(p), "%s/.pb_disabled", ext_dir);
  if (enabled) {
    remove(p);
  } else {
    FILE* f = fopen(p, "wb");
    if (f) {
      fputs("1\n", f);
      fclose(f);
    }
  }
}

inline void ExtInit(const char* profile_dir) {
  auto& rt = GetExtRuntime();
  pthread_mutex_lock(&rt.mu);
  if (!rt.slots) {
    rt.slots = static_cast<ExtSlot*>(calloc(PB_EXT_MAX_LOADED, sizeof(ExtSlot)));
  }
  rt.count = 0;
  if (profile_dir && profile_dir[0] != '\0' && rt.slots) {
    snprintf(rt.ext_root, sizeof(rt.ext_root), "%s/extensions", profile_dir);
    pb_zip_mkdir_p(rt.ext_root);
    DIR* d = opendir(rt.ext_root);
    if (d) {
      struct dirent* ent = nullptr;
      while ((ent = readdir(d)) != nullptr && rt.count < PB_EXT_MAX_LOADED) {
        if (ent->d_name[0] == '.')
          continue;
        char subdir[PATH_MAX];
        snprintf(subdir, sizeof(subdir), "%s/%s", rt.ext_root, ent->d_name);
        struct stat st;
        if (stat(subdir, &st) != 0 || !S_ISDIR(st.st_mode))
          continue;
        auto* parsed = static_cast<pb_ext_manifest*>(
            calloc(1, sizeof(pb_ext_manifest)));
        if (parsed && pb_ext_parse_manifest_dir(subdir, parsed, nullptr, 0)) {
          auto& sl = rt.slots[rt.count++];
          sl.m = *parsed;
          sl.enabled = ExtReadEnabledMarker(subdir);
          sl.blocked_count = 0;
          pb_ext_gen_token(sl.token);
        }
        free(parsed);
      }
      closedir(d);
    }
  }
  rt.initialized = true;
  pthread_mutex_unlock(&rt.mu);
}

inline int ExtInstall(const char* source_path, char* out_uuid, size_t uuid_cap,
                      char* out_err, size_t err_cap) {
  auto& rt = GetExtRuntime();
  if (!source_path || source_path[0] == '\0') {
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Empty extension path");
    return 0;
  }
  pthread_mutex_lock(&rt.mu);
  if (rt.ext_root[0] == '\0' || !rt.slots) {
    pthread_mutex_unlock(&rt.mu);
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Extensions directory not initialized");
    return 0;
  }

  struct stat st;
  if (stat(source_path, &st) != 0) {
    pthread_mutex_unlock(&rt.mu);
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Extension path does not exist");
    return 0;
  }

  char staging[PATH_MAX];
  snprintf(staging, sizeof(staging), "%s/.staging_%lu", rt.ext_root,
           static_cast<unsigned long>(time(nullptr)));
  pb_zip_remove_dir_recursive(staging, 0);
  if (S_ISREG(st.st_mode)) {
    if (!pb_zip_extract_to_dir(source_path, staging, out_err, err_cap)) {
      pb_zip_remove_dir_recursive(staging, 0);
      pthread_mutex_unlock(&rt.mu);
      return 0;
    }
  } else if (S_ISDIR(st.st_mode)) {
    if (!pb_zip_copy_dir_recursive(source_path, staging, 0)) {
      pb_zip_remove_dir_recursive(staging, 0);
      pthread_mutex_unlock(&rt.mu);
      if (out_err && err_cap)
        snprintf(out_err, err_cap, "Failed to copy extension directory");
      return 0;
    }
  } else {
    pthread_mutex_unlock(&rt.mu);
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Unsupported extension file type");
    return 0;
  }

  auto* parsed =
      static_cast<pb_ext_manifest*>(calloc(1, sizeof(pb_ext_manifest)));
  if (!parsed || !pb_ext_parse_manifest_dir(staging, parsed, out_err, err_cap)) {
    free(parsed);
    pb_zip_remove_dir_recursive(staging, 0);
    pthread_mutex_unlock(&rt.mu);
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Invalid manifest.json in extension");
    return 0;
  }

  char dst_dir[PATH_MAX];
  snprintf(dst_dir, sizeof(dst_dir), "%s/%s", rt.ext_root, parsed->uuid);
  pb_zip_remove_dir_recursive(dst_dir, 0);
  if (rename(staging, dst_dir) != 0) {
    free(parsed);
    pb_zip_remove_dir_recursive(staging, 0);
    pthread_mutex_unlock(&rt.mu);
    if (out_err && err_cap)
      snprintf(out_err, err_cap, "Failed to move extension into profile");
    return 0;
  }
  snprintf(parsed->dir, sizeof(parsed->dir), "%s", dst_dir);
  ExtWriteEnabledMarker(dst_dir, 1);

  int slot = -1;
  for (int i = 0; i < rt.count; ++i) {
    if (strcmp(rt.slots[i].m.uuid, parsed->uuid) == 0) {
      slot = i;
      break;
    }
  }
  if (slot < 0 && rt.count < PB_EXT_MAX_LOADED)
    slot = rt.count++;
  if (slot >= 0) {
    rt.slots[slot].m = *parsed;
    rt.slots[slot].enabled = 1;
    rt.slots[slot].blocked_count = 0;
    pb_ext_gen_token(rt.slots[slot].token);
  }
  if (out_uuid && uuid_cap)
    snprintf(out_uuid, uuid_cap, "%s", parsed->uuid);
  if (out_err && err_cap)
    out_err[0] = '\0';
  free(parsed);
  pthread_mutex_unlock(&rt.mu);
  return 1;
}

inline int ExtRemove(const char* uuid) {
  auto& rt = GetExtRuntime();
  if (!uuid || uuid[0] == '\0')
    return 0;
  pthread_mutex_lock(&rt.mu);
  int removed = 0;
  if (rt.slots) {
    for (int i = 0; i < rt.count; ++i) {
      if (strcmp(rt.slots[i].m.uuid, uuid) == 0) {
        pb_zip_remove_dir_recursive(rt.slots[i].m.dir, 0);
        for (int j = i + 1; j < rt.count; ++j)
          rt.slots[j - 1] = rt.slots[j];
        rt.count--;
        removed = 1;
        break;
      }
    }
  }
  pthread_mutex_unlock(&rt.mu);
  return removed;
}

inline int ExtSetEnabled(const char* uuid, int enabled) {
  auto& rt = GetExtRuntime();
  if (!uuid || uuid[0] == '\0')
    return 0;
  pthread_mutex_lock(&rt.mu);
  int found = 0;
  if (rt.slots) {
    for (int i = 0; i < rt.count; ++i) {
      if (strcmp(rt.slots[i].m.uuid, uuid) == 0) {
        rt.slots[i].enabled = enabled ? 1 : 0;
        ExtWriteEnabledMarker(rt.slots[i].m.dir, rt.slots[i].enabled);
        found = 1;
        break;
      }
    }
  }
  pthread_mutex_unlock(&rt.mu);
  return found;
}

inline int ExtList(pb_engine_ext_info* out_items, int max_count) {
  auto& rt = GetExtRuntime();
  if (!out_items || max_count <= 0)
    return 0;
  pthread_mutex_lock(&rt.mu);
  int n = 0;
  if (rt.slots) {
    for (int i = 0; i < rt.count && n < max_count; ++i) {
      const auto& sl = rt.slots[i];
      const auto& m = sl.m;
      auto& dst = out_items[n++];
      memset(&dst, 0, sizeof(dst));
      snprintf(dst.uuid, sizeof(dst.uuid), "%s", m.uuid);
      snprintf(dst.gecko_id, sizeof(dst.gecko_id), "%s", m.gecko_id);
      snprintf(dst.name, sizeof(dst.name), "%s", m.name);
      snprintf(dst.version, sizeof(dst.version), "%s", m.version);
      snprintf(dst.description, sizeof(dst.description), "%s", m.description);
      snprintf(dst.action_title, sizeof(dst.action_title), "%s", m.action_title);
      if (m.action_popup[0])
        snprintf(dst.popup_url, sizeof(dst.popup_url), "moz-extension://%s/%s",
                 m.uuid, m.action_popup);
      if (m.options_page[0])
        snprintf(dst.options_url, sizeof(dst.options_url),
                 "moz-extension://%s/%s", m.uuid, m.options_page);
      dst.manifest_version = m.manifest_version;
      dst.enabled = sl.enabled;
      dst.bg_running = 0;
      dst.content_script_count = m.content_script_count;
      dst.dnr_rule_count = m.dnr_rule_count;
      dst.blocked_count = sl.blocked_count;
    }
  }
  pthread_mutex_unlock(&rt.mu);
  return n;
}

inline int ExtEvalDnrRequest(const char* url, const char* initiator_url,
                             unsigned int resource_type_bit, char* out_redirect,
                             size_t redir_cap) {
  auto& rt = GetExtRuntime();
  if (!url || url[0] == '\0')
    return 0;
  int result = 0;
  pthread_mutex_lock(&rt.mu);
  if (rt.slots) {
    for (int i = 0; i < rt.count; ++i) {
      auto& sl = rt.slots[i];
      if (!sl.enabled || sl.m.dnr_rule_count <= 0)
        continue;
      int act = pb_ext_eval_dnr_rules_ex(sl.m.dnr_rules, sl.m.dnr_rule_count,
                                         url, initiator_url, resource_type_bit,
                                         out_redirect, redir_cap);
      if (act == PB_DNR_BLOCK || act == PB_DNR_REDIRECT ||
          act == PB_DNR_UPGRADE_SCHEME) {
        if (act == PB_DNR_BLOCK)
          sl.blocked_count++;
        result = act;
        break;
      }
    }
  }
  pthread_mutex_unlock(&rt.mu);
  return result;
}

inline std::string ExtBuildContentScripts(const char* page_url) {
  auto& rt = GetExtRuntime();
  if (!page_url || strncmp(page_url, "http", 4) != 0)
    return {};
  std::string out;
  pthread_mutex_lock(&rt.mu);
  if (rt.slots) {
    for (int i = 0; i < rt.count; ++i) {
      const auto& sl = rt.slots[i];
      const auto& m = sl.m;
      if (!sl.enabled || m.content_script_count <= 0)
        continue;
      std::string combined_body;
      bool matched = false;
      for (int ci = 0; ci < m.content_script_count; ++ci) {
        const auto& cs = m.content_scripts[ci];
        if (!pb_ext_cs_matches_url(&cs, page_url))
          continue;
        matched = true;
        for (int s = 0; s < cs.css_count; ++s) {
          char fpath[PATH_MAX];
          snprintf(fpath, sizeof(fpath), "%s/%s", m.dir, cs.css[s]);
          size_t flen = 0;
          char* css = pb_ext_read_file_text(fpath, &flen);
          if (css && flen > 0) {
            combined_body.append(
                "(function(){var s=document.createElement('style');"
                "s.textContent=");
            combined_body.push_back('"');
            for (size_t k = 0; k < flen; ++k) {
              char ch = css[k];
              if (ch == '\\') combined_body.append("\\\\");
              else if (ch == '"') combined_body.append("\\\"");
              else if (ch == '\n') combined_body.append("\\n");
              else if (ch == '\r') continue;
              else combined_body.push_back(ch);
            }
            combined_body.append(
                "\";(document.head||document.documentElement)"
                ".appendChild(s);})();\n");
          }
          free(css);
        }
        for (int s = 0; s < cs.js_count; ++s) {
          char fpath[PATH_MAX];
          snprintf(fpath, sizeof(fpath), "%s/%s", m.dir, cs.js[s]);
          size_t flen = 0;
          char* js = pb_ext_read_file_text(fpath, &flen);
          if (js && flen > 0) {
            combined_body.append("\ntry{\n");
            combined_body.append(js, flen);
            combined_body.append("\n}catch(e){}\n");
          }
          free(js);
        }
      }
      if (matched && !combined_body.empty()) {
        char mf_path[PATH_MAX];
        snprintf(mf_path, sizeof(mf_path), "%s/manifest.json", m.dir);
        size_t mlen = 0;
        char* mf_json = pb_ext_read_file_text(mf_path, &mlen);
        size_t wlen = 0;
        char* wrapped = pb_ext_build_content_script_js(
            m.uuid, m.gecko_id, sl.token, mf_json ? mf_json : "{}", "{}",
            combined_body.c_str(), &wlen);
        if (wrapped && wlen > 0) {
          out.append(wrapped, wlen);
          out.push_back('\n');
        }
        free(wrapped);
        free(mf_json);
      }
    }
  }
  pthread_mutex_unlock(&rt.mu);
  return out;
}

}  // namespace pb_content
