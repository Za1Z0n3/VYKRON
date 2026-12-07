#include "app.h"
// ================= input =================

// ================= input =================
bool on_key(WPARAM vk, LPARAM lp) {
  bool shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0;
  bool rep = (lp >> 30) & 1;  // auto-repeat: only seeking/volume/stepping may repeat
  if (vyk::dispatchKey((UINT)vk, ctrl, alt, shift, rep)) return true;
  if (!ctrl && !alt && vk == 'H' && !rep) {  // A/B test: Vulkan compute decoding <-> CPU decoding
    useVk = !useVk;
    if (fmt) {
      std::wstring p = curPath;
      double rel = curT - tstart;
      bool was = paused;
      if (open_media(p.c_str())) {
        if (was) set_pause(true);
        seek_to(tstart + rel, 0, true);
      }
    }
    return true;
  }
  if (vk == VK_ESCAPE && fs) { toggle_fs(); return true; }  // never closes the app
  return false;
}

void on_wheel(int delta, int keys) {  // configurable in Settings > Keyboard & Mouse
  static int acc;
  acc += delta;
  int n = acc / 120;
  acc -= n * 120;
  if (!n) return;
  if (mediaKind == MK_IMAGE) { image_zoom_step(n); return; }  // the wheel owns the still's scale
  int sens = std::clamp(vyk::i("mouse.wheelSensitivity"), 1, 10);
  std::string mode = vyk::s("mouse.wheel");
  if (mode == "Nothing") return;
  if (mode == "Seek") { seek_to(curT + n * sens); return; }
  if (mode == "Zoom") {
    zoomFactor = std::clamp(zoomFactor * std::pow(1.15, n), 0.1, 4.0);
    vyk::set("video.zoom", std::to_string((int)std::lround(zoomFactor * 100.0)));
    if (lastf) draw();
    return;
  }
  if (GetKeyState(VK_MENU) < 0) seek_to(curT + n);
  else if (keys & MK_SHIFT) step(n);
  else if (keys & MK_CONTROL) step(5 * n);
  else set_vol(vol + n * sens);
}

static void put_number(HWND h, int id, int y, const wchar_t* label, int value, const wchar_t* hint) {
  CreateWindowW(L"STATIC", label, WS_CHILD | WS_VISIBLE, 22, y + 7, 140, 20, h, 0, GetModuleHandleW(0), 0);
  wchar_t n[12]; swprintf(n, 12, L"%d", value);
  CreateWindowExW(0, L"EDIT", n, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 170, y, 90, 34, h, (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
  HWND hintLabel = CreateWindowW(L"STATIC", hint, WS_CHILD | WS_VISIBLE, 274, y + 7, 124, 20, h, 0, GetModuleHandleW(0), 0);
  SetPropW(hintLabel, L"uiMuted", (HANDLE)1);
}

LRESULT CALLBACK ambientprefproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
    {
      HWND intro = CreateWindowW(L"STATIC", L"The player renders nested, enlarged copies of the picture behind the original frame.",
                                 WS_CHILD | WS_VISIBLE, 22, 18, 376, 40, h, 0, GetModuleHandleW(0), 0);
      SetPropW(intro, L"uiMuted", (HANDLE)1);
      put_number(h, 2301, 70, L"Copies", ambientCopies, L"1+");
      put_number(h, 2302, 114, L"Blur", ambientBlur, L"0\u201330");
      put_number(h, 2303, 158, L"Darkening", ambientDarken, L"0\u201395 %");
      put_number(h, 2304, 202, L"Expansion", ambientExpand, L"10\u2013150 %");
      CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 192, 270, 100, 32, h, (HMENU)2311, GetModuleHandleW(0), 0);
      CreateWindowW(L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 300, 270, 100, 32, h, (HMENU)2310, GetModuleHandleW(0), 0);
      SetPropW(h, L"uiFooter", (HANDLE)(INT_PTR)254);
      init_dialog(h);
      return 0;
    }
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_CTLCOLOREDIT: return ui::ctl_field((HDC)w);
    case WM_DRAWITEM: paint_dialog_button((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_COMMAND:
      if (LOWORD(w) == 2310) {
        BOOL ok;
        vyk::set("ui.ambientCopies", std::to_string(std::max(1, (int)GetDlgItemInt(h, 2301, &ok, FALSE))));
        vyk::set("ui.ambientBlur", std::to_string(std::clamp((int)GetDlgItemInt(h, 2302, &ok, FALSE), 0, 30)));
        vyk::set("ui.ambientDarken", std::to_string(std::clamp((int)GetDlgItemInt(h, 2303, &ok, FALSE), 0, 95)));
        vyk::set("ui.ambientExpand", std::to_string(std::clamp((int)GetDlgItemInt(h, 2304, &ok, FALSE), 10, 150)));
        vyk::saveNow();
        apply_setting("ui.ambientCopies");
        return 0;
      }
      if (LOWORD(w) == 2311) DestroyWindow(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: hAmbientPrefs = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_ambient_settings() {
  if (hAmbientPrefs) { ShowWindow(hAmbientPrefs, SW_SHOWNORMAL); SetForegroundWindow(hAmbientPrefs); return; }
  hAmbientPrefs = ui::create(L"VykAmbientSettings", L"Ambient Light", 420, 322, hwnd);
  if (hAmbientPrefs) ShowWindow(hAmbientPrefs, SW_SHOW);
}

void show_settings() {
  vyk::openSettings();
}
