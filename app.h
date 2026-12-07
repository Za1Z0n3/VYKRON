// Shared declarations of the VYKRON player modules: global state, constants, types and the
// functions one module calls in another.  Every player .cpp includes this header first.
// Global state keeps its original threading rules; see the comments next to each variable.
#pragma once
// VYKRON prototype: FFmpeg (>=5.1) -> D3D11VA zero-copy -> Direct3D 11, WinMM audio, audio-master A/V sync.
//
// Keys:  Space pause | Left/Right or A/D seek 5 s (Shift: 15 s) | , . step frame back/forward
//        Up/Down volume | M mute | L loop | F fullscreen | Esc leave fullscreen
//        Ctrl+O open file | Ctrl+Alt+S save frame as PNG (Pictures\VYKRON)
//        H switch ProRes-like codecs between Vulkan GPU decoding and CPU decoding (A/B test)
// Wheel over video: volume +-2% | Shift: 1 frame | Ctrl: 5 frames | Alt: 1 second
// Hover/drag the timeline: thumbnail preview. Shift+Tab shows/hides decoder/seek/CPU/GPU statistics.
// Zero-copy Vulkan rendering is compiled in only if libplacebo and an FFmpeg with Vulkan are installed;
// without them Vulkan-decoded frames are read back to RAM (slower) and drawn by Direct3D 11.
#if defined(__has_include)
#if __has_include(<libplacebo/vulkan.h>) && __has_include(<libavutil/hwcontext_vulkan.h>) && !defined(VYK_NO_VK)
#define VYK_VK 1
#define VK_NO_PROTOTYPES  // all Vulkan entry points come from the instance's get_proc_addr: no vulkan-1.lib needed
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <mmsystem.h>
#include <pdh.h>
#include <psapi.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cwchar>

#include "settings.h"
#include "resource.h"
#include "ui_kit.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#ifdef VYK_VK
#include <libavutil/hwcontext_vulkan.h>
#endif
}
#ifdef VYK_VK
#include <libplacebo/vulkan.h>
#include <libplacebo/renderer.h>
#define PL_LIBAV_IMPLEMENTATION 0
#include <libplacebo/utils/libav.h>
#endif
using Microsoft::WRL::ComPtr;

constexpr int kRate = 48000, kBps = kRate * 4;  // output audio: S16 stereo 48k
constexpr size_t kMaxVideoQ = 8;
constexpr size_t kVCap = 64u << 20, kVHard = 512u << 20;  // undecoded video backlog, bytes
constexpr int kHist = 4;                                  // shown frames kept for instant step-back
constexpr int kThumbW = 160;
constexpr int kBar = 88;                                  // control panel height
constexpr double kSeekGap = 0.05;                         // seek requests closer than this are merged
enum {
  ID_TL = 1, ID_PLAY, ID_BACK, ID_FWD, ID_LOOP, ID_MUTE, ID_VOL, ID_TIME, ID_VOLTXT, ID_STAT, ID_SETTINGS,
  ID_VIS, ID_MENU_FILE = 30, ID_MENU_PLAYBACK, ID_MENU_VIDEO, ID_MENU_AUDIO, ID_MENU_SUBTITLES, ID_MENU_VIEW, ID_MENU_TOOLS
};
// Commands sent by the top-bar menus.  Ranges are reserved for dynamic entries (tracks, devices, presets).
enum : UINT {
  CMD_FILE_OPEN = 40001, CMD_FILE_FOLDER, CMD_FILE_MULTI, CMD_FILE_DISC, CMD_FILE_NETWORK,
  CMD_FILE_SAVE_AS, CMD_FILE_SCREENSHOTS, CMD_FILE_PREFS, CMD_FILE_EXIT,
  CMD_RECENT_BASE = 40100, CMD_RECENT_MAX = 20,

