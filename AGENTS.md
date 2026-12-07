# AGENTS.md

## 1. Project identity and mission

VYKRON is a native Windows media-player project intended to provide fast, reliable playback with broad media-format support and useful playback, rendering, and media-processing tools.

The primary engineering priorities, in order, are:

1. **Correctness and stability** — reliable playback, correct A/V synchronization, safe resource ownership, and predictable shutdown.
2. **Performance** — fast startup, responsive seeking and UI, efficient CPU/GPU use, and minimal unnecessary data transfers.
3. **Compatibility** — preserve existing media support, settings, controls, and both supported rendering paths.
4. **Maintainability** — make focused, understandable changes without destabilizing working code.
5. **New features** — add features only when they do not compromise the priorities above.

Do not sacrifice playback correctness or stability for a benchmark improvement, shorter code, or a speculative optimization.

## 2. Repository discovery: inspect before assuming

The available project snapshot used to write this guide contained `main.cpp`, a large C++ translation unit combining much of the Win32 UI, playback engine, rendering, settings integration, and FFmpeg helper functionality. That snapshot did **not** include build-system files, tests, CI configuration, or the implementation of `settings.h`.

These are snapshot facts, not a promise that the current checkout is still arranged that way. **The actual repository on disk is the source of truth.** At the start of a task:

1. Inspect the repository root and its current Git status.
2. List the relevant source files, headers, build files, scripts, tests, and documentation.
3. Read the relevant declarations, implementations, includes, and important callers before changing code.
4. Check whether this guide or the project structure has become outdated. Do not blindly follow stale file names, line numbers, or architecture notes.
5. Do not assume CMake, Visual Studio project files, vcpkg, a particular compiler, or a particular build command exists. Discover the real configuration first.
6. Do not invent missing files, APIs, settings keys, compiler flags, dependency versions, or runtime behavior.

If an essential file or environment detail is unavailable, state exactly what is missing and what can still be checked. Do not present an assumption as a verified fact.

## 3. Known architecture and compatibility boundaries

The supplied source snapshot describes the following implementation. Verify each detail against the current checkout before making architecture-level changes.

- **Platform:** native Windows desktop application using Win32 APIs for the window, dialogs, menus, input, and file handling.
- **Language:** C++.
- **Media framework:** FFmpeg libraries for demuxing, decoding, filtering, resampling, and media/image support. The source expects FFmpeg **5.1 or newer**; check the actual linked build before relying on newer APIs.
- **Primary video presentation:** Direct3D 11 / DXGI.
- **Hardware video decoding:** D3D11VA where supported by the media, decoder, driver, and FFmpeg build.
- **Audio output:** WinMM `waveOut`. Audio is the master clock when an audio stream exists; use wall-clock timing when there is no audio stream.
- **Optional rendering path:** Vulkan hardware-context support and libplacebo rendering, compiled only when the required headers/libraries and project feature guards permit it. The non-Vulkan build must remain supported.
- **Settings:** a `vyk` namespace exposed through `settings.h` in the supplied snapshot. Its implementation/schema was not included in that snapshot.
- **External FFmpeg jobs:** proxy/transcode helpers use `ffmpeg.exe`; the supplied source expects it beside `vykron.exe`. Verify the current path-resolution and packaging behavior before changing it.
- **Application entry point in the supplied snapshot:** `wWinMain`.
- **Version fallback in the supplied snapshot:** `0.1.0` through `VYKRON_VERSION`.

The supplied snapshot uses Vulkan-related feature guards. Inspect the actual preprocessor definitions and build configuration before adding or changing guards. Do not introduce a new feature macro or make Vulkan a mandatory dependency by accident.

## 4. Core engineering invariants

These are important behavioral contracts. Preserve them unless the task explicitly changes the design and the consequences are understood and tested.

### 4.1 Playback timing and A/V synchronization

- Keep the existing A/V synchronization model intact unless a synchronization redesign is explicitly requested.
- When audio is present, audio remains the master clock. When there is no audio stream, use the established wall-clock fallback.
- Seeking must invalidate stale queued work. Old video frames or audio data must not leak into playback after a seek.
- Reset or resynchronize the relevant decoder, resampler, clock, and queue state as required by the existing design.
- Check behavior when seeking during playback, seeking repeatedly, seeking near the end of a file, and seeking after pause/resume.
- Do not fix visible sync symptoms by adding arbitrary delays or weakening timestamp handling without identifying the underlying cause.

### 4.2 Threading and shared state

