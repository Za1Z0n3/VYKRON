#include "app.h"
static bool fsUiVisible;
static double fsLastMotion;
static POINT fsLastMouse{};
static bool fsMouseKnown;
static bool cursorHidden;

// ================= controls =================
void apply_vol() {
  gainq = muted ? 0 : vol * 32768 / 100;
  if (hBar) InvalidateRect(hBar, nullptr, FALSE);
  if (hCapsule) InvalidateRect(hCapsule, nullptr, FALSE);
}
void set_vol(int v) {
  vol = std::clamp(v, 0, 100);
  if (vol > 0) muted = false;
  apply_vol();
  if (vyk::b("osd.volume")) osdShow(muted ? L"Muted" : L"Volume  " + std::to_wstring(vol) + L"%");
}
void toggle_mute() {
  muted = !muted;
  apply_vol();
  if (vyk::b("osd.volume")) osdShow(muted ? L"Muted" : L"Volume  " + std::to_wstring(vol) + L"%");
}
void set_repeat(int mode) {
  repeatMode = std::clamp(mode, 0, 2);
  if (hBar) InvalidateRect(hBar, nullptr, FALSE);
  if (hCapsule) InvalidateRect(hCapsule, nullptr, FALSE);
  osdShow(repeatMode == 2 ? L"Repeat: playlist" : repeatMode == 1 ? L"Repeat: current file" : L"Repeat: off");
}
// User choice: keep the matching settings in step so it survives a restart.  apply_setting
// uses set_repeat directly, which must not write back (it would clobber the other flag).
void choose_repeat(int mode) {
  set_repeat(mode);
  vyk::set("play.repeatCurrent", mode == 1 ? "1" : "0");
  vyk::set("play.repeatPlaylist", mode == 2 ? "1" : "0");
}
static void hide_cursor() {
  if (!cursorHidden) { while (ShowCursor(FALSE) >= 0) {} cursorHidden = true; }
}
static void show_cursor() {
  if (cursorHidden) { while (ShowCursor(TRUE) < 0) {} cursorHidden = false; }
}
void reveal_fs_bar() {
  if (!fs) return;
  fsLastMotion = now();
  if (!fsUiVisible) { fsUiVisible = true; layout(); }
}
void reveal_fs_ui(bool force) {
  if (!fs) return;
  // Windows re-sends WM_MOUSEMOVE to the window under a stationary cursor (and our own
  // window changes trigger it), so only a real position change counts as activity.
  POINT p;
  GetCursorPos(&p);
  if (!force && fsMouseKnown && p.x == fsLastMouse.x && p.y == fsLastMouse.y) return;
  fsLastMouse = p;
  fsMouseKnown = true;
  show_cursor();
  reveal_fs_bar();
}
void toggle_stats() {
  statsVisible = !statsVisible;
  layout();
  InvalidateRect(hwnd, nullptr, TRUE);
}

// ---- responsive UI metrics ----
int px(int v) { return std::max(1, (int)std::lround(v * uiScale)); }
static bool ui_shown() { return !fs || fsUiVisible; }
static bool topbar_shown() { return ui_shown() && !vyk::b("ui.hideMenu"); }
static bool controls_shown() { return showControls && ui_shown(); }
bool status_shown() { return controls_shown() && (showStatusBar || statsVisible); }
static int top_panel_h() { return topbar_shown() ? px(std::max(20, vyk::i("ui.topbarHeight"))) : 0; }
static int bottom_panel_h() {
  if (!controls_shown()) return 0;
  if (mediaKind == MK_IMAGE) return px(56) + (status_shown() ? px(20) : 0);  // a still owns no timeline
  bool minimal = compactMode || vyk::b("ui.minimal");
  int base = minimal ? 68 : std::max(76, vyk::i("ui.bottombarHeight"));
  return px(base) + (status_shown() ? px(20) : 0);
}

