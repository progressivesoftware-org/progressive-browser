;;; SPDX-License-Identifier: AGPL-3.0-only
;;;
;;; GNU Guix package & development environment definition for Progressive Browser
;;; (FSDG-compliant, pure FOSS system toolchain and unbundled libraries).
;;;
;;; Usage on GNU Guix:
;;;   # Enter a pure FSDG build/audit shell with zero Google prebuilt binaries:
;;;   guix shell -D -f contrib/guix/progressive-browser.scm
;;;
;;;   # Build the native C++26/Skia Firefox-style shell against Guix's pure FOSS stack:
;;;   guix build -f contrib/guix/progressive-browser.scm

(use-modules (guix packages)
             (guix gexp)
             (guix git-download)
             (guix build-system cmake)
             ((guix licenses) #:prefix license:)
             (gnu packages audio)
             (gnu packages bison)
             (gnu packages build-tools)
             (gnu packages compression)
             (gnu packages flex)
             (gnu packages fontutils)
             (gnu packages gl)
             (gnu packages glib)
             (gnu packages gperf)
             (gnu packages gtk)
             (gnu packages image)
             (gnu packages linux)
             (gnu packages llvm)
             (gnu packages ninja)
             (gnu packages node)
             (gnu packages nss)
             (gnu packages pkg-config)
             (gnu packages pulseaudio)
             (gnu packages python)
             (gnu packages rust)
             (gnu packages rust-apps)
             (gnu packages sdl)
             (gnu packages video)
             (gnu packages xdisorg)
             (gnu packages xiph)
             (gnu packages xml)
             (gnu packages xorg))

(define-public progressive-browser
  (package
    (name "progressive-browser")
    (version "0.4.0-preview")
    (source
     (local-file "../.."
                 "progressive-browser-checkout"
                 #:recursive? #t
                 #:select? (lambda (file stat)
                             (not (or (string-contains file "/.git")
                                      (string-contains file "/build"))))))
    (build-system cmake-build-system)
    (arguments
     (list
      #:tests? #f
      #:configure-flags
      #~(list "-DCMAKE_BUILD_TYPE=Release"
              "-DPB_CEF=OFF"
              "-DPB_GL=OFF"
              "-DCMAKE_C_COMPILER=clang"
              "-DCMAKE_CXX_COMPILER=clang++")
      #:phases
      #~(modify-phases %standard-phases
          (add-after 'unpack 'verify-fsdg-policy
            (lambda _
              (invoke "python3"
                      "engine/ungoogled/scripts/audit_fsdg_sources.py"
                      "--repo-root" "."
                      "--self-test"))))))
    (native-inputs
     (list bison
           clang
           flex
           gn
           gperf
           lld
           ninja
           node
           pkg-config
           python-wrapper
           rust
           rust-bindgen-cli))
    ;; Unbundled FOSS system libraries matching engine/ungoogled/system_libs.txt
    ;; and GNU Guix's own gnu/packages/chromium.scm baseline.
    (inputs
     (list alsa-lib
           at-spi2-core
           brotli
           cairo
           dav1d
           eudev
           flac
           fontconfig
           freetype
           glib
           harfbuzz
           libdrm
           libjpeg-turbo
           libpng
           libwebp
           libxcomposite
           libxdamage
           libxfixes
           libxml2
           libxrandr
           libxslt
           mesa
           nss
           opus
           pango
           pipewire
           pulseaudio
           sdl3
           zlib
           zstd))
    (home-page "https://github.com/progressivesoftware-org/progressive-browser")
    (synopsis "Privacy-first Chromium fork with a native 1:1 multi-era Firefox C++26 UI")
    (description
     "Progressive Browser pairs a privacy-hardened, FSDG-audited ungoogled Chromium
engine (zero Google toolchains/sysroots, zero Widevine/CDM/EME, aggressive
system library unbundling) with a pure C++26/Skia multi-era Firefox desktop
interface (Proton, Nova, Photon, and Australis).")
    (license license:agpl3)))

progressive-browser
