# Third-party notices

VYKRON 0.1.0 includes or links against the components below. Full texts for the common
licenses are in the `licenses/` folder. Copyright notices remain with the respective projects;
follow the source links for the complete notices and source code.

## VYKRON

VYKRON itself is licensed under the GNU General Public License, version 3 (GPL-3.0-only).
See `LICENSE`. The complete source for this release is the `v0.1.0` tag of the VYKRON
repository.

## FFmpeg and its codec libraries

The bundled FFmpeg is a **GPLv3** shared build:

- Version: `N-128094-g31855b2a70-20261025` (FFmpeg master snapshot, libavcodec 63)
- Build provider: BtbN/FFmpeg-Builds, `win64-gpl-shared` Windows x64 build
- Configure flags include `--enable-gpl --enable-version3`, `--enable-libx264`,
  `--enable-libx265`, and many optional libraries; `--enable-nonfree` is not used and
  `libfdk-aac` is disabled.
- License: GNU GPL v3 (`licenses/GPL-3.0-only.txt`). The build includes GPL components,
  notably x264 and x265.
- FFmpeg source: <https://github.com/FFmpeg/FFmpeg/tree/31855b2a70>
- Build scripts and releases: <https://github.com/BtbN/FFmpeg-Builds>
- FFmpeg project and license information: <https://ffmpeg.org/legal.html>

The FFmpeg build also contains third-party libraries whose licenses apply to those parts.
The main ones are:

| Component | License | Source |
| --- | --- | --- |
| x264 | GPL-2.0-or-later (or commercial) | <https://www.videolan.org/developers/x264.html> |
| x265 | GPL-2.0-or-later (or commercial) | <https://www.x265.org/> |
| libvpx | BSD-3-Clause | <https://chromium.googlesource.com/webm/libvpx> |
| libaom | BSD-2-Clause | <https://aomedia.googlesource.com/aom> |
| dav1d | BSD-2-Clause | <https://code.videolan.org/videolan/dav1d> |
| SVT-AV1 | BSD-3-Clause | <https://gitlab.com/AOMediaCodec/SVT-AV1> |
| libopus | BSD-3-Clause | <https://opus-codec.org/> |
| OpenCORE AMR (amrnb/amrwb) | Apache-2.0 | <https://sourceforge.net/projects/opencore-amr/> |
| xvidcore | GPL-2.0-or-later | <https://www.xvid.com/> |
| LAME (libmp3lame) | LGPL-2.0 | <https://lame.sourceforge.io/> |
| libvorbis | BSD-3-Clause | <https://xiph.org/vorbis/> |
| zlib | Zlib | <https://zlib.net/> |
| bzip2 | bzip2 license (BSD-like) | <https://sourceware.org/bzip2/> |
| libxml2 | MIT | <https://gitlab.gnome.org/GNOME/libxml2> |
| FreeType | FTL or GPL-2.0 | <https://freetype.org/> |
| HarfBuzz | MIT | <https://harfbuzz.github.io/> |
| FriBidi | LGPL-2.1-or-later | <https://github.com/fribidi/fribidi> |
| fontconfig | MIT-like | <https://www.freedesktop.org/wiki/Software/fontconfig/> |
| libass | ISC | <https://github.com/libass/libass> |
| libjxl | BSD-3-Clause | <https://github.com/libjxl/libjxl> |
| Little CMS 2 | MIT | <https://github.com/mm2/Little-CMS> |
| Vulkan headers/loader | Apache-2.0 | <https://github.com/KhronosGroup/Vulkan-Loader> |
| AMD AMF headers | MIT | <https://github.com/GPUOpen-LibrariesAndSDKs/AMF> |
| FFmpeg nv-codec headers | MIT | <https://github.com/FFmpeg/nv-codec-headers> |

A complete list of libraries compiled into this FFmpeg build is printed by
`ffmpeg -version` (the `configuration:` line). The corresponding source for each is available
from the upstream projects and from the FFmpeg source distribution.

## libplacebo

- Version: libplacebo 7.x, API 360 (`libplacebo-360.dll`)
- License: GNU LGPL v2.1 or later (`licenses/LGPL-2.1-only.txt`)
- Source: <https://github.com/haasn/libplacebo>
- VYKRON links to libplacebo dynamically. The DLL is included as a separate file next to
  `vykron.exe`, so it can be replaced with a compatible build.

## Vulkan helper libraries

| Component | License | Source |
| --- | --- | --- |
| shaderc | Apache-2.0 | <https://github.com/google/shaderc> |
| SPIRV-Cross | Apache-2.0 | <https://github.com/KhronosGroup/SPIRV-Cross> |
| libdovi (Dolby Vision) | MIT | <https://github.com/quietvoid/dovi_tool> |
| Little CMS 2 | MIT | <https://github.com/mm2/Little-CMS> |
| Vulkan Loader | Apache-2.0 | <https://github.com/KhronosGroup/Vulkan-Loader> |

## MinGW-w64 / GCC runtime

The libplacebo build is a MinGW-w64 build, so the package includes its runtime DLLs:

- `libgcc_s_seh-1.dll`, `libstdc++-6.dll`: GCC runtime, GPL-3.0-or-later with the GCC Runtime
  Library Exception (`licenses/GCC-exception-3.1.txt`).
- `libwinpthread-1.dll`: MinGW-w64 runtime, Zope Public License 2.1
  (`licenses/ZPL-2.1.txt`), with portions under other permissive licenses.
- MinGW-w64 project: <https://www.mingw-w64.org/>

## Microsoft components

VYKRON uses the Windows SDK, Direct3D 11, DXGI, WinMM, GDI+, and the Visual C++ runtime
headers. The release links the MSVC runtime statically; Microsoft's redistributable runtime
DLLs are not bundled. These components are governed by the Microsoft license terms for the
Windows SDK and Visual Studio.

## License texts in this package

- `licenses/GPL-3.0-only.txt`
- `licenses/GPL-2.0-only.txt`
- `licenses/LGPL-2.1-only.txt`
- `licenses/Apache-2.0.txt`
- `licenses/MIT.txt`
- `licenses/BSD-2-Clause.txt`
- `licenses/BSD-3-Clause.txt`
- `licenses/GCC-exception-3.1.txt`
- `licenses/ZPL-2.1.txt`

If you redistribute VYKRON, keep this file and the `licenses/` folder with the binaries, and
make the corresponding source available as required by the GPL.
