#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Generate the toolchain manifest for one Android ABI from
android/toolchain-sources.json and android/abis.json."""
import argparse
import json
import re
from pathlib import Path

ANDROID = Path(__file__).resolve().parent.parent / 'android'


def manifest_for(abi, api=None, chromium_ndk=False):
    base = json.loads((ANDROID / 'toolchain-sources.json').read_text())
    chosen = json.loads((ANDROID / 'abis.json').read_text())[abi]
    target_api = api if api is not None else base['target']['api']
    base['target'] = {**chosen['target'], 'api': target_api}
    asm = re.compile(r'^libc/kernel/uapi/asm-[^/]+/asm$')
    base['headers'] = [
        {**entry, 'find': f"libc/kernel/uapi/{chosen['kernel-asm']}/asm"} if asm.match(entry['find']) else entry
        for entry in base['headers']]
    if chromium_ndk:
        # Extend pure-FOSS AOSP sources/headers/stubs for Chromium //content/
        # (jnigraphics, mediandk, camera2ndk, vulkan) using the exact same pinned
        # AOSP android-14.0.0_r75 commits already declared in toolchain-sources.json.
        extra_paths = {
            'base': ['native/graphics/jni'],
            'native': ['vulkan/libvulkan'],
            'av': ['media/ndk', 'camera/ndk'],
        }
        for src in base['sources']:
            add = extra_paths.get(src['name'])
            if add:
                for p in add:
                    if p not in src['paths']:
                        src['paths'].append(p)
        base['headers'].extend([
            {
                'find': 'media/ndk/include/media',
                'into': 'media',
                'require': ['media/NdkMediaCodec.h'],
                'source': 'av',
            },
            {
                'find': 'camera/ndk/include/camera',
                'into': 'camera',
                'require': ['camera/NdkCameraManager.h'],
                'source': 'av',
            },
        ])
        base['stubs'].extend([
            {
                'file': 'libjnigraphics.map.txt',
                'library': 'jnigraphics',
                'source': 'base',
                'verify': ['AndroidBitmap_getInfo', 'AndroidBitmap_lockPixels', 'AndroidBitmap_unlockPixels'],
            },
            {
                'file': 'libmediandk.map.txt',
                'library': 'mediandk',
                'source': 'av',
                'verify': ['AImageReader_acquireLatestImage'],
            },
            {
                'file': 'libcamera2ndk.map.txt',
                'library': 'camera2ndk',
                'source': 'av',
                'verify': ['ACameraCaptureSession_capture'],
            },
            {
                'file': 'libvulkan.map.txt',
                'library': 'vulkan',
                'source': 'native',
                'verify': ['vkAllocateMemory', 'vkAllocateCommandBuffers'],
            },
        ])
    return base


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--abi', required=True, choices=sorted(json.loads((ANDROID / 'abis.json').read_text())))
    parser.add_argument('--api', type=int, default=None, help='Override target Android API level (default: 21)')
    parser.add_argument('--chromium-ndk', action='store_true',
                        help='Include Chromium //content/ AOSP NDK stubs (jnigraphics, mediandk, camera2ndk, vulkan)')
    parser.add_argument('--out', type=Path)
    parser.add_argument('--field', choices=['sysroot-triple'])
    args = parser.parse_args()
    manifest = manifest_for(args.abi, api=args.api, chromium_ndk=args.chromium_ndk)
    if args.field == 'sysroot-triple':
        print(manifest['target'].get('sysroot-triple', manifest['target']['triple']))
    if args.out:
        args.out.write_text(json.dumps(manifest, indent=2) + '\n')


if __name__ == '__main__':
    main()
