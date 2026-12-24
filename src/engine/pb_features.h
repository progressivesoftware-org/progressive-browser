// SPDX-License-Identifier: AGPL-3.0-only
// pb_features.h: compile-time modular feature switches shared across engine
// backends (cef, nojs, stub) and platforms (Linux desktop, Android).
#ifndef PB_FEATURES_H
#define PB_FEATURES_H

#ifndef PB_ENABLE_JS
#define PB_ENABLE_JS 1
#endif

#ifndef PB_ENABLE_EXTENSIONS
#if PB_ENABLE_JS
#define PB_ENABLE_EXTENSIONS 1
#else
#define PB_ENABLE_EXTENSIONS 0
#endif
#endif

#ifndef PB_ENABLE_IMAGE_FILTER
#define PB_ENABLE_IMAGE_FILTER 1
#endif

#ifndef PB_ENABLE_CONTAINERS
#define PB_ENABLE_CONTAINERS 1
#endif

#ifndef PB_ENABLE_TLS
#define PB_ENABLE_TLS 1
#endif

#endif // PB_FEATURES_H
