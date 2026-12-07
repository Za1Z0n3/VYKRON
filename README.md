# VYKRON

VYKRON is a portable media player for 64-bit Windows, built with Win32, FFmpeg, Direct3D 11,
and optional Vulkan/libplacebo rendering.

**Version 0.1.0 - early release.** VYKRON is a small prototype, not a drop-in replacement for
VLC or mpv. It is provided without warranty; see [LICENSE](LICENSE).

## Download and run

1. Download `VYKRON-0.1.0-win64.zip`.
2. Extract the whole folder to a normal directory (for example `C:\Apps\VYKRON`).
3. Run `vykron.exe`.

There is no installer. The release is built with the static MSVC runtime, so the Microsoft
Visual C++ Redistributable is not required. Keep `vykron.exe`, `ffmpeg.exe`, and all DLLs that
ship in the archive together; VYKRON loads FFmpeg and libplacebo from its own folder.

Requirements:

- Windows 10 or 11, 64-bit.
- A Direct3D 11-capable GPU and driver. Software-only display fallback is not provided.
- Optional: a Vulkan-capable GPU/driver for the Vulkan decode/render path. Without Vulkan,
  playback uses Direct3D 11 or software decoding.

## Quick start

- Open a file with **File > Open**, `Ctrl+O`, drag and drop, or pass paths on the command line:
  `vykron.exe "D:\Media\movie.mkv"`.
- Several files on the command line or dropped together become a playlist.
- The default key bindings are listed below and can be changed in **Settings > Keybinds**.

## Features

- Common video, audio, and still-image playback through FFmpeg.
- Direct3D 11 presentation; D3D11VA hardware decoding when the GPU supports the codec and profile.
- Optional Vulkan video decoding and zero-copy libplacebo presentation. If the Vulkan renderer
  cannot start, VYKRON falls back to D3D11 or software instead of copying Vulkan frames back to RAM.
- Software decoding fallback for unsupported hardware paths.
- Audio output through WinMM, with audio as the master clock during normal playback.
- Embedded and external text subtitles, with configurable font, size, position, colors, delay,
  and outline/background/shadow.
- Playlist, recent files, repeat and shuffle, A-B loop, playback speed, frame stepping,
  screenshots, aspect ratio and crop, zoom/pan, deinterlace, sharpen/denoise.
- Audio EQ, normalization, channel mode, and visualization.
- Thumbnail previews, seek/performance/GPU statistics, and an exportable debug log.
- Settings profiles, searchable settings UI, and configurable macros/key bindings.
- Create Proxy and Transcode jobs through the bundled `ffmpeg.exe`, with cancellation.

## Supported media

Support depends on the bundled FFmpeg build. The following list was smoke-tested for 0.1.0;
other formats supported by FFmpeg may work but are not part of the test matrix.

| Kind | Tested |
| --- | --- |
| Containers | MP4, MKV, MOV, AVI, WebM |
| Video | H.264 (including 4K), HEVC 10-bit, AV1, VP9, ProRes 422 / 422 HQ, DNxHR LB |
| Audio | AAC (M4A), MP3, Opus, FLAC, WAV |
| Images | PNG, JPEG, BMP, WebP, AVIF |
| Subtitles | SRT, VTT, ASS/SSA (text only), embedded text subtitle tracks |

Notes:

- Bitmap subtitle tracks (PGS, DVD subtitles) are not drawn. ASS/SSA markup and styling are
  stripped; VYKRON renders the text with its own subtitle style.
- Hardware decoding depends on the GPU, driver, codec profile, and bit depth. When hardware
  decoding is unavailable, VYKRON decodes in software.
- DRM-protected or encrypted media is not supported.

## Default keyboard shortcuts

