#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""audit_fsdg_sources.py: Strict FSF FSDG & GNU Guix parity gate for Stage 1b.

Verifies:
  1. Cryptographic pinning in engine/ungoogled/versions.env (64-hex SHA-256 and
     40-hex commit SHAs for ungoogled-chromium & CEF).
  2. Mandatory FSDG/Guix GN invariants in engine/ungoogled/args.gn (no Google
     sysroot, no Widevine/CDM/EME, no Safe Browsing/unrar, no Google API keys,
     no proprietary codecs, unbundled system toolchain).
  3. Zero depot_tools / Google binary toolchain references in CI workflow.
  4. Either:
     - --tree <src_dir>: scans a prepared Chromium tree for denied paths and
       opaque binary blobs (extension + ELF/PE/WASM/Java magic bytes), OR
     - --self-test: runs an automated negative + positive verification on a
       synthetic Chromium tree to prove the auditor catches every blob class
       and prune_fsdg.py eliminates all of them cleanly.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
import tempfile
from pathlib import Path

from compose_args import compose as compose_gn_args
from prune_fsdg import FORBIDDEN_EXTS, is_binary_blob_magic, prune_tree, read_list

REQUIRED_GN_FLAGS: dict[str, str] = {
    "use_sysroot": "false",
    "use_custom_libcxx": "true",
    "custom_toolchain": '"//build/toolchain/linux/unbundle:default"',
    "host_toolchain": '"//build/toolchain/linux/unbundle:default"',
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
    "use_mpris": "false",
    "use_gio": "false",
    "use_gtk": "false",
    "use_bluez": "false",
    "use_kerberos": "false",
    "pdf_enable_v8": "false",
    "pdf_enable_xfa": "false",
}


def parse_gn(path: Path) -> dict[str, str]:
    parsed: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line or "=" not in line:
            continue
        k, v = line.split("=", 1)
        parsed[k.strip()] = v.strip()
    return parsed


def parse_env(path: Path) -> dict[str, str]:
    parsed: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line or "=" not in line:
            continue
        k, v = line.split("=", 1)
        parsed[k.strip()] = v.strip().strip('"').strip("'")
    return parsed


def check_repo_policy(repo_root: Path) -> list[str]:
    errors: list[str] = []
    engine_dir = repo_root / "engine" / "ungoogled"

    # 1. Check GN invariants
    gn_path = engine_dir / "args.gn"
    gn = parse_gn(gn_path)
    for key, expected in REQUIRED_GN_FLAGS.items():
        actual = gn.get(key)
        if actual != expected:
            errors.append(
                f"args.gn FSDG violation: `{key}` expected `{expected}`, got `{actual}`"
            )

    # 2. Check cryptographic pinning in versions.env
    env = parse_env(engine_dir / "versions.env")
    sha256 = env.get("PB_CHROMIUM_TARBALL_SHA256", "")
    if not re.fullmatch(r"[0-9a-f]{64}", sha256):
        errors.append(f"versions.env: PB_CHROMIUM_TARBALL_SHA256 is not a 64-hex SHA-256: {sha256!r}")
    for key in ("PB_UNGOOGLED_COMMIT", "PB_CEF_COMMIT", "PB_CRUBIT_COMMIT", "PB_BINDGEN_COMMIT", "PB_GN_COMMIT"):
        val = env.get(key, "")
        if not re.fullmatch(r"[0-9a-f]{40}", val):
            errors.append(f"versions.env: {key} is not a 40-hex commit SHA: {val!r}")

    # 3. Check CI workflow forbids depot_tools & Google sysroot downloads
    wf = repo_root / ".github" / "workflows" / "engine-ungoogled.yml"
    if wf.exists():
        wf_text = wf.read_text(encoding="utf-8")
        for forbidden in ("depot_tools", "install-build-deps", "install-sysroot.py"):
            if forbidden in wf_text:
                errors.append(
                    f"CI workflow FSDG violation: forbidden Google toolchain helper `{forbidden}` found in {wf}"
                )

    # 4. Check system_libs.txt & fsdg_denied_paths.txt are non-empty
    sys_libs = read_list(engine_dir / "system_libs.txt")
    denied = read_list(engine_dir / "fsdg_denied_paths.txt")
    if len(sys_libs) < 10:
        errors.append(f"system_libs.txt: expected >= 10 unbundled libraries, got {len(sys_libs)}")
    if len(denied) < 10:
        errors.append(f"fsdg_denied_paths.txt: expected >= 10 denied FSDG paths, got {len(denied)}")

    # 5. Validate all 12 modular (target x profile) Chromium GN configurations
    for target in ("linux-cef", "linux-content", "android-content"):
        cpu = "arm64" if target.startswith("android-") else "x64"
        for profile in ("full", "trimmed", "hardened-no-jit", "hardened-cfi"):
            try:
                compose_gn_args(engine_dir, profile, target, target_cpu=cpu)
            except Exception as exc:
                errors.append(f"Modular GN compose failed for ({target}, {profile}): {exc}")

    # 6. Verify direct //content/ embedder (pb_content) has zero //chrome or Widevine coupling
    pb_content_gn = engine_dir / "pb_content" / "BUILD.gn"
    if not pb_content_gn.is_file():
        errors.append("Missing direct //content/ embedder target: engine/ungoogled/pb_content/BUILD.gn")
    else:
        pb_gn_code = "\n".join(
            line.split("#", 1)[0]
            for line in pb_content_gn.read_text(encoding="utf-8").splitlines()
        ).lower()
        for forbidden in ("//chrome", "//cef", "widevine"):
            if forbidden in pb_gn_code:
                errors.append(f"pb_content/BUILD.gn must not depend on `{forbidden}`")

    return errors