  CMD_PLAY_PAUSE = 40200, CMD_STOP, CMD_PREV, CMD_NEXT,
  CMD_SEEK_BACK_5, CMD_SEEK_BACK_15, CMD_SEEK_BACK_30,
  CMD_SEEK_FORWARD_5, CMD_SEEK_FORWARD_15, CMD_SEEK_FORWARD_30,
  CMD_STEP_FORWARD, CMD_STEP_BACK, CMD_SPEED_UP, CMD_SPEED_DOWN, CMD_SPEED_NORMAL,
  CMD_AB_SET_A, CMD_AB_SET_B, CMD_AB_TOGGLE, CMD_AB_CLEAR,
  CMD_REPEAT_OFF, CMD_REPEAT_ONE, CMD_REPEAT_ALL, CMD_SHUFFLE, CMD_JUMP_TIME,
  CMD_SPEED_BASE = 40300,

  CMD_ASPECT_BASE = 40400, CMD_ASPECT_CUSTOM = 40405,
  CMD_CROP_BASE = 40410, CMD_CROP_CUSTOM = 40413,
  CMD_ZOOM_BASE = 40420,
  CMD_DEINT_BASE = 40430,
  CMD_COLOR_ADJUST = 40436, CMD_COLOR_INFO, CMD_VIDEO_FILTER_BASE = 40440,
  CMD_TAKE_SCREENSHOT = 40445, CMD_SNAPSHOT_BASE = 40446,
  CMD_VIDEO_STATS = 40449,
  CMD_VIDEO_TRACK_BASE = 40500,

  CMD_AUDIO_TRACK_BASE = 40800,
  CMD_VOLUME_BASE = 40820, CMD_MUTE = 40840,
  CMD_AUDIO_DELAY_BASE = 40850,
  CMD_CHANNELS_BASE = 40860,
  CMD_AUDIO_VIS = 40870, CMD_EQUALIZER, CMD_NORMALIZE,
  CMD_AUDIO_FILTER_BASE = 40875,
  CMD_AUDIO_DEVICE_BASE = 40900,

  CMD_SUBTITLE_TRACK_BASE = 41100, CMD_SUB_LOAD = 41190, CMD_SUB_DISABLE = 41191,
  CMD_SUB_DELAY_BASE = 41210,
  CMD_SUB_SIZE_BASE = 41230,
  CMD_SUB_POS_BASE = 41240,
  CMD_SUB_COLOR = 41250,
  CMD_SUB_ENCODING_BASE = 41260,
  CMD_SUB_STYLE = 41270,

  CMD_VIEW_FULLSCREEN = 41300, CMD_VIEW_COMPACT, CMD_VIEW_ONTOP, CMD_VIEW_PLAYLIST,
  CMD_VIEW_MEDIA_INFO, CMD_VIEW_CONTROLS, CMD_VIEW_STATUS, CMD_VIEW_STATS,
  CMD_UI_SCALE_BASE = 41310, CMD_THEME_BASE = 41320, CMD_RESET_LAYOUT = 41330,

  CMD_MEDIA_INFO = 41400, CMD_CODEC_INFO, CMD_PERF_MONITOR, CMD_DROPPED,
  CMD_CACHE_SETTINGS, CMD_PRERENDER, CMD_CREATE_PROXY, CMD_TRANSCODE, CMD_CLEAR_CACHE,
  CMD_EXPORT_LOG, CMD_DECODER_BASE = 41410, CMD_CANCEL_FFMPEG = 41420, CMD_EDIT_PHOTO,
  CMD_AUDIO_MONITOR, CMD_EDIT_AUDIO, CMD_EDIT_VIDEO
};

#ifndef VYKRON_VERSION
#define VYKRON_VERSION "0.1.0"
#endif