| Action | Key |
| --- | --- |
| Play / pause | `Space` |
| Stop | `S` |
| Previous / next file | `P` / `N` |
| Seek backward / forward | `Left` / `Right` |
| Seek backward / forward (large step) | `Shift+Left` / `Shift+Right` |
| Previous / next frame | `,` / `.` |
| Volume up / down | `Up` / `Down` |
| Mute | `M` |
| Fullscreen | `F` (`Esc` exits fullscreen) |
| Statistics | `Tab` |
| Screenshot | `Ctrl+Alt+S` |
| Open file | `Ctrl+O` |
| Set A / B loop point | `A` / `B` |
| Toggle A-B loop | `Shift+A` |
| Cycle repeat mode | `L` |
| Shuffle | `R` |
| Speed up / down / reset | `]` / `[` / `Backspace` |
| Toggle subtitles | `V` |
| Next audio / subtitle track | `Ctrl+Shift+A` / `Ctrl+Shift+S` |
| Cycle aspect ratio | `Ctrl+Shift+R` |
| Playlist | `Ctrl+P` |
| Settings | `Ctrl+,` |
| Toggle OSD notifications | `Ctrl+Shift+O` |
| Ambient light | `G` |
| Quit | `Ctrl+Q` |

`H` switches supported codecs between the Vulkan compute decoder and CPU decoding for A/B
testing when the Vulkan path is available.

## Proxy and transcode

VYKRON uses `ffmpeg.exe` from the same folder as `vykron.exe`; it does not search `PATH`.
Create Proxy writes `<name>.proxy.mp4` next to the source; Transcode asks for an output file.
Both require the FFmpeg build to include the x264 and AAC encoders.

A running job can be canceled from **Tools > Cancel FFmpeg Job**. Closing VYKRON while a job is
running asks for confirmation, stops the child process, and removes the incomplete output.

## Settings and data

Settings are stored per Windows user in:

```
%APPDATA%\VYKRON\settings.json
```

The application folder stays clean, so the same extracted folder can be used by different
Windows accounts. Profiles are stored in the same file. If the settings file cannot be parsed,
VYKRON renames it to `settings.json.corrupt` and starts with defaults. Invalid values are
clamped when loaded.

## Privacy and diagnostics

**Tools > Export Debug Log** writes version, build date, Windows version, FFmpeg version and
configuration, GPU name, decoder backend, Vulkan renderer/decode state, media details, and
playback statistics. With the default `privacy.maskPaths` setting enabled, local paths are
reduced to file names in the report and in the playlist/recent lists.

The report is written wherever you choose in the Save dialog. It is not uploaded automatically.

## Troubleshooting

- **"VYKRON could not initialize Direct3D 11"** - update the graphics driver and confirm the
  GPU supports Direct3D 11.
- **Vulkan decoding is not used** - check the exported log for the `Vulkan note` line. VYKRON
  requires both a Vulkan device and a working libplacebo renderer before using Vulkan decoding.
  D3D11 or software decoding is used otherwise.
- **No sound, but video plays** - VYKRON keeps playing silently when the selected audio output
  cannot be opened. For audio-only files it reports the error instead. Check Windows sound
  settings and the audio device selected in **Settings > Audio**.
- **Proxy/Transcode says FFmpeg was not found** - restore `ffmpeg.exe` next to `vykron.exe`.
  If it says FFmpeg is damaged, replace it with a working 64-bit FFmpeg build.
- **Settings did not load** - look for `%APPDATA%\VYKRON\settings.json.corrupt`; delete the
  settings file to return to defaults.

## Build from source

See [BUILDING.md](BUILDING.md). The short version, with an FFmpeg shared build unpacked at
`C:\ffmpeg`:

```powershell
cmake -S . -B build -DFFMPEG_ROOT=C:/ffmpeg
cmake --build build --config Release --parallel 4
```

Optional Vulkan rendering also needs libplacebo; see BUILDING.md.

## License

VYKRON is licensed under the GNU General Public License, version 3. See [LICENSE](LICENSE).

The bundled FFmpeg is a GPLv3 build and includes GPL components such as x264 and x265. The
release as a whole is therefore distributed under GPLv3-compatible terms. Third-party
components, licenses, and source locations are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The complete source for VYKRON 0.1.0 is the
`v0.1.0` tag of this repository; FFmpeg's corresponding source is available from the upstream
project and the build provider named in the notices.

## Reporting issues

Include:

- VYKRON version (from the debug log).
- Windows version and GPU name.
- The exported debug log (paths masked if needed).
- The exact file/container/codec that failed, and whether it fails consistently.

Do not attach copyrighted media you cannot redistribute; a short generated sample is enough.
"# Vykron-private" 
