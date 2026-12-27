#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""compose_args.py: Deterministically composes Chromium GN arguments from:
  1. Base FSDG policy: engine/ungoogled/args.gn
  2. Feature profile:  engine/ungoogled/profiles/{full,trimmed,hardened-no-jit}.gn
  3. Target overlay:   engine/ungoogled/targets/{linux-cef,linux-content,android-content}.gn
  4. Runtime build flags (target_cpu, clang_base_path, android_ndk_root, etc.)

Enforces all mandatory FSDG invariants on every composed configuration so no
profile or target overlay can accidentally re-enable DRM, Google APIs, or
proprietary toolchains.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Cross-platform FSDG invariants that MUST hold across every profile & target.
UNIVERSAL_FSDG_INVARIANTS: dict[str, str] = {
    "use_sysroot": "false",
    "use_custom_libcxx": "true",
    "clang_use_chrome_plugins": "false",
    "use_official_google_api_keys": "false",
    "google_api_key": '""',
    "google_default_client_id": '""',
    "google_default_client_secret": '""',
    "disable_fieldtrial_testing_config": "true",
    "safe_browsing_mode": "0",
    "safe_browsing_use_unrar": "false",
    "enable_reporting": "false",
    "enable_mdns": "false",
    "enable_service_discovery": "false",
    "enable_media_remoting": "false",
    "enable_remoting": "false",
    "enable_vr": "false",
    "enable_nacl": "false",
    "enable_enterprise_companion": "false",
    "enable_widevine": "false",
    "bundle_widevine_cdm": "false",
    "enable_library_cdms": "false",
    "enable_cdm_host_verification": "false",
    "enable_cdm_storage_id": "false",
    "proprietary_codecs": "false",
    "chrome_pgo_phase": "0",
    "webnn_use_tflite": "false",
    "webnn_use_litert": "false",
    "build_tflite_with_xnnpack": "false",
    "pdf_enable_v8": "false",
    "pdf_enable_xfa": "false",
}

LINUX_ONLY_KEYS = {
    "custom_toolchain",
    "use_ozone",
    "ozone_platform_x11",
    "ozone_platform_wayland",
    "ozone_platform_headless",
    "use_mpris",
    "use_gio",
    "use_gtk",
    "cef_use_gtk",
    "use_bluez",
    "use_kerberos",
    "use_qt5",
    "use_qt6",
    "enable_linux_installer",
}


def parse_gn_file(path: Path) -> list[tuple[str, str]]:
    if not path.is_file():
        raise FileNotFoundError(f"Missing GN file: {path}")
    items: list[tuple[str, str]] = []
    seen: set[str] = set()
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if not re.match(r"^[a-zA-Z0-9_]+\s*=\s*.+$", line):
            raise ValueError(f"Invalid GN assignment at {path}:{lineno}: {raw!r}")
        key, val = line.split("=", 1)
        key = key.strip()
        val = val.strip()
        if key in seen:
            raise ValueError(f"Duplicate GN argument {key!r} at {path}:{lineno}")
        seen.add(key)
        items.append((key, val))
    return items


