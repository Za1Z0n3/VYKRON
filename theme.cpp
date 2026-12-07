#include "app.h"
static void save_theme() {
  HKEY key;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\VYKRON", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD value = darkTheme ? 1 : 0;
    RegSetValueExW(key, L"DarkTheme", 0, REG_DWORD, (const BYTE*)&value, sizeof value);
    value = (DWORD)themeMode; RegSetValueExW(key, L"ThemeMode", 0, REG_DWORD, (const BYTE*)&value, sizeof value);
    RegCloseKey(key);
  }
}

void load_theme() {
  DWORD value = 0, size = sizeof value, type = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\VYKRON", L"DarkTheme", RRF_RT_REG_DWORD, &type, &value, &size) == ERROR_SUCCESS)
    darkTheme = value != 0;
  themeMode = darkTheme ? 1 : 0;
  value = 0; size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\VYKRON", L"ThemeMode", RRF_RT_REG_DWORD, &type, &value, &size) == ERROR_SUCCESS)
    themeMode = std::clamp((int)value, 0, 2);
}

void set_dark_caption(HWND w, bool dark) {
  // Only tints the native caption / Windows 11 border; older systems ignore the attribute.
  using DwmSetWindowAttributeFn = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  auto set = dwm ? (DwmSetWindowAttributeFn)GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr;
  if (set && w) {
    BOOL d = dark;
    set(w, 20, &d, sizeof d);  // DWMWA_USE_IMMERSIVE_DARK_MODE
    set(w, 19, &d, sizeof d);  // the pre-20H1 variant of the same attribute
  }
  if (dwm) FreeLibrary(dwm);
}
void apply_titlebar_theme() {
  // The window has no native caption; the dark flag only tints the Windows 11 window border.
  set_dark_caption(hwnd, darkTheme);
}

// Native popup menus follow the app theme only through the undocumented uxtheme ordinals; without them a dark
// player still drops a white menu on the screen.
static void apply_menu_theme(bool dark) {
  static HMODULE ux = LoadLibraryW(L"uxtheme.dll");
  static auto setMode = ux ? (int(WINAPI*)(int))GetProcAddress(ux, (LPCSTR)135) : nullptr;
  static auto flush = ux ? (void(WINAPI*)())GetProcAddress(ux, (LPCSTR)136) : nullptr;
  if (setMode) setMode(dark ? 2 : 3);  // ForceDark / ForceLight
  if (flush) flush();
}