def scan_source_tree(src_dir: Path, denied_list: Path) -> list[str]:
    violations: list[str] = []

    for rel in read_list(denied_list):
        if (src_dir / rel).exists():
            violations.append(f"denied path still present: {rel}")

    skip_top = {"out", ".git", "cef"}
    for dirpath, dirnames, filenames in os.walk(src_dir, topdown=True):
        rel_cur = Path(dirpath).relative_to(src_dir)
        if not rel_cur.parts:
            dirnames[:] = [d for d in dirnames if d not in skip_top]
        for fn in filenames:
            fp = Path(dirpath) / fn
            if fp.is_symlink():
                continue
            rel_fp = fp.relative_to(src_dir).as_posix()
            ext = fp.suffix.lower()
            if ext in FORBIDDEN_EXTS:
                violations.append(f"forbidden binary extension ({ext}): {rel_fp}")
            elif is_binary_blob_magic(fp):
                violations.append(f"forbidden binary magic header: {rel_fp}")

    return violations


def run_self_test(engine_dir: Path) -> list[str]:
    errors: list[str] = []
    denied_list = engine_dir / "fsdg_denied_paths.txt"
    sys_libs_list = engine_dir / "system_libs.txt"

    with tempfile.TemporaryDirectory(prefix="pb-fsdg-selftest-") as tmp:
        root = Path(tmp)
        # Seed synthetic Chromium tree with every prohibited FSDG artifact class
        seeded_files = {
            "third_party/blink/perf_tests/resources/svg/HarveyRayner.svg": b"<svg/>",
            "third_party/devtools-frontend/src/node_modules/esbuild/bin/esbuild": b"\x7fELF\x02\x01\x01\x00",
            "third_party/widevine/cdm/linux/libwidevinecdm.so": b"\x7fELF\x02\x01\x01\x00",
            "third_party/llvm-build/Release+Asserts/bin/clang": b"\x7fELF\x02\x01\x01\x00",
            "third_party/unrar/src/rar.cc": b"// non-free unrar\n",
            "third_party/random_tool/blob.wasm": b"\x00asm\x01\x00\x00\x00",
            "third_party/random_tool/helper.jar": b"PK\x03\x04dummy",
            "third_party/random_tool/win.dll": b"MZ\x90\x00dummy",
            "third_party/random_tool/hidden_elf_no_ext": b"\x7fELF\x02\x01\x01\x00",
            "third_party/zlib/deflate.c": b"/* bundled zlib */\n",
            "third_party/zlib/BUILD.gn": b"# system zlib shim\n",
            "third_party/zlib/google/zip.cc": b"// chromium wrapper\n",
            "base/pb_clean.cc": b"// pure FOSS C++ source\n",
        }
        for rel, payload in seeded_files.items():
            fp = root / rel
            fp.parent.mkdir(parents=True, exist_ok=True)
            fp.write_bytes(payload)

        # Negative test: auditor MUST detect all seeded violations before pruning
        before = scan_source_tree(root, denied_list)
        if len(before) < 9:
            errors.append(
                f"self-test negative check failed: expected >= 9 violations before pruning, got {len(before)}: {before}"
            )

        # Prune synthetic tree
        stats = prune_tree(root, denied_list, sys_libs_list)

        # Positive test: auditor MUST report 0 violations after pruning
        after = scan_source_tree(root, denied_list)
        if after:
            errors.append(f"self-test positive check failed: residual violations after pruning: {after}")

        # Preservation test: GN shims, wrappers, and clean C++ files MUST survive
        for must_exist in (
            "third_party/zlib/BUILD.gn",
            "third_party/zlib/google/zip.cc",
            "base/pb_clean.cc",
        ):
            if not (root / must_exist).exists():
                errors.append(f"self-test preservation check failed: {must_exist} was erroneously deleted")
        if (root / "third_party/zlib/deflate.c").exists():
            errors.append("self-test unbundle check failed: bundled third_party/zlib/deflate.c survived pruning")

        print(
            "FSDG self-test complete: "
            f"caught_before={len(before)}, after_prune={len(after)}, stats={stats}"
        )
    return errors


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Audit Chromium source & policy for FSDG/Guix parity.")
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--tree", type=Path, default=None, help="Prepared Chromium src/ directory to scan")
    parser.add_argument("--self-test", action="store_true", help="Run synthetic FSDG prune+audit self-test")
    parser.add_argument("--report", type=Path, default=None, help="Optional Markdown report output path")
    args = parser.parse_args(argv)

    engine_dir = args.repo_root / "engine" / "ungoogled"
    policy_errors = check_repo_policy(args.repo_root)
    tree_errors: list[str] = []
    selftest_errors: list[str] = []

    if args.self_test:
        selftest_errors = run_self_test(engine_dir)
    if args.tree is not None:
        if not args.tree.is_dir():
            tree_errors.append(f"source tree directory does not exist: {args.tree}")
        else:
            tree_errors = scan_source_tree(args.tree, engine_dir / "fsdg_denied_paths.txt")

    all_errors = policy_errors + selftest_errors + tree_errors
    sys_libs = read_list(engine_dir / "system_libs.txt")
    denied = read_list(engine_dir / "fsdg_denied_paths.txt")

    report_lines = [
        "## FSDG & GNU Guix Parity Audit",
        "",
        f"- **Required GN FSDG invariants verified:** {len(REQUIRED_GN_FLAGS)} (`use_sysroot=false`, `enable_widevine=false`, `enable_library_cdms=false`, `safe_browsing_use_unrar=false`, zero Google APIs/toolchains)",
        "- **Modular Chromium configurations verified:** 12 (`linux-cef`, `linux-content`, `android-content` × `full`, `trimmed`, `hardened-no-jit`, `hardened-cfi`)",
        f"- **Unbundled system libraries (`system_libs.txt`):** {len(sys_libs)} (`{', '.join(sys_libs)}`)",
        f"- **Denied FSDG paths (`fsdg_denied_paths.txt`):** {len(denied)} (includes GNU Guix `%denied-files`, prebuilt toolchains, Widevine CDM, non-free unrar)",
        f"- **Repository policy check:** {'**PASS**' if not policy_errors else f'**FAIL ({len(policy_errors)})**'}",
    ]
    if args.self_test:
        report_lines.append(
            f"- **Synthetic blob prune+audit self-test:** {'**PASS**' if not selftest_errors else f'**FAIL ({len(selftest_errors)})**'}"
        )
    if args.tree is not None:
        report_lines.append(
            f"- **Prepared source tree binary/blob scan:** {'**PASS (0 blobs)**' if not tree_errors else f'**FAIL ({len(tree_errors)} violations)**'}"
        )

    if all_errors:
        report_lines.append("")
        report_lines.append("### Violations")
        for err in all_errors[:100]:
            report_lines.append(f"- {err}")

    report_text = "\n".join(report_lines) + "\n"
    print(report_text)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(report_text, encoding="utf-8")

    return 1 if all_errors else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
