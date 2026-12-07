# Building VYKRON

VYKRON is a single-binary Win32 application plus a small settings library. The release build
uses Visual Studio 2022, CMake, a shared FFmpeg development package, and optionally
libplacebo/Vulkan.

## Tested toolchain

| Component | Version used for 0.1.0 |
| --- | --- |
| OS | Windows 10/11 x64 |
| Visual Studio | 2022 (MSVC 14.44, Windows SDK 10.0.26100) |
| CMake | 3.20 or newer (4.4 tested) |
| FFmpeg | 7.x shared build, GPLv3 (`N-128094-g31855b2a70-20261025`) |
| libplacebo (optional) | 7.x, API 360, MinGW x64 build |
| Vulkan SDK (optional) | 1.4.x, needed for libplacebo headers |

## Dependencies

### FFmpeg

Use a **shared** FFmpeg development build with headers and import libraries for x64. The
cmake option `FFMPEG_ROOT` points at an unpacked package with this layout:

```
ffmpeg/
  bin/    avcodec-*.dll, avformat-*.dll, ..., ffmpeg.exe
  include/ libavcodec/... libavutil/...
  lib/    avcodec.lib, avformat.lib, ... (MSVC import libraries)
```

The CMake build copies everything from `bin` next to `vykron.exe`. The 0.1.0 release uses the
GPLv3 shared build `ffmpeg-N-128094-g31855b2a70-win64-gpl-shared` from
<https://github.com/BtbN/FFmpeg-Builds/releases>. It includes x264 and x265,
so the resulting package must comply with the GPL. An FFmpeg build without Vulkan support is
fine when VYKRON is built without Vulkan.

An alternative is vcpkg's FFmpeg package; leave `FFMPEG_ROOT` empty and make sure
`find_package(FFMPEG)` can find it.

### libplacebo and Vulkan (optional)

The zero-copy Vulkan path needs:

- libplacebo headers (`libplacebo/vulkan.h`) and a linkable `libplacebo` library.
- Vulkan headers. If the Vulkan SDK is installed, the build adds `%VULKAN_SDK%\Include`.
- libplacebo's runtime DLLs and its MinGW runtime (`libstdc++-6.dll`, `libgcc_s_seh-1.dll`,
  `libwinpthread-1.dll`, shaderc, SPIRV-Cross, libdovi, lcms2, `vulkan-1.dll`).

With an unpacked libplacebo package at `C:\libplacebo-install`, pass it as a CMake prefix:

```powershell
cmake -S . -B build -A x64 `
  -DFFMPEG_ROOT=C:/ffmpeg `
  -DCMAKE_PREFIX_PATH=C:/libplacebo-install
```

`CMAKE_PREFIX_PATH` lets `find_path`/`find_library` locate the headers and import library. The
build also copies `<prefix>/bin` next to the executable because libplacebo is MinGW-built.

To build **without** Vulkan, either omit libplacebo from the prefix path or disable it
explicitly:

```powershell
cmake -S . -B build -A x64 -DFFMPEG_ROOT=C:/ffmpeg -DVYK_NO_VK=ON
```

`VYK_NO_VK=ON` defines `VYK_NO_VK` for the compiler; the Vulkan includes and code are omitted,
and playback uses Direct3D 11 or software decoding.

## Release build

From a Visual Studio x64 developer prompt (or any prompt where CMake can find MSVC):

```powershell
cmake -S . -B build -A x64 -DFFMPEG_ROOT=C:/ffmpeg
cmake --build build --config Release --parallel 4
```

The result is `build\Release\vykron.exe` and the copied runtime DLLs. The MSVC runtime is linked
statically (`MultiThreaded`), so `VCRUNTIME140*.dll` and `MSVCP140*.dll` are not required on the
target machine.

For a release folder:

1. Start from a clean `build\Release`.
2. Keep `vykron.exe`, `ffmpeg.exe`, the FFmpeg `av*/sw*` DLLs, the libplacebo/MinGW/Vulkan
   DLLs, `LICENSE`, `THIRD_PARTY_NOTICES.md`, and `licenses/`.
3. Remove `ffplay.exe`, `ffprobe.exe`, `settings.json`, and any test media. VYKRON does not use
   them.
4. Zip the folder as `VYKRON-0.1.0-win64.zip` and publish a SHA-256 checksum.

There is no automated installer or code signing in this release.

## CI

`.github/workflows/build.yml` builds the non-Vulkan configuration on `windows-latest` with a
downloaded FFmpeg shared build. It uploads the raw build output as a CI artifact, not a signed
release. The Vulkan path has to be built locally or with a runner that has libplacebo and the
Vulkan SDK installed.

## Validation

No automated playback test suite is included. For changes to playback, decoding, or rendering,
run at least:

- Open, seek, pause, next/previous, and close repeatedly.
- Hardware and software decoding for H.264, HEVC, AV1/VP9, and a ProRes/DNxHR clip.
- Audio-only, video-only, still images, embedded and sidecar subtitles.
- Closing during an FFmpeg proxy/transcode job.
- The export debug log with path masking enabled.
- A portable run from a path containing spaces.