def compose(
    engine_dir: Path,
    profile: str,
    target: str,
    target_cpu: str | None = None,
    android_ndk_root: str | None = None,
) -> dict[str, str]:
    merged: dict[str, str] = {}

    # 1. Base FSDG args.gn
    for k, v in parse_gn_file(engine_dir / "args.gn"):
        merged[k] = v

    # 2. Feature profile (full | trimmed | hardened-no-jit)
    for k, v in parse_gn_file(engine_dir / "profiles" / f"{profile}.gn"):
        merged[k] = v

    # 3. Target/embedder overlay (linux-cef | linux-content | android-content)
    #    Applied AFTER profile so target platform invariants (e.g. Android has
    #    no CEF/X11/CUPS, direct //content/ has enable_cef=false) always win.
    for k, v in parse_gn_file(engine_dir / "targets" / f"{target}.gn"):
        merged[k] = v

    if target.startswith("android-"):
        for lk in LINUX_ONLY_KEYS:
            merged.pop(lk, None)
        # Note: Chromium 158 hardcodes android_ndk_root = "//third_party/android_toolchain/ndk"
        # (not a declare_args variable); setup_foss_android_ndk.sh links the pure-FOSS
        # minimal-android-ndk sysroot directly at that path.
    else:
        # Linux desktop target must retain unbundled system custom_toolchain.
        merged.setdefault("custom_toolchain", '"//build/toolchain/linux/unbundle:default"')

    # Record profile identifier for //pb_content:pb_content compile-time caps.
    if target.endswith("-content"):
        merged["pb_chromium_profile"] = f'"{profile}"'

    # Strip CEF-only GN args when enable_cef = false so `gn gen` stays clean.
    if merged.get("enable_cef") == "false":
        merged.pop("enable_cef", None)
        merged.pop("cef_use_gtk", None)

    if target_cpu:
        merged["target_cpu"] = f'"{target_cpu}"'

    # Validate FSDG invariants on the final composed dictionary.
    expected_host_tc = (
        '"//build/toolchain/linux:clang_x64"'
        if target.startswith("android-")
        else '"//build/toolchain/linux/unbundle:default"'
    )
    if merged.get("host_toolchain") != expected_host_tc:
        raise ValueError(
            f"FSDG violation in composed ({target}, {profile}): "
            f"`host_toolchain` expected {expected_host_tc}, got {merged.get('host_toolchain')}"
        )
    for key, expected in UNIVERSAL_FSDG_INVARIANTS.items():
        actual = merged.get(key)
        if actual != expected:
            raise ValueError(
                f"FSDG violation in composed ({target}, {profile}): "
                f"`{key}` expected {expected}, got {actual}"
            )

    # Profile-specific invariants
    if profile in ("hardened-no-jit", "hardened-cfi"):
        for k, exp in (
            ("v8_enable_lite_mode", "true"),
            ("v8_enable_webassembly", "false"),
            ("v8_enable_turbofan", "false"),
            ("v8_enable_maglev", "false"),
        ):
            if merged.get(k) != exp:
                raise ValueError(f"{profile} invariant failed: {k}={merged.get(k)} != {exp}")
    if profile == "hardened-cfi":
        for k, exp in (
            ("is_cfi", "true"),
            ("use_cfi_icall", "true"),
            ("use_cfi_cast", "true"),
            ("use_thin_lto", "true"),
            ("enable_gwp_asan", "true"),
        ):
            if merged.get(k) != exp:
                raise ValueError(f"hardened-cfi invariant failed: {k}={merged.get(k)} != {exp}")
    if profile in ("trimmed", "hardened-no-jit", "hardened-cfi"):
        for k, exp in (("enable_pdf", "false"), ("enable_print_preview", "false"), ("use_dawn", "false")):
            if merged.get(k) != exp:
                raise ValueError(f"{profile} invariant failed: {k}={merged.get(k)} != {exp}")

    return merged


def render_gn(merged: dict[str, str], profile: str, target: str) -> str:
    lines = [
        "# SPDX-License-Identifier: AGPL-3.0-only",
        f"# Auto-generated by compose_args.py (target={target}, profile={profile})",
        "",
    ]
    for k, v in merged.items():
        lines.append(f"{k} = {v}")
    lines.append("")
    return "\n".join(lines)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Compose & validate Progressive Browser GN args.")
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--profile", choices=("full", "trimmed", "hardened-no-jit", "hardened-cfi"), default="full")
    parser.add_argument("--target", choices=("linux-cef", "linux-content", "android-content"), default="linux-cef")
    parser.add_argument("--cpu", default=None, help="Optional target_cpu (x64, arm64, arm)")
    parser.add_argument("--android-ndk-root", default=None, help="Optional pure-FOSS Android NDK root")
    parser.add_argument("--out", type=Path, default=None, help="Write composed args.gn to file")
    parser.add_argument("--validate-all", action="store_true", help="Validate every (target, profile) combination")
    args = parser.parse_args(argv)

    if args.validate_all:
        combos = 0
        for target in ("linux-cef", "linux-content", "android-content"):
            for profile in ("full", "trimmed", "hardened-no-jit", "hardened-cfi"):
                cpu = "arm64" if target.startswith("android-") else "x64"
                merged = compose(args.engine_dir, profile, target, target_cpu=cpu)
                combos += 1
                print(f"  [OK] {target:16s} + {profile:16s} -> {len(merged)} GN args verified")
        print(f"All {combos} Chromium (target x profile) GN configurations validated cleanly.")
        return 0

    merged = compose(args.engine_dir, args.profile, args.target, args.cpu, args.android_ndk_root)
    text = render_gn(merged, args.profile, args.target)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8")
        print(f"Wrote {len(merged)} GN args to {args.out} (target={args.target}, profile={args.profile})")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
