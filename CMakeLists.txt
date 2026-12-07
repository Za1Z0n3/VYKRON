cmake_minimum_required(VERSION 3.20)
project(vykron VERSION 0.1.0 LANGUAGES C CXX RC)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# A portable release must start on a clean Windows PC: link the MSVC runtime statically.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(FFMPEG_ROOT "" CACHE PATH "unpacked FFmpeg shared build; empty = vcpkg's FFmpeg")
if(FFMPEG_ROOT)
  set(FFMPEG_INCLUDE_DIRS ${FFMPEG_ROOT}/include)
  set(FFMPEG_LIBRARY_DIRS ${FFMPEG_ROOT}/lib)
  set(FFMPEG_LIBRARIES avformat avcodec avutil swscale swresample avfilter)
else()
  find_package(FFMPEG REQUIRED)
endif()

add_executable(vykron WIN32 
    app.manifest
    vykron.rc
    app.h
    ui_kit.h
    ui_kit.cpp
    main.cpp
    theme.cpp
    decode.cpp
    audio.cpp
    render_d3d11.cpp
    playback.cpp
    thumbnails.cpp
    media.cpp
    subtitles.cpp
    osd.cpp
    dialogs.cpp
    ffmpeg_jobs.cpp
    menu_commands.cpp
    input.cpp
    control_bar.cpp
    photo_editor.cpp
    audio_monitor.cpp
    audio_editor.cpp
    video_editor.cpp
    menu_popup.cpp
    libplacebo_impl.c
    settings_catalog.cpp
    settings_core.cpp
    settings_keys.cpp
    settings_ui.cpp
    settings_macros.cpp
    settings_queue.cpp
)

# A cold start maps ~200 MB of FFmpeg DLLs before wWinMain, so the window waits seconds on a slow disk.
# MSVC cannot delay-load the MinGW-style import libraries shipped with FFmpeg, so rebuild them from the
# .def export lists and link those: the UI appears first, the codecs load when media opens.
set(VYK_LINK_LIBS ${FFMPEG_LIBRARIES})
set(VYK_DELAY_LIBS "")
set(VYK_DELAY_DLLS "")
if(MSVC AND FFMPEG_ROOT)
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_machine x64)
  else()
    set(_machine x86)
  endif()
  foreach(_lib avcodec avformat avutil avfilter swscale swresample)
    file(GLOB _def "${FFMPEG_ROOT}/lib/${_lib}-*.def")
    if(_def)
      list(GET _def 0 _def)
      get_filename_component(_name "${_def}" NAME_WE)
      set(_out "${CMAKE_BINARY_DIR}/delay/${_name}.lib")
      add_custom_command(OUTPUT "${_out}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/delay"
        COMMAND "${CMAKE_AR}" /nologo /machine:${_machine} /def:"${_def}" /out:"${_out}"
        DEPENDS "${_def}"
        COMMENT "Rebuilding ${_name}.lib for delay-load")
      list(APPEND VYK_DELAY_LIBS "${_out}")
      list(APPEND VYK_DELAY_DLLS "${_name}.dll")
      list(REMOVE_ITEM VYK_LINK_LIBS "${_lib}")
    endif()
  endforeach()
  if(VYK_DELAY_LIBS)
    list(APPEND VYK_LINK_LIBS ${VYK_DELAY_LIBS})
  endif()
endif()

target_include_directories(vykron PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(vykron PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(vykron PRIVATE ${VYK_LINK_LIBS} d3d11 d3dcompiler winmm comdlg32 shell32 pdh gdiplus psapi ole32 comctl32 uxtheme)
target_compile_definitions(vykron PRIVATE VYKRON_VERSION="${PROJECT_VERSION}")
if(VYK_DELAY_LIBS)
  add_custom_target(vykron_delaylibs DEPENDS ${VYK_DELAY_LIBS})
  add_dependencies(vykron vykron_delaylibs)
  target_link_libraries(vykron PRIVATE delayimp)
  foreach(_dll ${VYK_DELAY_DLLS})
    target_link_options(vykron PRIVATE "/DELAYLOAD:${_dll}")
  endforeach()
endif()

if(FFMPEG_ROOT)  # the FFmpeg DLLs must sit next to the exe
  add_custom_command(TARGET vykron POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${FFMPEG_ROOT}/bin $<TARGET_FILE_DIR:vykron>)
endif()

# Zero-copy Vulkan rendering needs libplacebo + the Vulkan SDK headers. Without them the player still builds:
# Vulkan video decoding is disabled, and playback uses Direct3D 11 or software decoding instead.
option(VYK_NO_VK "Build without Vulkan decoding and rendering" OFF)
if(NOT VYK_NO_VK)
  find_path(PLACEBO_INC libplacebo/vulkan.h)
  find_library(PLACEBO_LIB NAMES placebo libplacebo)
endif()
if(NOT VYK_NO_VK AND PLACEBO_INC AND PLACEBO_LIB)
  target_include_directories(vykron PRIVATE ${PLACEBO_INC})
  if(DEFINED ENV{VULKAN_SDK})
    target_include_directories(vykron PRIVATE $ENV{VULKAN_SDK}/Include)
  endif()
  target_link_libraries(vykron PRIVATE ${PLACEBO_LIB})
  # libplacebo is MinGW-built: the DLL and its MinGW runtime must ship next to the exe or the exe won't start.
  get_filename_component(PLACEBO_BIN "${PLACEBO_LIB}/../../bin" ABSOLUTE)
  if(EXISTS "${PLACEBO_BIN}")
    add_custom_command(TARGET vykron POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${PLACEBO_BIN} $<TARGET_FILE_DIR:vykron>)
  endif()
else()
  target_compile_definitions(vykron PRIVATE VYK_NO_VK)
endif()