Playback timing, decoding, rendering, thumbnails, statistics, audio output, UI callbacks, and FFmpeg helper jobs may interact across threads.

Before changing concurrency-sensitive code:

1. Identify every thread that reads or writes the relevant state.
2. Trace the producer/consumer relationship and the lifetime of the data being passed.
3. Identify the existing synchronization mechanism: mutex, condition variable, atomic, message, event, or thread ownership.
4. Check what happens during seek, media replacement, cancellation, window destruction, and application shutdown.
5. Verify that locks are not held across blocking operations or callbacks that can re-enter the same code unless the existing design explicitly requires it.

Rules:

- Do not introduce unsynchronized cross-thread access to shared state.
- Do not assume that a variable is safe because it is declared globally or is usually read on one thread.
- Document the owning thread and synchronization whenever adding or materially changing shared state.
- Avoid holding broad locks during decoding, rendering, file I/O, process waits, or other potentially long operations.
- Check condition-variable predicates and wake-up paths, including shutdown and cancellation.
- Do not detach a worker thread if it can access application-owned state after that state is destroyed.
- Ensure worker threads are stopped and joined, or otherwise safely completed, before destroying resources they may use.
- Test repeated open/close/seek cycles, not only one successful playback.

### 4.3 Resource ownership and lifetime

Respect the ownership rules of every subsystem:

- **FFmpeg:** follow reference-counting and allocation rules for `AVFrame`, `AVPacket`, `AVBufferRef`, codec contexts, format contexts, hardware-device contexts, and filter/resampler objects. Pair allocation/reference operations with the appropriate unref/free operations.
- **COM / Direct3D / DXGI:** respect COM ownership and lifetime. Use the ownership style already established in the relevant code (including `ComPtr` where applicable). Check device, context, texture, view, and swap-chain lifetime during resize and shutdown.
- **Vulkan / libplacebo:** destroy objects in a valid dependency order. Do not destroy a device, instance, or renderer while dependent resources or worker operations can still use it.
- **WinMM audio:** verify buffer/header ownership and completion behavior before freeing or reusing audio buffers.
- **Windows handles:** close handles exactly once and only after all users have stopped accessing them.

For every changed initialization path, inspect both successful initialization and partial-failure cleanup. A failure halfway through setup must not leak resources or leave a half-valid state that later code treats as initialized.

### 4.4 GPU paths and pixel formats

- D3D11VA-decoded frames are intended to remain GPU-backed through D3D11 presentation.
- Vulkan frames should remain on the GPU while the Vulkan renderer is active.
- Avoid CPU readbacks, GPU-to-CPU-to-GPU transfers, unnecessary texture copies, and avoidable pixel-format conversions in normal playback.
- Do not assume that a hardware decoder is active merely because hardware-device initialization succeeded. Verify the selected decoder, frame format, and actual presentation path.
- Keep software decoding available as a valid path and fallback where supported.
- Preserve correct handling of the pixel formats and bit depths actually supported by the renderer (including formats such as NV12/P010 where present in the current implementation).
- Check resize, device-loss, initialization-failure, and backend-fallback behavior.
- Never silently report that a backend initialized successfully if its renderer or required resources failed to initialize.

A GPU readback may be appropriate for a specific feature or fallback, but it must be intentional, bounded, and documented. Measure its impact rather than assuming it is harmless.

### 4.5 UI responsiveness and Win32 behavior

- Keep demuxing, decoding, thumbnail generation, statistics work, and long FFmpeg jobs off the UI thread.
- UI callbacks should remain short and responsive. Use the existing messaging and synchronization patterns to communicate with workers.
- Preserve established keyboard shortcuts, mouse-wheel behavior, menus, command IDs, dynamic command ranges, and fullscreen behavior unless the task explicitly changes them.
- Check for command-ID collisions and ensure settings/key-dispatch code receives the intended events.
- Check resize and display-scaling behavior when touching rendering or layout code.
- Do not send window messages to a destroyed or invalid window. Check the lifetime of the target window before posting asynchronous results.

### 4.6 Settings and user-data compatibility

- Use the existing `vyk` settings API and existing setting identifiers.
- Do not rename setting keys, change defaults, or alter persistence semantics as an incidental part of an unrelated change.
- Consider existing user configuration when changing a setting's type, meaning, or default.
- Handle absent, malformed, or out-of-range stored values using the validation conventions already present in the project.
- Do not silently reset a user's configuration because one new field is missing or invalid.

### 4.7 Paths, Unicode, and external processes

