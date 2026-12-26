// SPDX-License-Identifier: AGPL-3.0-only
// Progressive Browser — V8 WasmModuleCompilation stubs for hardened-no-jit.
//
// Upstream Chromium 158 / V8 omits v8::WasmModuleCompilation definitions when
// v8_enable_webassembly = false, while Blink's script_streamer.cc and
// module_script_loader.cc still reference them. In hardened-no-jit builds
// (PB_CONTENT_JITLESS == 1, v8_enable_webassembly = false), provide safe
// no-op/error stubs so libpb_content.so links cleanly with zero Wasm support.

#if defined(PB_CONTENT_JITLESS) && PB_CONTENT_JITLESS

#include "v8/include/v8-exception.h"
#include "v8/include/v8-primitive.h"
#include "v8/include/v8-wasm.h"

namespace v8 {

class WasmModuleCompilation::Impl {};

WasmModuleCompilation::WasmModuleCompilation(const CompileOptions&)
    : impl_(nullptr) {}

WasmModuleCompilation::~WasmModuleCompilation() = default;

void WasmModuleCompilation::OnBytesReceived(const uint8_t*, size_t) {}

void WasmModuleCompilation::Finish(
    Isolate* isolate,
    const ModuleCachingCallback&,
    const std::function<
        void(std::variant<Local<WasmModuleObject>, Local<Value>>)>&
        resolution_callback) {
  if (resolution_callback && isolate) {
    resolution_callback(Exception::Error(String::NewFromUtf8Literal(
        isolate,
        "WebAssembly is disabled in Progressive Browser hardened-no-jit "
        "profile")));
  }
}

void WasmModuleCompilation::Abort() {}

void WasmModuleCompilation::SetHasCompiledModuleBytes() {}

void WasmModuleCompilation::SetMoreFunctionsCanBeSerializedCallback(
    std::function<void(CompiledWasmModule)>) {}

void WasmModuleCompilation::SetUrl(const char*, size_t) {}

}  // namespace v8

#endif  // defined(PB_CONTENT_JITLESS) && PB_CONTENT_JITLESS
