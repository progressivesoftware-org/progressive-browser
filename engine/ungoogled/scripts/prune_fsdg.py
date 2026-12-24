#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""prune_fsdg.py: GNU Guix / FSF FSDG-grade source pruning for Chromium.

Runs after ungoogled-chromium pruning/patching and before gn gen:
  1. Removes every path listed in engine/ungoogled/fsdg_denied_paths.txt
     (Guix %denied-files, prebuilt Google toolchains/sysroots, Widevine CDM,
     non-free unrar, PGO binary profiles).
  2. Purges bundled C/C++ implementation sources for unbundled system libraries
     listed in engine/ungoogled/system_libs.txt while keeping GN build shims
     and metadata required by replace_gn_files.py.
  3. Purges stray prebuilt binary artifacts (.exe, .dll, .so, .a, .o, .dylib,
     .jar, .class, .dex, .wasm, .node, .pyc, .pyo, .crx) and ELF/PE/WASM
     magic-byte binaries from third_party/ so zero opaque blobs can enter
     the build.
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
from pathlib import Path

FORBIDDEN_EXTS = {
    ".exe",
    ".dll",
    ".so",
    ".a",
    ".o",
    ".obj",
    ".dylib",
    ".jar",
    ".class",
    ".dex",
    ".wasm",
    ".node",
    ".pyc",
    ".pyo",
    ".crx",
}

# Mapping from Chromium's replace_gn_files.py library keys to their bundled
# source directories (deleted while preserving GN/shim files).
SYSTEM_LIB_SOURCE_DIRS: dict[str, list[str]] = {
    "brotli": ["third_party/brotli/c", "third_party/brotli/dec", "third_party/brotli/enc"],
    "dav1d": ["third_party/dav1d/libdav1d/src"],
    "flac": ["third_party/flac/src"],
    "fontconfig": ["third_party/fontconfig/src"],
    "freetype": ["third_party/freetype/src"],
    "harfbuzz": ["third_party/harfbuzz-ng/src"],
    "libdrm": ["third_party/libdrm/src"],
    "libjpeg": ["third_party/libjpeg_turbo"],
    "libpng": ["third_party/libpng"],
    "libwebp": ["third_party/libwebp/src"],
    "libxml": ["third_party/libxml/src"],
    "libxslt": ["third_party/libxslt/src"],
    "opus": ["third_party/opus/src"],
    "zlib": ["third_party/zlib"],
    "zstd": ["third_party/zstd/src"],
}

# Files inside unbundled library dirs that Chromium's GN/shim layer needs to
# keep (mirroring Chromium's remove_bundled_libraries.py preservation logic).
KEEP_SUFFIXES = (".gn", ".gni", ".gyp", ".gypi", ".isolate", ".py")
KEEP_BASENAMES = {"README.chromium", "LICENSE", "COPYING", "OWNERS"}
KEEP_SUBDIRS = {"google"}  # e.g. third_party/zlib/google Chromium C++ wrapper


def read_list(path: Path) -> list[str]:
    if not path.exists():
        return []
    out: list[str] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        item = raw.split("#", 1)[0].strip()
        if item:
            out.append(item)
    return out


def is_binary_blob_magic(path: Path) -> bool:
    try:
        with path.open("rb") as f:
            head = f.read(8)
    except OSError:
        return False
    if len(head) < 4:
        return False
    # ELF executable/shared object, WebAssembly binary, Java class/Mach-O fat,
    # PE/DOS executable (MZ + PE-style header check via extension or standard stub)
    if head.startswith(b"\x7fELF"):
        return True
    if head.startswith(b"\x00asm"):
        return True
    if head.startswith(b"\xca\xfe\xba\xbe"):
        return True
    if head.startswith(b"MZ\x90\x00"):
        return True
    return False


def purge_bundled_lib_dir(root: Path, rel_dir: str) -> int:
    target = root / rel_dir
    if not target.exists():
        return 0
    removed = 0
    for dirpath, dirnames, filenames in os.walk(target, topdown=True):
        cur = Path(dirpath)
        # Preserve Chromium-authored wrappers like third_party/zlib/google
        dirnames[:] = [d for d in dirnames if d not in KEEP_SUBDIRS]
        for fn in filenames:
            if fn in KEEP_BASENAMES or fn.endswith(KEEP_SUFFIXES):
                continue
            fp = cur / fn
            try:
                fp.unlink()
                removed += 1
            except OSError:
                pass
    return removed


def prune_tree(
    src_dir: Path,
    denied_list: Path,
    system_libs_list: Path | None,
) -> dict[str, int]:
    stats = {
        "denied_removed": 0,
        "unbundled_files_removed": 0,
        "binary_blobs_removed": 0,
    }

    # 1. Remove all FSDG denied paths (GNU Guix %denied-files + Google blobs).
    for rel in read_list(denied_list):
        target = src_dir / rel
        if target.is_symlink() or target.is_file():
            target.unlink()
            stats["denied_removed"] += 1
        elif target.is_dir():
            shutil.rmtree(target)
            stats["denied_removed"] += 1

    # 2. Purge bundled C/C++ sources for unbundled system libraries (Linux).
    if system_libs_list is not None:
        for lib in read_list(system_libs_list):
            for rel_dir in SYSTEM_LIB_SOURCE_DIRS.get(lib, []):
                stats["unbundled_files_removed"] += purge_bundled_lib_dir(src_dir, rel_dir)

    # 3. Sweep third_party/ for any residual opaque binary blobs.
    skip_top = {"out", ".git", "cef"}
    for dirpath, dirnames, filenames in os.walk(src_dir, topdown=True):
        rel_cur = Path(dirpath).relative_to(src_dir)
        if not rel_cur.parts:
            dirnames[:] = [d for d in dirnames if d not in skip_top]
        for fn in filenames:
            fp = Path(dirpath) / fn
            if fp.is_symlink():
                continue
            ext = fp.suffix.lower()
            if ext in FORBIDDEN_EXTS or is_binary_blob_magic(fp):
                try:
                    fp.unlink()
                    stats["binary_blobs_removed"] += 1
                except OSError:
                    pass

    return stats


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Prune non-FSDG files and binary blobs.")
    parser.add_argument("--src", required=True, type=Path, help="Chromium src/ directory")
    parser.add_argument(
        "--denied-list",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "fsdg_denied_paths.txt",
    )
    parser.add_argument(
        "--system-libs",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "system_libs.txt",
    )
    parser.add_argument(
        "--skip-system-libs",
        action="store_true",
        help="Keep bundled pure-FOSS third_party sources (used for Android cross-builds)",
    )
    args = parser.parse_args(argv)
    if not args.src.is_dir():
        print(f"ERROR: source directory not found: {args.src}", file=sys.stderr)
        return 2
    stats = prune_tree(
        args.src,
        args.denied_list,
        None if args.skip_system_libs else args.system_libs,
    )
    print(
        "FSDG pruning complete: "
        f"denied_paths={stats['denied_removed']}, "
        f"unbundled_files={stats['unbundled_files_removed']}, "
        f"binary_blobs={stats['binary_blobs_removed']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