- VYKRON is a Unicode Windows application. Prefer wide-character Win32 APIs and `std::filesystem::path` for filesystem work, following surrounding conventions.
- Do not convert arbitrary Windows paths to narrow strings using the active code page.
- Quote and escape external process arguments correctly. Do not build a command line by naïvely concatenating untrusted paths or filenames.
- Check process creation, exit status, cancellation, stderr/stdout handling, and process/pipe handle cleanup.
- Do not overwrite existing user files without an explicit, intentional overwrite policy and appropriate user-facing behavior.
- Verify how `ffmpeg.exe` is located and packaged before modifying proxy/transcode behavior. Do not silently introduce a PATH-only dependency if the current application expects a bundled executable.

## 5. Required agent workflow

Follow this workflow for code changes. A small documentation-only change may use a proportionally lighter version, but the same honesty and review requirements still apply.

### Phase A — Understand

1. Read the user's request and identify the intended behavior and scope.
2. Inspect Git status. Preserve all pre-existing user changes.
3. Inspect the relevant files, declarations, callers, worker interactions, and build configuration.
4. Trace relevant success, error, cancellation, and shutdown paths.
5. Identify compatibility requirements and likely regression areas.
6. If the request is ambiguous in a way that could cause a destructive or architecture-changing implementation, ask one focused question. Otherwise make the smallest reasonable assumption and state it.

### Phase B — Plan

Before a non-trivial change, briefly state:

- what is wrong or what behavior is being added;
- the evidence supporting that conclusion;
- which files/functions need to change;
- important side effects and risks;
- how the change will be validated.

Distinguish clearly between:

- **Confirmed defect:** directly supported by code, reproducible behavior, or test evidence.
- **Potential risk:** plausible issue that still needs verification.
- **Optimization opportunity:** a measurable or suspected performance improvement, not necessarily a bug.

Do not label a suspicion as a confirmed bug.

### Phase C — Implement

- Make the smallest complete change that solves the requested problem.
- Keep changes focused; do not bundle unrelated cleanup, renaming, formatting, or feature work.
- Follow the existing local style and architecture unless the task explicitly calls for a change.
- Preserve public behavior and compatibility by default.
- Handle error paths and partial initialization, not only the happy path.
- Add or update tests where the repository has an appropriate test framework.
- Do not add a dependency, build system, abstraction layer, or broad refactor merely because it is convenient for the agent.

### Phase D — Review and validate

After editing:

1. Review the complete diff, not just the edited lines.
2. Check for accidental changes, stale declarations, missed call sites, and unrelated modifications.
3. Check ownership, cleanup, synchronization, invalid states, and failure paths affected by the change.
4. Build with the repository's real Windows configuration when that environment is available.
5. Run relevant automated tests and focused manual checks when possible.
6. If a build or test cannot be run, say why. Do not imply it passed.
7. For performance work, compare before/after results under equivalent conditions.

### Phase E — Report

Finish with a concise, factual report containing:

- what changed and why;
- files/functions changed;
- build and tests actually performed, with results;
- what was not tested or could not be verified;
- remaining risks or follow-up work, if any.

Never claim that code was built, executed, benchmarked, or tested unless it actually was. Never claim a bug is fixed solely because code was edited.

## 6. C++ coding conventions

- Match the style of the surrounding code. Four-space indentation is common in the supplied source; follow the current file's local style rather than reformatting it wholesale.
- Keep helpers narrowly scoped; use `static` for translation-unit-local helpers where appropriate.
- Prefer clear, explicit ownership and lifetime over clever abstractions.
- Reuse established constants, settings accessors, error-reporting helpers, and resource wrappers instead of creating duplicate sources of truth.
- Validate dimensions, indices, timestamps, stream indices, frame sizes, and external input before using them.
- Check return values from Win32, COM, FFmpeg, D3D11, Vulkan, and WinMM operations. Follow the surrounding error and cleanup conventions.
- Avoid undefined behavior, unchecked narrowing conversions, integer overflow in buffer-size calculations, and assumptions about alignment or pixel-plane dimensions.
- Avoid unnecessary copies and allocations in hot paths, but do not obscure ownership to remove a copy without measuring and validating the result.
- Keep comments useful: explain non-obvious invariants, ownership, synchronization, or compatibility constraints. Do not add comments that merely paraphrase the next line of code.
- Remove dead code only when its lack of use has been verified across the actual repository and build variants.

## 7. Performance and optimization policy

**Profile before optimizing.** First establish which part of the pipeline is actually limiting performance.

