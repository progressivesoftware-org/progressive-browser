#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Automated AGPL-3.0-only hygiene, FSDG tracker-string cleanliness,
# WCAG 2.1 contrast compliance, and UI invariant audit for Progressive Browser.

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
failures = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        failures.append(msg)


# 1. Verify zero MPL-2.0 / Mozilla-copied license headers or derivatives in src/
for p in (ROOT / "src").rglob("*"):
    if p.is_file() and p.suffix in {".c", ".cc", ".h", ".hpp"}:
        txt = p.read_text(errors="ignore")
        if p.name != "pb_librejs.h":
            check("MPL-2.0" not in txt, f"Unexpected MPL-2.0 reference in {p.relative_to(ROOT)}")
        check(
            "SPDX-License-Identifier: AGPL-3.0-only" in txt[:400],
            f"Missing AGPL-3.0-only SPDX header in {p.relative_to(ROOT)}",
        )

# 2. Verify zero forbidden plaintext tracker domain literals in engine .rodata sources
FORBIDDEN_TRACKER_STRINGS = [
    '"google-analytics.com"',
    '"googletagmanager.com"',
    '"doubleclick.net"',
    '"googlesyndication.com"',
    '"facebook.net"',
    '"scorecardresearch.com"',
    '"hotjar.com"',
]
for rel in [
    "src/engine/pb_net_guard.h",
    "src/engine/pb_nojs_net.h",
    "src/engine/cef_capi.c",
    "engine/ungoogled/pb_content/pb_content_browser_client.cc",
]:
    txt = (ROOT / rel).read_text(errors="ignore")
    for s in FORBIDDEN_TRACKER_STRINGS:
        check(s not in txt, f"Plaintext tracker literal {s} found in {rel}")

# 3. Verify WCAG 2.1 AA/AAA contrast ratios across all 8 palettes in src/ui/tokens.cc
tokens_txt = (ROOT / "src/ui/tokens.cc").read_text()


def lin(c: int) -> float:
    x = c / 255.0
    return x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4


def lum(argb: int) -> float:
    r = (argb >> 16) & 0xFF
    g = (argb >> 8) & 0xFF
    b = argb & 0xFF
    return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b)


def contrast(fg: int, bg: int) -> float:
    l1, l2 = lum(fg), lum(bg)
    if l1 < l2:
        l1, l2 = l2, l1
    return (l1 + 0.05) / (l2 + 0.05)


palettes = []
m_def = re.search(r"struct chrome_palette \{(.*?)\n\};", tokens_txt, re.S)
if m_def:
    palettes.append(m_def.group(1))
palettes.extend(
    m for m in re.findall(r"chrome_palette\{(.*?)\n\s*\};", tokens_txt, re.S)
    if ".frame_bg" in m
)
check(len(palettes) == 8, f"Expected 8 chrome palettes in tokens.cc, found {len(palettes)}")
for idx, blk in enumerate(palettes):
    kv = {
        k: int(v, 16)
        for k, v in re.findall(r"([a-z0-9_]+)\s*=\s*0x([0-9A-Fa-f]+)u", blk)
    }
    for bg_k in ("frame_bg", "toolbar_bg", "urlbar_bg", "popup_bg"):
        for fg_k, min_c in (
            ("text", 7.0),
            ("text_dim", 5.0),
            ("text_muted", 4.5),
            ("privacy_safe", 4.5),
            ("privacy_warn", 4.5),
            ("privacy_danger", 4.5),
            ("privacy_onion", 4.5),
        ):
            cr = contrast(kv[fg_k], kv[bg_k])
            check(
                cr >= min_c,
                f"Palette {idx}: {fg_k} on {bg_k} contrast {cr:.2f} < {min_c:.1f}",
            )

# 4. Verify about:config array capacity matches row_def array size in window.cc
win_txt = (ROOT / "src/ui/window.cc").read_text()
m_rows = re.search(r"std::array<config_pref_row,\s*(\d+)>\s+fConfigRows", win_txt)
m_defs = re.search(r"std::array<row_def,\s*(\d+)>\s+defs\{\{", win_txt)
check(bool(m_rows and m_defs), "Could not locate fConfigRows / defs in window.cc")
if m_rows and m_defs:
    check(
        m_rows.group(1) == m_defs.group(1),
        f"about:config mismatch: fConfigRows[{m_rows.group(1)}] != defs[{m_defs.group(1)}]",
    )

if failures:
    for f in failures:
        print("FAIL:", f, file=sys.stderr)
    sys.exit(1)

print("ALL AGPL-3.0-only, FSDG, WCAG 2.1, and UI invariant audits PASSED!")
