# Changelog

## v0.1.0 - 2026-12-07

First packaged release. Early-prototype status: core playback is usable, but the format matrix
and hardware coverage are limited to what is documented in the README.

### Playback

- Win32 player with Direct3D 11 presentation, D3D11VA hardware decoding, and software fallback.
- Optional Vulkan video decoding with zero-copy libplacebo presentation. The Vulkan path is
  used only when both the device and the renderer are ready; otherwise playback falls back to
  D3D11 or software.
- Audio master clock, seek/pause/step, playback speed, repeat/shuffle, A-B loop, volume/mute.
- Audio-only playback, still images, and video-only files.
- Embedded and sidecar text subtitles (SRT, VTT, ASS/SSA), with configurable style and delay.

### Media and UI

- Playlist, recent files, drag and drop, command-line paths, and multi-file playlists.
- Thumbnail previews, statistics overlay, screenshots, fullscreen, aspect/crop, zoom/pan,
  deinterlace, sharpen/denoise, ambient light, audio EQ and visualization.
- Searchable settings UI, profiles, configurable key bindings and macros, live settings.

### Interface

- New interface in the colours of the app icon (cyan to blue to navy), shared by every window:
  custom title bars, rounded fields and drop-downs, switches, sliders and gradient primary buttons.
- Minimal line icons for the control bar and settings categories.
- Redesigned settings window: category sidebar with icons, settings grouped on cards, inline
  descriptions, switches instead of check boxes, and a thin custom scrollbar.
- Equalizer, colour adjustments, cache, performance monitor, playlist, ambient light, macro
  editor, transcode queue and the editors restyled to match; dark and light themes.

### Tools and diagnostics

- Create Proxy and Transcode jobs using `ffmpeg.exe` next to `vykron.exe`, with overwrite
  confirmation, cancellation, stderr capture on failure, and partial-output cleanup.
- Export debug log with VYKRON version/build, Windows version, FFmpeg version/configuration,
  GPU, decode backend, Vulkan state, media details, and path masking.
- Explicit Direct3D 11 failure message instead of a silent exit.

### Reliability fixes

- Hardened open/close/seek lifecycle: stale frames, audio buffers, queues, thumbnails, and
  subtitle state are reset between files.
- Closing during a long FFmpeg job no longer waits for the job; the child process is stopped
  and the incomplete output is deleted.
- FFmpeg process failures report the exit code and FFmpeg's stderr; missing or invalid
  `ffmpeg.exe` is reported before launching.
- Settings corruption is preserved as `settings.json.corrupt`; invalid values are normalized.
- Clearing the cache no longer touches a user-configured folder outside VYKRON's data directory.
- A missing default audio output no longer prevents video playback; videos play silently, while
  audio-only files report the error.
- Multi-track files fall back to another decodable video/audio stream when the preferred stream
  cannot be opened.
- Embedded subtitle cues use the stream time base, so they appear at the correct time.
- ASS dialogue parsing no longer leaves a leading comma in the caption text.
- Portable release uses the static MSVC runtime and runs from a path containing spaces.

### Known limitations

- Prototype quality; expect rough edges outside the tested format matrix.
- Bitmap subtitles (PGS/DVD) are not rendered.
- ASS/SSA styling is stripped; subtitles use VYKRON's own style.
- The release is unsigned, so Windows SmartScreen may warn about it.
- No automatic update mechanism.
- CI builds the non-Vulkan configuration; Vulkan builds require local dependencies.