For meaningful performance work:

1. Define the metric: startup time, open time, seek latency, decode FPS, render time, dropped frames, CPU usage, GPU usage, memory, VRAM, or responsiveness.
2. Record a baseline with the same media, settings, backend, resolution, frame rate, and test procedure.
3. Identify the bottleneck with profiling, counters, or a targeted experiment.
4. Change one major variable at a time where practical.
5. Repeat the same measurement and compare results.
6. Check correctness and stability after the optimization.

Prioritize likely high-impact areas over cosmetic micro-optimizations. In playback-critical paths, pay particular attention to:

- avoidable GPU readbacks and CPU/GPU transfers;
- unnecessary pixel-format conversion and texture copies;
- repeated allocations or thread creation per frame;
- queue backpressure and unbounded buffering;
- expensive thumbnail work competing with active playback;
- lock contention and long critical sections;
- redundant decoding or work that continues after seek/cancel;
- unnecessary work on the UI thread.

Do not:

- optimize a code path without establishing that it matters;
- use a single benchmark result as proof of a general improvement;
- increase queue sizes indefinitely to hide a throughput problem;
- reduce synchronization or validation to improve a benchmark;
- change decode quality, pixel format, frame timing, or audio behavior silently;
- claim a speedup without comparable measurements.

Document meaningful trade-offs, including cases where a faster path uses more memory or supports fewer formats.

## 8. FFmpeg and media-processing work

- Check the FFmpeg version and build configuration actually used by the project before using APIs or assuming codec/hardware support.
- Distinguish demuxing, decoding, filtering, resampling, hardware-frame transfer, and presentation. A failure in one stage should not be misdiagnosed as a failure in another.
- Check all relevant FFmpeg return codes and propagate useful error information.
- Respect packet/frame reference ownership and the required flush/reinitialization behavior around seeks and stream changes.
- Ensure all queues and buffers have intentional limits and that backpressure/shutdown behavior is defined.
- Hardware decoding support depends on the codec, profile, pixel format, driver, GPU, and FFmpeg build; do not promise support based only on the file extension.
- Keep proxy/transcode work cancellable and independent of the UI thread. Verify progress reporting, process exit handling, cancellation, cleanup, and application shutdown.
- Preserve the original input and avoid accidental overwrite of output files.
- For media compatibility issues, record the relevant container, codec, profile, pixel format, bit depth, dimensions, frame rate, audio streams, and FFmpeg error/output when available. Do not diagnose solely from a filename extension.

## 9. Build, dependencies, and packaging

There is not enough information in the original supplied snapshot to prescribe a reliable build command. Before building or documenting build instructions:

1. Inspect the current repository for `.sln`, `.vcxproj`, `CMakeLists.txt`, presets, build scripts, package manifests, and CI workflows.
2. Identify the actual compiler/toolset, Windows SDK, target architecture, configuration, and language standard.
3. Confirm that FFmpeg headers and libraries match the version and architecture expected by the project.
4. Confirm the Windows system libraries and multimedia components required by the actual source are linked.
5. Check the optional Vulkan configuration separately from the non-Vulkan configuration.
6. Check runtime DLLs, FFmpeg helper executables, and other assets required beside the application executable.
7. Verify that the packaged application can run on a clean Windows environment that does not have the developer's PATH or development dependencies.

Do not invent compiler commands or claim a portable package is complete without checking its contents and runtime dependencies.

When changing dependencies:

- Prefer the project's existing dependency-management approach.
- Avoid adding a dependency for functionality already available through the current stack unless there is a clear reason.
- Check license and redistribution requirements before bundling or distributing third-party binaries.
- Keep x64/x86 and Debug/Release configurations consistent.
- Do not change FFmpeg build options or licensing configuration casually; they can affect both codec availability and redistribution obligations.

## 10. Testing and regression checks

Use automated tests when the repository provides them. For playback and rendering changes, manual validation on Windows remains important.

### Basic application behavior

- Startup, empty state, and clean exit.
- Open media through the UI and, if supported, command-line file opening.
- Open a second file while another is playing.
- Handle unsupported, corrupt, truncated, and inaccessible files gracefully.
- Verify error messages and recovery after a failed open.

### Playback and controls

- Video with audio, video-only, audio-only, and still images.
- Pause/resume and repeated pause/resume.
- Forward/backward seeking, seeking during playback, and seeking near end-of-file.
- Frame stepping and playback-speed changes, where supported.
- Volume, mute, repeat, playlist, and other existing playback controls.
- Verify that stale audio/video does not appear after a seek or media replacement.