COLORREF blend_color(COLORREF a, COLORREF b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  auto mix = [&](int x, int y) { return (int)std::lround(x + (y - x) * t); };
  return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

// ---- window icons ----
// Both icons are embedded (vykron.rc). Handles are cached for the process lifetime so existing windows
// keep a valid handle across theme switches.
HICON app_icon(bool compact) {
  static HICON cache[2][2];
  bool dark = darkTheme;
  HICON& h = cache[dark ? 1 : 0][compact ? 1 : 0];
  if (!h) {
    int cx = GetSystemMetrics(compact ? SM_CXSMICON : SM_CXICON);
    int cy = GetSystemMetrics(compact ? SM_CYSMICON : SM_CYICON);
    h = (HICON)LoadImageW(GetModuleHandleW(nullptr),
                          MAKEINTRESOURCEW(dark ? IDI_APP_ICON_DARK : IDI_APP_ICON_LIGHT),
                          IMAGE_ICON, cx, cy, 0);
  }
  return h;
}

void apply_app_icon(HWND w) {
  SendMessageW(w, WM_SETICON, ICON_BIG, (LPARAM)app_icon(false));
  SendMessageW(w, WM_SETICON, ICON_SMALL, (LPARAM)app_icon(true));
}

// Theme-aware icon at a chosen pixel size, for the title bar's brand mark.
HICON app_icon_n(int size) {
  static HICON cache[2][3];
  static const int sizes[3] = {16, 20, 24};
  int k = size >= 23 ? 2 : size >= 19 ? 1 : 0;
  HICON& h = cache[darkTheme ? 1 : 0][k];
  if (!h)
    h = (HICON)LoadImageW(GetModuleHandleW(nullptr),
                          MAKEINTRESOURCEW(darkTheme ? IDI_APP_ICON_DARK : IDI_APP_ICON_LIGHT),
                          IMAGE_ICON, sizes[k], sizes[k], 0);
  return h;
}

// A theme switch must reach windows that already exist and the classes of dialogs opened later.
static void refresh_app_icons() {
  EnumWindows([](HWND w, LPARAM) -> BOOL {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    apply_app_icon(w);
    if (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) {
      SetClassLongPtrW(w, GCLP_HICON, (LONG_PTR)app_icon(false));
      SetClassLongPtrW(w, GCLP_HICONSM, (LONG_PTR)app_icon(true));
    }
    return TRUE;
  }, 0);
}

void apply_theme(bool dark, bool persist) {
  if (themeMode == 3) {
    C_BG = vyk::color("ui.bg");
    C_PANEL = vyk::color("ui.control");
    C_TEXT = vyk::color("ui.text");
    C_CYAN = vyk::color("ui.accent");
    darkTheme = (GetRValue(C_BG) + GetGValue(C_BG) + GetBValue(C_BG)) < 3 * 128;
    C_MUTED = blend_color(C_TEXT, C_BG, 0.45);
    C_DIM = blend_color(C_TEXT, C_BG, 0.66);
    C_BORDER = blend_color(C_TEXT, C_BG, darkTheme ? 0.14 : 0.10);
    C_TRACK = blend_color(C_TEXT, C_PANEL, darkTheme ? 0.12 : 0.10);
    C_BUFFER = blend_color(C_TEXT, C_PANEL, darkTheme ? 0.22 : 0.18);
    C_ACCENT = darkTheme ? RGB(0x1F, 0x7B, 0xFF) : RGB(0x0A, 0x5C, 0xE6);
    C_RAISED = blend_color(C_PANEL, C_ACCENT, darkTheme ? 0.16 : 0.10);
  } else if (dark) {
    // Navy-tinted neutrals from the icon's dark end; text greys keep >= 4.5:1 on C_PANEL.
    darkTheme = true;
    C_BG = RGB(0x06, 0x0B, 0x1A); C_PANEL = RGB(0x0B, 0x14, 0x30); C_RAISED = RGB(0x16, 0x22, 0x4A);
    C_TEXT = RGB(0xEA, 0xF1, 0xFF); C_MUTED = RGB(0x93, 0xA3, 0xC8); C_DIM = RGB(0x76, 0x86, 0xAE);
    C_BORDER = RGB(0x1B, 0x2A, 0x55); C_TRACK = RGB(0x1B, 0x2A, 0x55); C_BUFFER = RGB(0x2A, 0x3D, 0x73);
    C_ACCENT = RGB(0x1F, 0x7B, 0xFF);
  } else {
    darkTheme = false;
    C_BG = RGB(0xF3, 0xF6, 0xFD); C_PANEL = RGB(0xFF, 0xFF, 0xFF); C_RAISED = RGB(0xE3, 0xEC, 0xFC);
    C_TEXT = RGB(0x0A, 0x15, 0x30); C_MUTED = RGB(0x4E, 0x5D, 0x80); C_DIM = RGB(0x5C, 0x6A, 0x8C);
    C_BORDER = RGB(0xDA, 0xE3, 0xF3); C_TRACK = RGB(0xE3, 0xEA, 0xF6); C_BUFFER = RGB(0xC4, 0xD2, 0xEC);
    C_ACCENT = RGB(0x0A, 0x5C, 0xE6);
  }
  if (themeMode != 3) C_CYAN = vyk::color("ui.accent");
  // The utility windows and the settings read the same palette through the ui kit.
  ui::pal = {C_BG, C_PANEL, darkTheme ? blend_color(C_PANEL, RGB(0xFF, 0xFF, 0xFF), 0.035) : RGB(0xFF, 0xFF, 0xFF),
             C_RAISED, C_BORDER, C_TEXT, C_MUTED, C_ACCENT, darkTheme};
  if (brBg) DeleteObject(brBg); if (brPanel) DeleteObject(brPanel);
  brBg = CreateSolidBrush(C_BG); brPanel = CreateSolidBrush(C_PANEL);
  apply_titlebar_theme();
  refresh_app_icons();
  apply_menu_theme(darkTheme);
  barStaticDirty = true;
  if (hMenuBar) InvalidateRect(hMenuBar, nullptr, TRUE);
  if (hBar) InvalidateRect(hBar, nullptr, TRUE);
  if (hCapsule) InvalidateRect(hCapsule, nullptr, FALSE);
  // Frames, fields and children of the open utility windows repaint from the new palette.
  HWND windows[] = {hPhoto, hMonitor, hAudioEditor, hVideoEditor, hColorDlg, hEqDlg, hCacheDlg, hPerfDlg, hPlaylist,
                    hAmbientPrefs, hMsg};
  for (HWND w : windows)
    if (w) RedrawWindow(w, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  if (hwnd) { InvalidateRect(hwnd, nullptr, TRUE); UpdateWindow(hwnd); }
  sync_settings_host();
  if (persist) save_theme();
}

bool system_dark_mode() {
  DWORD value = 0, size = sizeof value, type = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, &type, &value, &size) == ERROR_SUCCESS)
    return value == 0;
  return false;
}

void apply_theme_mode(int mode) {
  themeMode = std::clamp(mode, 0, 3);
  apply_theme(themeMode == 3 ? darkTheme : (themeMode == 2 ? system_dark_mode() : themeMode == 1), true);
}
