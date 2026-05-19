# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What This Project Is

Vita3K is an experimental PlayStation Vita emulator written in C++20, targeting Windows, Linux, macOS, and Android. It uses HLE (High-Level Emulation) to implement Vita OS APIs rather than emulating the kernel directly.

## Build Commands

**Configure** (build output goes to `build/<preset-name>/`):
```sh
# Linux (recommended)
cmake --preset linux-ninja-clang

# macOS
cmake --preset macos-xcode

# Windows (from x64 Native Tools Command Prompt)
cmake --preset windows-vs2022
```

List available presets for your platform: `cmake --list-presets`

**Build:**
```sh
cmake --build build/linux-ninja-clang
# For specific build type:
cmake --build build/linux-ninja-clang --config Debug
```

**Run tests:**
```sh
ctest --test-dir build/linux-ninja-clang
# Run a specific test binary directly:
./build/linux-ninja-clang/bin/module-tests
./build/linux-ninja-clang/bin/mem-tests
```

**Format code** (required before submitting PRs — CI enforces it):
```sh
./format.sh   # Linux/macOS: runs clang-format on vita3k/ and tools/
format.bat    # Windows
```

After cloning or switching branches, always update submodules:
```sh
git submodule update --init --recursive
```

## Architecture Overview

### Central State: `EmuEnvState`

`vita3k/emuenv/include/emuenv/state.h` defines `EmuEnvState`, which is the single root object passed everywhere. It owns all subsystem states as `unique_ptr` members (private), but exposes them as public references. Every subsystem function receives `EmuEnvState &emuenv` and accesses `emuenv.kernel`, `emuenv.mem`, `emuenv.io`, `emuenv.gxm`, `emuenv.renderer`, etc.

### Guest Memory and Pointers

The PS Vita has a 32-bit address space. `vita3k/mem/include/mem/ptr.h` defines `Ptr<T>`, a typed wrapper around a 32-bit guest address. To get the host pointer: `ptr.get(mem)`. Never store raw host pointers to guest memory across calls — always use `Ptr<T>`.

### HLE Module System

`vita3k/modules/` contains one directory per Vita library (e.g., `SceLibKernel/`, `SceGxm/`). Each file implements the Vita API functions using macros from `vita3k/module/include/module/module.h`:

- `EXPORT(ret, name, ...)` — defines and registers a function implementation
- `UNIMPLEMENTED()` — logs a warning and returns 0 for unimplemented functions
- `STUBBED(info)` — logs a warning with context for partially-stubbed functions
- `CALL_EXPORT(name, ...)` — calls another export from within a module
- `LIBRARY_INIT(name)` — runs once when a library is first loaded

The bridge system in `vita3k/module/include/module/bridge.h` automatically marshals ARM register arguments to C++ function parameters using template metaprogramming. NID-to-function dispatch is driven by `vita3k/nids/include/nids/nids.inc` (X-macro format: `NID(function_name, 0xHEXNID)`).

### CPU Emulation

`vita3k/cpu/` wraps [dynarmic](https://github.com/merryhime/dynarmic) for JIT-compiled ARM32/Thumb emulation. The interface in `vita3k/cpu/include/cpu/functions.h` provides `run()`, `step()`, register read/write, and JIT cache invalidation. Each emulated thread has its own `CPUState`.

### Renderer

`vita3k/renderer/` implements dual backends:
- **OpenGL** (`src/gl/`, `include/renderer/gl/`)
- **Vulkan** (`src/vulkan/`, `include/renderer/vulkan/`)

Both backends consume a command queue (`renderer::State::command_buffer_queue`) that is filled by GXM API calls and drained by `renderer::process_batches()` on the main thread each frame.

### Shader Recompiler

`vita3k/shader/` translates GXP (the Vita's native shader format) to SPIR-V, which is then consumed by the Vulkan backend or converted to GLSL for OpenGL. The main entry point is `vita3k/shader/include/shader/spirv_recompiler.h`. The translator lives in `vita3k/shader/src/translator/` split by instruction category (alu, data, texture, etc.).

### Main Loop

`vita3k/main.cpp` is the entry point. The flow is:
1. Init config → init SDL → `app::init(emuenv)` (sets up all subsystems)
2. Show GUI home screen until user selects an app
3. `load_app()` → `run_app()` to start the game
4. Each frame: `renderer::process_batches()` → `render_frame()` → ImGui overlay → `swap_window()`

## Key Conventions

### Logging

Use macros from `vita3k/util/include/util/log.h` (backed by spdlog):
```cpp
LOG_INFO("message {}", value);
LOG_WARN("message");
LOG_ERROR("...");
LOG_WARN_ONCE("only logs once per run");
```

### Adding a New HLE Function

1. Find the correct module directory under `vita3k/modules/Sce*/`
2. Add the function using `EXPORT(return_type, function_name, arg1_type arg1, ...)` 
3. Add its NID entry to `vita3k/nids/include/nids/nids.inc` as `NID(function_name, 0xNID)`
4. Use `UNIMPLEMENTED()` initially; replace with a real implementation as needed

### Code Style

The project uses a WebKit-based clang-format style (see `.clang-format`):
- 4-space indentation, no tabs
- No column limit
- Pointer/reference right-aligned: `T *ptr`, `T &ref`
- Function opening brace on a new line; control-flow braces attached
- Includes sorted by clang-format

### Tracy Profiling

Tracy profiling is enabled automatically in Debug and RelWithDebInfo builds (not Release). Each HLE module file should declare `TRACY_MODULE_NAME(SceModuleName)` at the top to enable per-module profiling granularity.

## Notable External Dependencies

| Dependency | Purpose |
|---|---|
| `dynarmic` | ARM JIT CPU emulation |
| `SPIRV-Cross` | SPIR-V to GLSL/MSL cross-compilation |
| `glslang` | GLSL compilation to SPIR-V |
| `SDL3` | Window/input/audio abstraction |
| `imgui` | GUI (app selector, settings, overlays) |
| `ffmpeg` | Video/audio codec decoding |
| `cubeb` | Cross-platform audio output |
| `boost` | Filesystem, program options (auto-compiled if not found) |
| `capstone` | ARM disassembler (for debugger) |
| `tracy` | Performance profiler (Debug/RelWithDebInfo only) |
| `fmt` / `spdlog` | Formatting and logging |