inline constexpr int kSpeedCount = 7;
inline const double kSpeeds[kSpeedCount] = {0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
inline constexpr UINT WM_FFMPEG_DONE = WM_APP + 20;

struct VF { AVFrame* f; double t; };
struct VP { AVPacket* p; int ser; };  // p == nullptr && ser >= 0: "flush decoder" marker after a seek

inline void free_vf(std::deque<VF>& d) { for (auto& v : d) av_frame_free(&v.f); d.clear(); }

// ---- media state ----
inline AVFormatContext* fmt;
inline AVCodecContext *vc, *ac;
inline int vi = -1, ai = -1;
inline AVRational vtb, atb;
inline SwrContext* swr;
inline SwsContext* sws;
inline AVBufferRef* hwdev;  // D3D11VA device context wrapping OUR device (zero-copy)
inline AVFrame* lastf;      // frame on screen (keeps its decoder surface alive for redraws)
inline std::thread tdm, tdv, tat, tth, tst;

// ---- shared with decode threads (guarded by mtx) ----
inline std::mutex mtx;
inline std::condition_variable cv;
inline std::deque<VF> vq;           // decoded video frames
inline std::deque<VP> vpq;          // undecoded video packets (demuxer never waits on the video decoder)
inline size_t vpbytes;
inline std::deque<uint8_t> aring;   // resampled PCM waiting for waveOut
inline bool abset, eof, vdone, aflush, seekReq, vfirstSet;
inline double abase, vfirst, seekT, seekTol, dropBefore = -1e9;
inline int gser, pendingShow;       // gser: seek generation; pendingShow: frames to show while paused
inline int vser;                    // video thread's own generation
inline std::atomic<bool> quit, paused, thumbQuit, statQuit;
inline std::atomic<int> gainq{32768};
inline std::atomic<double> seekIoMs{-1}, sCpu{-1}, sDec{-1}, s3d{-1}, sCompute{-1};

// ---- main-thread state ----
inline HWAVEOUT wo;
inline double wall0 = -1;           // wall clock, used only when there is no audio
inline double curT, lastfT, tstart, dur, fd = 1 / 30., dar = 1;
inline double reqT, reqTol, lastApply, tReq, tOpen, firstMs = -1, seekMs = -1;
inline bool muted, fs, finished, reqDirty, shownSince, wantFirst, wantSeek;
inline int vol = 100, tw, th;
inline double uiPosSec;  // timeline position in seconds, refreshed by ui_tick for the custom control bar
inline RECT tlScreenRect;  // timeline hit area in screen coordinates, used by the thumbnail preview
inline std::atomic<int> dropped;    // total frames dropped
inline std::atomic<int> dropDecodeLate, dropQueueLate; // why frames were dropped
inline size_t qmax = kMaxVideoQ;    // decoded-frame queue / history limits (smaller for huge frames)
inline int hmax = kHist;
inline bool vintra, useVk = true;   // intra-only codec (ProRes...): every frame stands alone
inline std::atomic<bool> vkActive;  // decoding on Vulkan compute right now
inline std::atomic<bool> vkRender;  // ...and the frames are also drawn by Vulkan (they never leave the GPU)
inline std::atomic<const wchar_t*> vkWhy{L""};  // why Vulkan decoding was not used (shown in the stats line)
inline HWND hvk;                    // Vulkan video window (hvideo carries the Direct3D 11 swapchain)
inline std::wstring curPath;
inline std::deque<VF> hist, fut;    // frames before / after the one on screen (instant frame stepping)
inline HWND hwnd, hvideo, hprev, hBar, hMenuBar, hCapsule;
inline bool statsVisible;  // deliberate: diagnostics are available, but do not compete with playback by default
inline bool showControls = true, showStatusBar, compactMode, alwaysOnTop;
inline double uiScale = 1.0;
inline int themeMode;  // 0 = light, 1 = dark, 2 = follow Windows

// ---- playlist ----
inline std::vector<std::wstring> playlist;
inline int playlistIndex = -1;
inline int wantVideo = -1, wantAudio = -1;  // explicit track selection for reopen / track switching
inline std::vector<std::wstring> recent;
inline int repeatMode;  // 0 = off, 1 = current file, 2 = whole playlist
inline bool shuffleMode;
inline HWND hPlaylist, hPhoto, hMonitor, hAudioEditor, hVideoEditor;

// ---- playback extras ----
inline double playSpeed = 1.0, audioDelay, abA = -1, abB = -1;
inline double speedMin = 0.25, speedMax = 4.0, speedStep = 0.25;
inline bool abLoopActive;
inline bool preRender;  // decode a few extra frames ahead (smoother, more memory)
inline std::atomic<int> audioChannelMode{0};  // 0 = auto, 1 = stereo, 2 = mono, 3 = 5.1 downmix
inline std::atomic<bool> normalizeVolume{false};
inline bool audioVisualization;
inline std::atomic<float> eqLowDb{0}, eqMidDb{0}, eqHighDb{0};
inline std::atomic<int> eqVersion{1};
inline std::atomic<float> visLevel{0};

// ---- video presentation state ----
inline int aspectMode;      // 0 auto, 1 16:9, 2 16:10, 3 4:3, 4 1:1, 5 custom
inline double customAspect = 16.0 / 9.0;
inline int cropMode;        // 0 none, 1 16:9, 2 4:3, 3 custom
inline double customCrop = 16.0 / 9.0;
inline int zoomMode;        // 0 scaled fit, 4 fill
inline double zoomFactor = 1.0;  // video.zoom percentage, applied to non-fill modes
inline std::atomic<int> deintMode{0};  // 0 off, 1 auto, 2 on
inline std::atomic<bool> videoSharpen{false}, videoDenoise{false};
inline float brightness, contrast = 1.0f, saturation = 1.0f, gamma = 1.0f;
inline std::atomic<int> videoFilterVersion{1};
inline int snapshotFormat;  // 0 png, 1 jpeg, 2 bmp

// ---- media kinds: a file is video, audio-only or a still image ----
enum MediaKind { MK_NONE, MK_VIDEO, MK_AUDIO, MK_IMAGE };
inline MediaKind mediaKind = MK_NONE;
inline float imageZoom = 1, imagePanX, imagePanY;  // pan: -1..1 of the hidden overflow
inline bool imgDragging, scrubResume;

// ---- decoding / cache ----
inline int decoderBackend;  // 0 auto, 1 software, 2 hardware
inline int audioDevice = -1;  // -1 = WAVE_MAPPER
inline size_t cacheCap = kVCap, hardCap = kVHard;
inline int prefQueueFrames = kMaxVideoQ, prefHistFrames = kHist;

// ---- subtitles ----
struct SubCue { double start, end; std::wstring text; };
inline std::vector<SubCue> subCues;
inline std::wstring subExternalPath;
inline int subStream = -1;          // selected embedded subtitle stream
inline bool subsEnabled;
inline double subDelay;
inline int subSizeMode = 1;         // 0 small, 1 medium, 2 large, 3 custom
inline double subSizeCustom = 1.0;
inline int subPosMode = 0;          // 0 bottom, 1 top, 2 custom (% from bottom)
inline double subPosCustom = 8.0;   // % from the bottom for custom
inline COLORREF subColor = RGB(255, 255, 255);
inline int subEncoding;             // 0 auto, 1 UTF-8, 2 UTF-16LE, 3 UTF-16BE, 4 CP1251, 5 CP1252
inline int subOpacity = 100;
inline bool subOutline = true, subBackground = true, subShadow = true;
inline std::wstring subFontFace = L"Segoe UI";
inline HWND hSubOverlay;
inline HWND hOsd;
inline std::wstring lastSubText;
inline UINT lastSubStyleKey;
inline int subStyleVersion = 1;
inline ULONG_PTR gdiToken;

// ---- auxiliary windows ----
inline HWND hColorDlg, hEqDlg, hCacheDlg, hPerfDlg, hMsg;
struct FfmpegJobResult { std::wstring message, output; bool ok = false; };
inline std::atomic<bool> ffmpegJobRunning{false};
inline FfmpegJobResult ffmpegJobResult;  // written by the job thread, read after join
inline bool ffmpegJobOpen;
inline std::thread ffmpegJobThread;

// Rack / studio-equipment palette.  Kept here instead of using system colours so the controls look
// consistent on every Windows theme.
inline COLORREF C_BG, C_PANEL, C_RAISED, C_CYAN = RGB(0x1F, 0x7B, 0xFF), C_TEXT, C_MUTED;
inline COLORREF C_BORDER, C_DIM, C_TRACK, C_BUFFER;
// One accent, taken from the app icon: selection, focus and primary actions. C_CYAN is the user accent
// (ui.accent) that ends every progress fill; fills start at the icon's cyan (C_GRAD) and the primary
// action runs on to the icon's navy (C_NAVY).
inline COLORREF C_ACCENT = RGB(0x1F, 0x7B, 0xFF);
inline constexpr COLORREF C_GRAD = RGB(0x18, 0xE0, 0xF0), C_NAVY = RGB(0x0B, 0x2C, 0x96);
inline bool barStaticDirty = true;
inline bool darkTheme;  // false is intentional: VYKRON launches in its clean light studio theme.
inline bool ambientLight;  // off by default; persisted once the user enables it
inline int ambientCopies = 8, ambientBlur = 9, ambientDarken = 70, ambientExpand = 100, ambientResolution = 100;
inline HWND hAmbientPrefs;
inline HBRUSH brBg, brPanel;
inline HFONT uiFont, uiFontSmall;

// ---- thumbnails (built in the background, shown while hovering the timeline) ----
inline std::mutex tmtx;
inline std::vector<std::vector<uint8_t>> thumbs;  // BGRA kThumbW x thumbH; empty = not decoded yet
inline int thumbN, thumbH, pvH;
inline std::vector<uint8_t> pvbuf;
inline wchar_t pvText[32];

inline ComPtr<IDXGISwapChain> sc;
inline ComPtr<ID3D11Device> dev;
inline ComPtr<ID3D11DeviceContext> cx;
inline ComPtr<ID3D11RenderTargetView> rtv;
inline ComPtr<ID3D11VertexShader> vs;
inline ComPtr<ID3D11PixelShader> ps, psy, psp, psn, psa, psya, pspa, psna;  // a suffix = dimmed, blurred ambient pass
inline ComPtr<ID3D11Texture2D> ptex[3];              // software YUV frames go to the GPU as planes: no CPU colour conversion
inline ComPtr<ID3D11ShaderResourceView> psrv[3];
inline int pkw, pkh, pkf = -1, pdw[3], pdh[3], pbytes;
inline ComPtr<ID3D11Texture2D> tex;
inline ComPtr<ID3D11ShaderResourceView> srv;

// (from theme.cpp)
enum { ID_THEME_LIGHT = 1001, ID_THEME_DARK = 1002 };
inline double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// (from decode.cpp)
// ---- shared view geometry: used by both the Direct3D 11 and Vulkan render paths ----
struct ViewGeometry {
  double cropW = 1, cropH = 1, cropX = 0, cropY = 0;  // source region, fractions of the decoded frame
  double displayDar = 1;                              // aspect ratio of the image on screen
  double targetScale = 1;                             // < 1 leaves a border around a smaller image
};

// (from audio.cpp)
struct MonSnap { int n; bool live; };

// (from control_bar.cpp)
struct DIB {
  HBITMAP bmp = nullptr;
  HDC dc = nullptr;
  void* bits = nullptr;
  int w = 0, h = 0;
  HGDIOBJ old = nullptr;
};

// (from control_bar.cpp)
struct ChromeFonts {
  float s;
  Gdiplus::FontFamily ui{L"Segoe UI"};
  Gdiplus::FontFamily mono{L"Consolas"};
  Gdiplus::Font sm{&ui, 12.f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel};
  Gdiplus::Font text{&ui, 13.f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel};
  Gdiplus::Font monoText{&mono, 12.f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel};
  Gdiplus::Font monoSmall{&mono, 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel};
  Gdiplus::Font brand{&ui, 12.f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel};
  explicit ChromeFonts(float scale) : s(scale) {}
};

// (from control_bar.cpp)
inline ChromeFonts* gChromeFonts = nullptr;

// (from photo_editor.cpp)
struct PhotoSnap { std::vector<uint8_t> px; int w = 0, h = 0; };

// (from photo_editor.cpp)
struct PhotoState {
  std::wstring path;
  int w = 0, h = 0;
  std::vector<uint8_t> px;               // BGRA, top-down
  std::vector<PhotoSnap> undo;
  float bright = 0, contrast = 0, sat = 0;  // -1..1
  bool cropMode = false;
  RECT crop{};
  int aspect = 0;
  int dragMode;                          // 0 none, 1 new, 2 move, 3..6 corner
  POINT dragPt{};
  RECT dragCrop{};
  int hot = -1, active = -1;             // control under the cursor / held down
  int slider = -1;
  bool sliderDrag = false;
};

// (from photo_editor.cpp)
inline PhotoState photo;

// ================= functions shared between modules =================

// ---- theme.cpp ----
void load_theme();
void set_dark_caption(HWND w, bool dark);
void apply_titlebar_theme();
COLORREF blend_color(COLORREF a, COLORREF b, double t);
HICON app_icon(bool compact);
void apply_app_icon(HWND w);
HICON app_icon_n(int size);
void apply_theme(bool dark, bool persist = true);
bool system_dark_mode();
void apply_theme_mode(int mode);

// ---- decode.cpp ----
ViewGeometry view_geometry(double sourceDar, double windowAspect);
void vk_resize();
void vk_draw();
void vk_shutdown();
void select_surface(bool vk);
AVCodecContext* open_dec(AVStream* s);
bool make_swr();
void destroy_video_filters();
void demux_loop();
void video_loop();

// ---- audio.cpp ----
MonSnap mon_snapshot(float (*dst)[2], int want);
void mon_bands(const float (*src)[2], int n, float* dbOut, int bands);
void audio_loop();
double clock_s();

// ---- render_d3d11.cpp ----
void make_rtv();
void init_d3d();
void init_hw();
void draw();
void image_zoom_step(int n);
void image_pan_px(int dx, int dy);
void hd709(SwsContext* s, const AVFrame* f);
bool encode_image_file(const AVFrame* src, int dstW, int dstH, AVPixelFormat pix, AVCodecID codecId, const std::wstring& path);
void show(AVFrame* f, double t, int dir = 1);
void image_rotate(int dir);

// ---- playback.cpp ----
void apply_vol();
void set_vol(int v);
void toggle_mute();
void set_repeat(int mode);
void choose_repeat(int mode);
void reveal_fs_bar();
void reveal_fs_ui(bool force = false);
void toggle_stats();
int px(int v);
bool status_shown();
void apply_ui_fonts();
void layout();
void toggle_fs();
void apply_seek();
void seek_to(double t, double tol = 0, bool force = false);
int speed_index(double speed);
void set_speed(double speed);
void set_pause(bool p);
void toggle_pause();
void step(int n);
std::wstring ftime(double s);
std::wstring num(double v, const wchar_t* unit);
void ui_tick();
void stats_tick();
void stats_loop();

// ---- thumbnails.cpp ----
void thumb_loop(std::string path, double t0, double d);
void preview_show(int v);

// ---- media.cpp ----
void close_media();
std::string to_utf8(const std::wstring& w);
std::wstring from_utf8(const std::string& s);
void save_aspect(int mode);
void save_crop(int mode);
std::wstring display_name(const std::wstring& path);
bool open_media(const wchar_t* wp);
void open_dialog();
std::wstring screenshots_dir();
void save_frame(bool ask);
void save_recent();
void load_recent();
void open_folder_dialog();
void open_multiple_dialog();
void open_network_dialog();
void open_disc_dialog();
void play_index(int index);
void start_playlist(const std::vector<std::wstring>& files, int index);
bool reopen_current(bool preservePosition = true);
void next_track(bool manual);
void prev_track();

// ---- subtitles.cpp ----
std::wstring trim_w(const std::wstring& s);
std::wstring replace_all(std::wstring s, const std::wstring& from, const std::wstring& to);
void load_subtitles(int streamIndex, const std::wstring& external = L"", bool notify = false);
void hide_subtitle_overlay();
void subtitle_tick();

// ---- osd.cpp ----
LRESULT CALLBACK osdproc(HWND h, UINT m, WPARAM w, LPARAM l);
void osdShow(const std::wstring& text);

// ---- dialogs.cpp ----
std::wstring shorten_w(const std::wstring& s, size_t maxLen);
std::wstring menu_escape(const std::wstring& s);
std::wstring format_speed(double v);
std::wstring format_delay(double v);
bool parse_double_text(const std::wstring& text, double& out);
bool parse_clock_text(const std::wstring& text, double& out);
std::wstring metadata_value(AVDictionary* d, const char* key);
std::wstring build_media_info(bool codecOnly);
void show_media_information(bool codecOnly);
void show_video_stats();
void init_dialog(HWND h);
void paint_dialog_button(const DRAWITEMSTRUCT* di);
LRESULT CALLBACK infoproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_info(const std::wstring& title, const std::wstring& body, HWND owner = nullptr);
bool ask(HWND owner, const std::wstring& title, const std::wstring& body, const std::wstring& yesLabel = L"Yes");
LRESULT CALLBACK promptproc(HWND h, UINT m, WPARAM w, LPARAM l);
bool prompt_text(const wchar_t* title, const wchar_t* label, std::wstring& value, HWND owner = nullptr);
LRESULT CALLBACK colorproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_color_adjustments();
LRESULT CALLBACK eqproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_equalizer();
LRESULT CALLBACK cacheproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_cache_settings();
LRESULT CALLBACK perfproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_performance_monitor();
void refresh_playlist_window();
LRESULT CALLBACK playlistproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_playlist();

// ---- ffmpeg_jobs.cpp ----
std::wstring quote_arg(const std::wstring& s);
void cancel_ffmpeg_job();
void start_ffmpeg_job(const std::wstring& title, const std::wstring& args, const std::wstring& output, bool openAfter);
void create_proxy();
void transcode_media();
void clear_cache();
void export_debug_log();

// ---- menu_commands.cpp ----
std::vector<int> media_streams(AVMediaType type);
HMENU build_top_menu(int index);
void handle_menu_command(UINT cmd);

// ---- input.cpp ----
bool on_key(WPARAM vk, LPARAM lp);
void on_wheel(int delta, int keys);
LRESULT CALLBACK ambientprefproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_ambient_settings();
void show_settings();

// ---- control_bar.cpp ----
void dib_free(DIB& d);
bool dib_ready(DIB& d, HDC ref, int w, int h);
Gdiplus::Color gp(COLORREF c, int a = 255);
Gdiplus::RectF rectf(const RECT& r);
bool rect_empty(const RECT& r);
void round_path(Gdiplus::GraphicsPath& p, const Gdiplus::RectF& r, float rad);
void fill_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c);
void stroke_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c, float width);
ChromeFonts& chrome_fonts();
void draw_text(Gdiplus::Graphics& g, const std::wstring& s, const Gdiplus::Font& f, const Gdiplus::RectF& r, const Gdiplus::Color& c, Gdiplus::StringAlignment align, bool ellipsis = true);
float capsule_show_progress();
LRESULT CALLBACK barproc(HWND h, UINT m, WPARAM w, LPARAM l);
void capsule_layout(bool show);
LRESULT CALLBACK capsuleproc(HWND h, UINT m, WPARAM w, LPARAM l);

// ---- photo_editor.cpp ----
void photo_pill(Gdiplus::Graphics& g, const RECT& r, const std::wstring& s, bool on, int state);
LRESULT CALLBACK photoproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_photo_editor();

// ---- audio_monitor.cpp ----
LRESULT CALLBACK monitorproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_audio_monitor();

// ---- audio_editor.cpp ----
std::wstring aed_clock(double s);
std::wstring aed_clock_ms(double s);
void aed_slider(Gdiplus::Graphics& g, const RECT& r, float t, bool hot);
std::wstring af_num(double v);
LRESULT CALLBACK aeditproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_audio_editor();

// ---- video_editor.cpp ----
LRESULT CALLBACK vedproc(HWND h, UINT m, WPARAM w, LPARAM l);
void show_video_editor(bool crop = false);

// ---- menu_popup.cpp ----
void popup_top_menu(int index, int sx, int sy);
LRESULT CALLBACK menubarproc(HWND h, UINT m, WPARAM w, LPARAM l);

// ---- main.cpp ----
void apply_setting(const std::string& id);
void sync_settings_host();