### Rendering and hardware paths

- Software decoding.
- D3D11VA decoding where supported.
- Vulkan decode/render only when the current build and system support it.
- Non-Vulkan build and fallback behavior.
- Resize, fullscreen transitions, display scaling, and repeated window transitions.
- Relevant pixel formats, bit depths, subtitles, and video filters.
- Backend initialization failure and fallback behavior.

### Reliability and lifecycle

- Repeated open/close/open sequences.
- Repeated seeks in both directions.
- Close the application while playback is active.
- Close the application while thumbnails or statistics are running.
- Close the application while an FFmpeg helper job is active.
- Cancel a proxy/transcode job and verify process and temporary-file cleanup.
- Test long playback and large/high-resolution media for memory growth, queue limits, dropped frames, and synchronization drift.

### Suggested media coverage

Use representative files available to the tester; do not assume every codec is supported by every build. A useful compatibility set includes common H.264, HEVC, AV1, VP9, ProRes, and DNxHR video; AAC, MP3, WAV/PCM, FLAC, and Opus audio; and MP4, MKV, MOV, AVI, and WebM containers. Include subtitles and images where those features are implemented.

Record the exact test file properties and active decoder/backend when reporting a compatibility or performance result.

## 11. Diagnostics, logs, and privacy

- Prefer actionable errors that identify the failing operation and relevant subsystem.
- Include enough technical context to diagnose decoder, renderer, seek, process, or device failures.
- Do not silently swallow important errors or replace them with misleading success states.
- Avoid excessive per-frame logging in performance-critical paths.
- Do not expose secrets, tokens, credentials, or unnecessary personal information in logs.
- Treat file paths, recent-file lists, playlist entries, and subtitle paths as potentially private. Redact or minimize them in logs intended for sharing, unless the user explicitly asks for a full local diagnostic export.
- When adding diagnostics, distinguish unavailable measurements from zero-valued measurements.

## 12. Git and change management

- Inspect `git status` and the current diff before editing.
- Never discard, overwrite, reset, or revert unrelated user work.
- Keep changes focused and reviewable; avoid mixing fixes, refactors, formatting, and new features in one patch.
- Do not run destructive Git commands (`reset --hard`, `clean -fd`, forced checkout, history rewrite, or equivalent) unless the user explicitly requests the exact operation.
- Do not amend commits, force-push, or rewrite history unless explicitly requested.
- Do not commit or push unless the user asks you to.
- After changes, summarize modified files and the purpose of each change.

## 13. Refactoring and project structure

- Do not split `main.cpp`, introduce a new build system, or reorganize the project merely for aesthetic reasons.
- First understand the current build and include/link structure. Any module extraction must update all relevant build configurations and preserve both Vulkan and non-Vulkan builds.
- Refactor incrementally, with a clear reason and a build/test checkpoint after each meaningful step.
- Separate behavior-preserving refactors from bug fixes and feature changes where practical.
- Avoid large-scale rewrites of playback, rendering, audio, or synchronization code during release preparation.
- Do not rename public functions, settings identifiers, commands, or files without checking all references and compatibility impact.

## 14. Scope and decision-making

- Implement the user's requested scope, not every improvement noticed while reading the code.
- If a nearby issue is important but unrelated, report it separately instead of silently expanding the patch.
- Prefer a small verified fix over a broad speculative redesign.
- When several approaches are viable, prefer the one that best preserves current architecture, behavior, and compatibility, and briefly explain the trade-off.
- Ask before making an irreversible, user-visible, data-format, settings-schema, or architecture-level change that was not clearly requested.
- Do not remove a feature or fallback simply because it is difficult to maintain; first establish whether it is still required.

## 15. Definition of done

A task is complete only when the applicable items below have been addressed:

- [ ] The relevant implementation, callers, and interactions were inspected.
- [ ] The change solves the requested problem without unrelated modifications.
- [ ] Existing user-facing behavior and settings compatibility are preserved, or intentional changes are documented.
- [ ] Resource ownership and cleanup are correct on success and failure paths.
- [ ] Thread synchronization and shutdown ordering are checked for shared-state changes.
- [ ] Non-Vulkan support remains intact unless explicitly changed.
- [ ] The actual project build was run when the required environment was available.
- [ ] Relevant automated tests and focused manual checks were run where possible.
- [ ] Performance claims are supported by comparable measurements.
- [ ] The final report clearly states what changed, what was tested, and what remains unverified.