void apply_ui_fonts() {
  int h1 = std::max(8, (int)std::lround(std::max(8, vyk::i("ui.fontSize")) * uiScale));
  int h2 = std::max(7, (int)std::lround(std::max(7, vyk::i("ui.smallFontSize")) * uiScale));
  HFONT nf = CreateFontW(-h1, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  HFONT ns = CreateFontW(-h2, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  if (uiFont) DeleteObject(uiFont);
  if (uiFontSmall) DeleteObject(uiFontSmall);
  uiFont = nf;
  uiFontSmall = ns;
  barStaticDirty = true;
  if (hwnd) InvalidateRect(hwnd, nullptr, TRUE);
  if (hBar) InvalidateRect(hBar, nullptr, TRUE);
  if (hMenuBar) InvalidateRect(hMenuBar, nullptr, TRUE);
}

void layout() {
  if (!hvideo) return;
  RECT r; GetClientRect(hwnd, &r);
  int W = r.right, H = r.bottom;
  int topH = fs ? 0 : top_panel_h();
  int panelH = bottom_panel_h();
  int vh = fs ? H : std::max(1, H - topH - panelH);
  MoveWindow(hvideo, 0, topH, W, vh, TRUE);
  if (hvk) MoveWindow(hvk, 0, topH, W, vh, TRUE);

  bool top = topbar_shown();
  if (hMenuBar) {
    ShowWindow(hMenuBar, top ? SW_SHOW : SW_HIDE);
    if (top) MoveWindow(hMenuBar, 0, 0, W, topH, TRUE);
  }
  bool ctl = controls_shown();
  if (hBar) {
    ShowWindow(hBar, (ctl && !fs) ? SW_SHOW : SW_HIDE);
    if (ctl && !fs) MoveWindow(hBar, 0, H - panelH, W, panelH, TRUE);
  }
  if (hCapsule) capsule_layout(fs && fsUiVisible);
}

void toggle_fs() {
  static WINDOWPLACEMENT wp{sizeof wp};
  if (!fs) {
    GetWindowPlacement(hwnd, &wp);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    fs = true;
    fsUiVisible = true; fsLastMotion = now();
    GetCursorPos(&fsLastMouse);  // the first mouse message after the resize is not a real move
    fsMouseKnown = true;
    if (vyk::b("win.autoHideFullscreen")) hide_cursor();
    SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
  } else {
    fs = false;
    fsUiVisible = false;
    show_cursor();
    SetWindowLongPtrW(hwnd, GWL_STYLE, (WS_OVERLAPPEDWINDOW & ~WS_CAPTION) | WS_VISIBLE);
    SetWindowPlacement(hwnd, &wp);
    SetWindowPos(hwnd, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  }
  layout();
  osdShow(fs ? L"Fullscreen" : L"Windowed");
  vyk::runTrigger("fullscreen");
}

// ================= playback commands (main thread) =================
// Send the newest pending seek to the demuxer. Older requests that were never sent are simply replaced.
void apply_seek() {
  reqDirty = false; lastApply = now();
  {
    std::lock_guard<std::mutex> l(mtx);
    seekReq = true; seekT = reqT; seekTol = reqTol;
    pendingShow = paused ? 1 : 0;  // while paused, show the first frame at the target
  }
  shownSince = false; wantSeek = true;
  cv.notify_all();
}

void seek_to(double t, double tol, bool force) {  // t: absolute stream time, seconds
  if (!fmt || mediaKind == MK_IMAGE) return;
  if (dur > 0) t = std::min(t, tstart + dur - 0.05);
  t = std::max(t, tstart);
  if (!force && lastf && !reqDirty && std::fabs(t - lastfT) < fd * 0.5) return;  // already there: no file seek
  reqT = t; reqTol = tol; reqDirty = true;
  curT = t; finished = false; tReq = now();
  free_vf(hist); free_vf(fut);
  if (now() - lastApply >= kSeekGap) apply_seek();  // else the main loop sends the latest one in a moment
}

int speed_index(double speed) {
  int best = 0;
  for (int i = 1; i < kSpeedCount; i++)
    if (std::fabs(kSpeeds[i] - speed) < std::fabs(kSpeeds[best] - speed)) best = i;
  return best;
}

void set_speed(double speed) {
  speed = std::clamp(speed, speedMin, speedMax);
  if (std::fabs(speed - playSpeed) < 0.001) return;
  playSpeed = speed;
  // The resampler's output rate depends on the speed.  Re-seeking rebuilds it on the audio thread
  // (and restarts waveOut), so the change is applied without touching swr from the UI thread.
  if (fmt) seek_to(curT, fd / 2, true);
  if (vyk::b("osd.speed")) {
    wchar_t b[32];
    swprintf(b, 32, L"Speed  %.2fx", playSpeed);
    osdShow(b);
  }
}

void set_pause(bool p) {
  if (!fmt || p == paused || mediaKind == MK_IMAGE) return;
  bool resync = false;
  if (!p) {
    free_vf(fut);  // frames we stepped back over are behind the clock now
    { std::lock_guard<std::mutex> l(mtx); pendingShow = 0; }
    if (ai >= 0) {
      double c;
      { std::lock_guard<std::mutex> l(mtx); c = clock_s(); }
      resync = c > -1e8 && std::fabs(curT - c) > 2 * fd;  // stepped away from where the audio is
    } else wall0 = -1;  // re-anchor the wall clock on the next frame
  }
  paused = p;
  if (ai >= 0 && wo) { if (p) waveOutPause(wo); else waveOutRestart(wo); }
  if (resync) seek_to(curT, fd / 2, true);
  vyk::runTrigger(p ? "stop" : "play");
}

void toggle_pause() {
  if (!fmt || mediaKind == MK_IMAGE) return;
  if (finished) { seek_to(tstart, 0, true); return; }  // play again from the start
  set_pause(!paused);
  osdShow(paused ? L"Paused" : L"Playing");
}

void step(int n) {  // frame stepping: n > 0 forward, n < 0 backward
  if (!fmt || vi < 0 || mediaKind == MK_IMAGE || !n) return;
  set_pause(true);
  if (n > 0) {
    while (n > 0 && !fut.empty()) { VF f = fut.front(); fut.pop_front(); show(f.f, f.t, 1); n--; }  // already decoded
    if (n > 0) { std::lock_guard<std::mutex> l(mtx); pendingShow += n; }                             // from the queue
  } else if ((size_t)-n <= hist.size()) {
    for (int k = -n; k > 0; k--) { VF f = hist.back(); hist.pop_back(); show(f.f, f.t, -1); }       // instant
  } else {
    seek_to(curT + n * fd, fd / 2);  // keyframe seek + decode forward, showing the first frame near the target
  }
}

std::wstring ftime(double s) {
  int t = (int)std::max(0.0, s);
  wchar_t b[24];
  if (t >= 3600) swprintf(b, 24, L"%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
  else swprintf(b, 24, L"%d:%02d", t / 60, t % 60);
  return b;
}

std::wstring num(double v, const wchar_t* unit) {
  if (v < 0) return L"n/a";
  wchar_t b[24];
  swprintf(b, 24, L"%.0f%ls", v, unit);
  return b;
}

void ui_tick() {
  if (fs) {
    double delay = vyk::b("win.autoHideFullscreen")
                       ? std::clamp(vyk::i("win.hideDelay"), 500, 10000) / 1000.0
                       : 1e9;
    if (fsUiVisible && now() - fsLastMotion > delay) {
      fsUiVisible = false;
      layout();
    }
    // hide the cursor together with the capsule's fade-out, not before it
    if (!fsUiVisible && !cursorHidden && capsule_show_progress() <= 0.02f) hide_cursor();
  }
  static double next;
  if (now() < next) return;
  next = now() + 1.0 / 60.0;  // display-rate UI; the slider should not visibly jump between decoded frames
  double playT = curT;
  if (fmt && !paused && !reqDirty) {
    std::lock_guard<std::mutex> l(mtx);
    double c = clock_s();
    if (c > -1e8) {
      playT = c;
      if (vi < 0) curT = c;  // audio-only: no video frame timestamps to advance the position
    }
  }
  if (fmt && !paused && abLoopActive && abA >= 0 && abB > abA && playT >= abB) {
    seek_to(abA, 0, true);
    playT = abA;
  }
  subtitle_tick();
  double rel = std::max(0.0, playT - tstart);
  if (dur > 0) rel = std::min(rel, dur);  // waveOut can keep its clock moving through final padding silence
  uiPosSec = rel;
  static int lastState = -1, lastPosKey = -1;
  int state = (paused ? 1 : 0) | (muted ? 2 : 0) | (repeatMode << 2) | (finished ? 32 : 0);
  int posKey = (int)std::lround(uiPosSec * 10);
  if (!paused || state != lastState || posKey != lastPosKey) {
    if (hBar) InvalidateRect(hBar, nullptr, FALSE);
    if (hCapsule && IsWindowVisible(hCapsule)) InvalidateRect(hCapsule, nullptr, FALSE);
  }
  lastState = state;
  lastPosKey = posKey;
  static bool lastFinished = false;
  if (finished && !lastFinished) vyk::runTrigger("end");
  lastFinished = finished;
  vyk::macroTick();
}

void stats_tick() {  // the bar repaints its status line twice a second; the panel itself is cheap
  static double next;
  if (now() < next) return;
  next = now() + 0.5;
  if (hBar && status_shown()) InvalidateRect(hBar, nullptr, FALSE);
  if (hCapsule && IsWindowVisible(hCapsule)) InvalidateRect(hCapsule, nullptr, FALSE);
}

// Background sampler: process CPU load and GPU engine load (Windows performance counters).
void stats_loop() {
  PDH_HQUERY q = nullptr;
  PDH_HCOUNTER pc = nullptr;
  wchar_t path[96];
  swprintf(path, 96, L"\\GPU Engine(pid_%lu_*)\\Utilization Percentage", GetCurrentProcessId());
  bool gpu = PdhOpenQueryW(nullptr, 0, &q) == ERROR_SUCCESS && PdhAddEnglishCounterW(q, path, 0, &pc) == ERROR_SUCCESS;
  if (gpu) PdhCollectQueryData(q);
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  auto u64 = [](const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
  auto cpu_now = [&] { FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); return u64(k) + u64(u); };
  auto wall_now = [&] { FILETIME t; GetSystemTimeAsFileTime(&t); return u64(t); };
  ULONGLONG lc = cpu_now(), lw = wall_now();
  while (!statQuit) {
    for (int i = 0; i < 10 && !statQuit; i++) Sleep(100);
    ULONGLONG c2 = cpu_now(), w2 = wall_now();
    if (w2 > lw) sCpu = (c2 - lc) * 100.0 / ((w2 - lw) * si.dwNumberOfProcessors);
    lc = c2; lw = w2;
    if (!gpu || PdhCollectQueryData(q) != ERROR_SUCCESS) continue;
    DWORD sz = 0, n = 0;
    PdhGetFormattedCounterArrayW(pc, PDH_FMT_DOUBLE, &sz, &n, nullptr);  // first call only reports the buffer size
    if (!sz) continue;
    std::vector<char> buf(sz);
    auto* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
    if (PdhGetFormattedCounterArrayW(pc, PDH_FMT_DOUBLE, &sz, &n, it) != ERROR_SUCCESS) continue;
    double dec = 0, d3 = 0, comp = 0;
    for (DWORD i = 0; i < n; i++) {
      if (wcsstr(it[i].szName, L"engtype_VideoDecode")) dec += it[i].FmtValue.doubleValue;
      else if (wcsstr(it[i].szName, L"engtype_3D")) d3 += it[i].FmtValue.doubleValue;
      else if (wcsstr(it[i].szName, L"engtype_Compute")) comp += it[i].FmtValue.doubleValue;
    }
    sDec = dec; s3d = d3; sCompute = comp;
  }
  if (q) PdhCloseQuery(q);
}
