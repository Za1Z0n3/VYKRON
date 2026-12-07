#include "app.h"
static int seekStep = 5, seekAltStep = 15, frameStep = 1;
static bool gStartupPhase = true;
static POINT imgDragPt{};
static void playback_tick();
static void apply_all_settings();
static vyk::Host make_settings_host();

static LRESULT CALLBACK pproc(HWND h, UINT m, WPARAM w, LPARAM l) {  // thumbnail popup
  if (m == WM_ERASEBKGND) return 1;
  if (m == WM_PAINT) {
    PAINTSTRUCT ps2; HDC dc = BeginPaint(h, &ps2);
    RECT r; GetClientRect(h, &r);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    if (!pvbuf.empty()) {
      BITMAPINFO bi{};
      bi.bmiHeader = {sizeof(BITMAPINFOHEADER), kThumbW, -pvH, 1, 32, BI_RGB};  // negative height: top-down
      SetDIBitsToDevice(dc, 2, 2, kThumbW, pvH, 0, 0, 0, pvH, pvbuf.data(), &bi, DIB_RGB_COLORS);
    }
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    RECT tr{0, r.bottom - 20, r.right, r.bottom};
    DrawTextW(dc, pvText, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    EndPaint(h, &ps2);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK subproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
  }
  return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK vproc(HWND h, UINT m, WPARAM w, LPARAM l) {  // the D3D11 surface
  switch (m) {
    case WM_SIZE:
      if (sc && w != SIZE_MINIMIZED) {
        cx->OMSetRenderTargets(0, 0, 0); rtv.Reset();
        sc->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
        make_rtv(); draw();
      }
      return 0;
    case WM_PAINT: ValidateRect(h, 0); draw(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:
      reveal_fs_ui();
      if (imgDragging) {  // still image: drag pans the zoomed picture
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        image_pan_px(x - imgDragPt.x, y - imgDragPt.y);
        imgDragPt = {x, y};
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (mediaKind == MK_IMAGE && imageZoom > 1.0f) {
        SetCapture(h);
        imgDragging = true;
        imgDragPt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        return 0;
      }
      break;
    case WM_LBUTTONUP:
      if (imgDragging || (mediaKind == MK_IMAGE && imageZoom > 1.0f && GetCapture() == h)) {
        imgDragging = false;
        if (GetCapture() == h) ReleaseCapture();
        return 0;
      }
      vyk::dispatchMouse("left");
      return 0;
    case WM_RBUTTONUP: vyk::dispatchMouse("right"); return 0;
    case WM_MBUTTONUP: vyk::dispatchMouse("middle"); return 0;
    case WM_XBUTTONUP: vyk::dispatchMouse(HIWORD(w) == XBUTTON1 ? "x1" : "x2"); return 0;
    case WM_LBUTTONDBLCLK: vyk::dispatchMouse("", true); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK kproc(HWND h, UINT m, WPARAM w, LPARAM l) {  // the Vulkan surface
  switch (m) {
    case WM_SIZE: if (w != SIZE_MINIMIZED) { vk_resize(); vk_draw(); } return 0;
    case WM_PAINT: ValidateRect(h, 0); vk_draw(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:
      reveal_fs_ui();
      if (imgDragging) {  // still image: drag pans the zoomed picture
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        image_pan_px(x - imgDragPt.x, y - imgDragPt.y);
        imgDragPt = {x, y};
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (mediaKind == MK_IMAGE && imageZoom > 1.0f) {
        SetCapture(h);
        imgDragging = true;
        imgDragPt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        return 0;
      }
      break;
    case WM_LBUTTONUP:
      if (imgDragging || (mediaKind == MK_IMAGE && imageZoom > 1.0f && GetCapture() == h)) {
        imgDragging = false;
        if (GetCapture() == h) ReleaseCapture();
        return 0;
      }
      vyk::dispatchMouse("left");
      return 0;
    case WM_RBUTTONUP: vyk::dispatchMouse("right"); return 0;
    case WM_MBUTTONUP: vyk::dispatchMouse("middle"); return 0;
    case WM_XBUTTONUP: vyk::dispatchMouse(HIWORD(w) == XBUTTON1 ? "x1" : "x2"); return 0;
    case WM_LBUTTONDBLCLK: vyk::dispatchMouse("", true); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// Playback is also driven by this timer: modal loops (menu, window drag) block the main loop but still
// dispatch timer messages, so the video keeps playing.
static constexpr UINT_PTR kPlayTimer = 1;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_NCCALCSIZE:
      // The menu strip is the title bar. Giving the client the whole window removes the native
      // frame (the black strip above the menu) while WS_THICKFRAME keeps resize borders working.
      if (w) return 0;
      break;
    case WM_NCACTIVATE:
      // Without WS_CAPTION but with WS_SYSMENU, DefWindowProc paints a classic title bar over the
      // client when the window is deactivated (e.g. while Preferences is open). Claim it is done.
      return TRUE;
    case WM_NCPAINT:
      return 0;
    case WM_NCHITTEST: {
      if (IsZoomed(h) || fs) break;
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      RECT wr;
      GetWindowRect(h, &wr);
      int b = px(6);
      bool left = p.x < wr.left + b, right = p.x >= wr.right - b;
      bool top = p.y < wr.top + b, bottom = p.y >= wr.bottom - b;
      if (top && left) return HTTOPLEFT;
      if (top && right) return HTTOPRIGHT;
      if (bottom && left) return HTBOTTOMLEFT;
      if (bottom && right) return HTBOTTOMRIGHT;
      if (left) return HTLEFT;
      if (right) return HTRIGHT;
      if (top) return HTTOP;
      if (bottom) return HTBOTTOM;
      break;
    }
    case WM_GETMINMAXINFO: {
      // Without a frame the maximised client would reach under the taskbar.
      auto* mm = (MINMAXINFO*)l;
      MONITORINFO mi{sizeof mi};
      GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
      mm->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
      mm->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
      mm->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
      mm->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
      return 0;
    }
    case WM_TIMER:
      if (w == kPlayTimer) { playback_tick(); return 0; }
      break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r);
      FillRect(dc, &r, brBg);
      EndPaint(h, &ps); return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = (HDC)w; SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, C_TEXT);
      return (LRESULT)brPanel;
    }
    case WM_SIZE:
      layout();
      subtitle_tick();
      return 0;
    case WM_SETTEXT:  // the menu bar shows the window title, so it repaints on a title change
      if (hMenuBar) InvalidateRect(hMenuBar, nullptr, FALSE);
      break;
    case WM_MOVE:
      subtitle_tick();
      return 0;
    case WM_COMMAND:
      if (LOWORD(w) == ID_THEME_LIGHT) { apply_theme_mode(0); return 0; }
      if (LOWORD(w) == ID_THEME_DARK) { apply_theme_mode(1); return 0; }
      if (LOWORD(w) >= CMD_FILE_OPEN) { handle_menu_command(LOWORD(w)); return 0; }
      return 0;
    case WM_FFMPEG_DONE: {
      if (ffmpegJobThread.joinable()) ffmpegJobThread.join();
      ffmpegJobRunning = false;
      bool ok = ffmpegJobResult.ok;
      bool openAfter = ffmpegJobOpen;
      std::wstring message = ffmpegJobResult.message;
      std::wstring output = ffmpegJobResult.output;
      if (ok && openAfter && !output.empty()) start_playlist({output}, 0);
      else show_info(L"VYKRON", message);
      return 0;
    }
    case WM_DROPFILES: {
      // Files dropped from Explorer open at once and become the playlist.
      HDROP d = (HDROP)w;
      std::vector<std::wstring> files;
      UINT count = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
      for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(d, i, nullptr, 0);
        std::wstring path(len, L'\0');
        if (DragQueryFileW(d, i, path.data(), len + 1) == len) files.push_back(path);
      }
      DragFinish(d);
      if (!files.empty()) start_playlist(files, 0);
      return 0;
    }
    case WM_CLOSE:
      if (ffmpegJobRunning.load()) {
        if (!ask(h, L"VYKRON", L"An FFmpeg job is still running. Stop it and exit?", L"Stop and exit"))
          return 0;
        cancel_ffmpeg_job();
      }
      DestroyWindow(h);
      return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// ---------------------------------------------------------------------------
// Settings bridge: apply a registry value to the player and expose actions.
// ---------------------------------------------------------------------------
static void apply_all_settings() {
  for (const auto& d : vyk::defs()) {
    if (d.type == vyk::SType::Object || d.type == vyk::SType::Array) continue;
    apply_setting(d.id);
  }
}

void apply_setting(const std::string& id) {
  auto B = [](const char* k) { return vyk::b(k); };
  auto I = [](const char* k) { return vyk::i(k); };
  auto F = [](const char* k) { return vyk::f(k); };

  if (id == "ui.theme") {
    std::string t = vyk::s("ui.theme");
    apply_theme_mode(t == "Dark" ? 1 : t == "System" ? 2 : t == "Custom" ? 3 : 0);
    sync_settings_host();
    return;
  }
  if (id == "ui.accent" || id == "ui.bg" || id == "ui.text" || id == "ui.button" || id == "ui.control" ||
      id == "ui.timeline") {
    apply_theme_mode(themeMode);
    sync_settings_host();
    return;
  }
  if (id == "ui.scale") {
    uiScale = std::clamp(I("ui.scale"), 50, 200) / 100.0;
    apply_ui_fonts();
    layout();
    draw();
    sync_settings_host();
    return;
  }
  if (id == "ui.fontSize" || id == "ui.smallFontSize") {
    apply_ui_fonts();
    layout();
    sync_settings_host();
    return;
  }
  if (id == "ui.topbarHeight" || id == "ui.bottombarHeight" || id == "ui.timelinePosition") {
    layout();
    draw();
    return;
  }
  if (id == "ui.compact") { compactMode = B("ui.compact"); layout(); draw(); return; }
  if (id.rfind("ui.ambient", 0) == 0) {
    ambientLight = B("ui.ambient");
    ambientCopies = std::max(1, I("ui.ambientCopies"));
    ambientBlur = std::clamp(I("ui.ambientBlur"), 0, 30);
    ambientDarken = std::clamp(I("ui.ambientDarken"), 0, 95);
    ambientExpand = std::clamp(I("ui.ambientExpand"), 10, 150);
    ambientResolution = std::clamp(I("ui.ambientResolution"), 25, 100);
    draw();
    return;
  }
  if (id == "ui.minimal" || id == "ui.hideMenu" || id == "ui.hideVolume" || id == "ui.hideTime" ||
      id == "ui.hideSettings" || id == "ui.hideVisualizer") {
    if (id == "ui.hideVisualizer") audioVisualization = B("audio.visualization") && !B("ui.hideVisualizer");
    layout();
    draw();
    return;
  }
  if (id == "win.alwaysOnTop") {
    alwaysOnTop = B("win.alwaysOnTop");
    if (hwnd) SetWindowPos(hwnd, alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return;
  }
  if (id == "win.startFullscreen") {
    if (gStartupPhase && B("win.startFullscreen") && !fs) toggle_fs();
    return;
  }
  if (id == "play.repeatCurrent" || id == "play.repeatPlaylist") {
    set_repeat(B("play.repeatPlaylist") ? 2 : B("play.repeatCurrent") ? 1 : 0);
    return;
  }
  if (id == "play.shuffle") { shuffleMode = B("play.shuffle"); return; }
  if (id == "seek.step") { seekStep = std::clamp(I("seek.step"), 1, 300); return; }
  if (id == "seek.altStep") { seekAltStep = std::clamp(I("seek.altStep"), 1, 600); return; }
  if (id == "seek.frameStep") { frameStep = std::clamp(I("seek.frameStep"), 1, 120); return; }
  if (id == "speed.min") { speedMin = std::clamp(F("speed.min"), 0.05, 4.0); return; }
  if (id == "speed.max") { speedMax = std::clamp(F("speed.max"), 0.5, 16.0); return; }
  if (id == "speed.step") { speedStep = std::clamp(F("speed.step"), 0.05, 2.0); return; }
  if (id == "video.aspect" || id == "video.aspectCustom") {
    std::string v = vyk::s("video.aspect");
    aspectMode = v == "16:9" ? 1 : v == "16:10" ? 2 : v == "4:3" ? 3 : v == "1:1" ? 4 : v == "Custom" ? 5 : 0;
    if (aspectMode == 5) customAspect = std::clamp(F("video.aspectCustom"), 0.1, 10.0);
    if (lastf) draw();
    return;
  }
  if (id == "video.crop" || id == "video.cropCustom") {
    std::string v = vyk::s("video.crop");
    cropMode = v == "16:9" ? 1 : v == "4:3" ? 2 : v == "Custom" ? 3 : 0;
    if (cropMode == 3) customCrop = std::clamp(F("video.cropCustom"), 0.1, 10.0);
    if (lastf) draw();
    return;
  }
  if (id == "video.scale") {
    zoomMode = vyk::s("video.scale") == "Fill" ? 4 : 0;
    if (lastf) draw();
    return;
  }
  if (id == "video.zoom") {
    zoomFactor = std::clamp(I("video.zoom"), 10, 400) / 100.0;
    if (lastf) draw();
    return;
  }
  if (id == "video.brightness") { brightness = (float)std::clamp(F("video.brightness"), -1.0, 1.0); if (lastf) draw(); return; }
  if (id == "video.contrast") { contrast = (float)std::clamp(F("video.contrast"), 0.0, 2.0); if (lastf) draw(); return; }
  if (id == "video.saturation") { saturation = (float)std::clamp(F("video.saturation"), 0.0, 2.0); if (lastf) draw(); return; }
  if (id == "video.gamma") { gamma = (float)std::clamp(F("video.gamma"), 0.1, 3.0); if (lastf) draw(); return; }
  if (id == "video.sharpen") { videoSharpen = B("video.sharpen"); videoFilterVersion++; return; }
  if (id == "video.denoise") { videoDenoise = B("video.denoise"); videoFilterVersion++; return; }
  if (id == "video.deinterlace") {
    std::string v = vyk::s("video.deinterlace");
    deintMode = v == "On" ? 2 : v == "Auto" ? 1 : 0;
    videoFilterVersion++;
    return;
  }
  if (id == "audio.device") { audioDevice = std::clamp(I("audio.device"), -1, 63); return; }
  if (id == "audio.delay" || id == "audio.syncDelay") {
    audioDelay = std::clamp(F("audio.delay"), -10.0, 10.0) + std::clamp(F("audio.syncDelay"), -10.0, 10.0);
    return;
  }
  if (id == "audio.eq" || id == "audio.eqLow" || id == "audio.eqMid" || id == "audio.eqHigh") {
    bool on = B("audio.eq");
    eqLowDb = on ? (float)std::clamp(F("audio.eqLow"), -20.0, 20.0) : 0.f;
    eqMidDb = on ? (float)std::clamp(F("audio.eqMid"), -20.0, 20.0) : 0.f;
    eqHighDb = on ? (float)std::clamp(F("audio.eqHigh"), -20.0, 20.0) : 0.f;
    eqVersion++;
    return;
  }
  if (id == "audio.normalize") { normalizeVolume = B("audio.normalize"); return; }
  if (id == "audio.channelMode" || id == "audio.downmix") {
    std::string v = vyk::s("audio.channelMode");
    int m = v == "Stereo" ? 1 : v == "Mono" ? 2 : v == "Downmix" ? 3 : 0;
    if (B("audio.downmix") && m == 0) m = 3;
    audioChannelMode = m;
    return;
  }
  if (id == "audio.visualization" || id == "ui.hideVisualizer") {
    audioVisualization = B("audio.visualization") && !B("ui.hideVisualizer");
    layout();
    return;
  }
  if (id == "dec.forceSoftware" || id == "dec.forceHardware" || id == "hw.enabled") {
    bool hwOn = B("hw.enabled");
    decoderBackend = (!hwOn || B("dec.forceSoftware")) ? 1 : B("dec.forceHardware") ? 2 : 0;
    return;
  }
  if (id == "ff.logLevel") {
    std::string v = vyk::s("ff.logLevel");
    int lvl = v == "Quiet" ? AV_LOG_QUIET : v == "Warning" ? AV_LOG_WARNING : v == "Info" ? AV_LOG_INFO :
              v == "Debug" ? AV_LOG_DEBUG : v == "Trace" ? AV_LOG_TRACE : AV_LOG_ERROR;
    av_log_set_level(lvl);
    return;
  }
  if (id == "cache.ramLimit") {
    hardCap = (size_t)std::clamp(I("cache.ramLimit"), 64, 131072) << 20;
    if (cacheCap > hardCap) cacheCap = hardCap;
    return;
  }
  if (id == "cache.queueLimit") {
    cacheCap = (size_t)std::clamp(I("cache.queueLimit"), 8, 8192) << 20;
    return;
  }
  if (id == "cache.preRender") { preRender = B("cache.preRender"); return; }
  if (id == "cache.preRenderFrames") { prefQueueFrames = std::clamp(I("cache.preRenderFrames"), 1, 64); return; }
  if (id == "adv.frameQueue") { prefQueueFrames = std::clamp(I("adv.frameQueue"), 1, 64); return; }
  if (id == "adv.historyBuffer") { prefHistFrames = std::clamp(I("adv.historyBuffer"), 0, 32); return; }
  if (id == "sub.enabled") { subsEnabled = B("sub.enabled"); subtitle_tick(); return; }
  if (id == "sub.delay") { subDelay = std::clamp(F("sub.delay"), -60.0, 60.0); lastSubText.clear(); subtitle_tick(); return; }
  if (id == "sub.font") { subFontFace = vyk::w("sub.font"); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.size") {
    std::string v = vyk::s("sub.size");
    subSizeMode = v == "Small" ? 0 : v == "Large" ? 2 : v == "Custom" ? 3 : 1;
    subStyleVersion++;
    subtitle_tick();
    return;
  }
  if (id == "sub.sizeCustom") { subSizeCustom = std::clamp(F("sub.sizeCustom"), 0.3, 4.0); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.color") { subColor = vyk::color("sub.color"); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.outline") { subOutline = B("sub.outline"); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.background") { subBackground = B("sub.background"); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.shadow") { subShadow = B("sub.shadow"); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.opacity") { subOpacity = std::clamp(I("sub.opacity"), 0, 100); subStyleVersion++; subtitle_tick(); return; }
  if (id == "sub.encoding") {
    std::string v = vyk::s("sub.encoding");
    subEncoding = v == "UTF-8" ? 1 : v == "UTF-16LE" ? 2 : v == "UTF-16BE" ? 3 : v == "CP1251" ? 4 : v == "CP1252" ? 5 : 0;
    if (!subExternalPath.empty()) load_subtitles(-1, subExternalPath);
    return;
  }
  if (id == "sub.position") {
    std::string v = vyk::s("sub.position");
    subPosMode = v == "Top" ? 1 : v == "Custom" ? 2 : 0;
    subStyleVersion++;
    subtitle_tick();
    return;
  }
  if (id == "sub.positionCustom") { subPosCustom = std::clamp((double)I("sub.positionCustom"), 0.0, 95.0); subStyleVersion++; subtitle_tick(); return; }
  if (id == "input.profile") return;  // applied by the settings UI
  // OSD, performance, privacy and advanced rows are read on demand.
}

static std::wstring audio_device_list() {
  std::wstring out;
  UINT n = waveOutGetNumDevs();
  for (UINT i = 0; i < n; ++i) {
    WAVEOUTCAPSW caps{};
    if (waveOutGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
    if (!out.empty()) out += L"|";
    out += caps.szPname;
  }
  return out;
}

static void cycle_audio_track() {
  auto v = media_streams(AVMEDIA_TYPE_AUDIO);
  if (v.empty()) return;
  int cur = -1;
  for (size_t i = 0; i < v.size(); ++i) if (v[i] == wantAudio) cur = (int)i;
  wantAudio = v[(cur + 1) % (int)v.size()];
  reopen_current(true);
  osdShow(L"Audio track " + std::to_wstring((cur + 1) % (int)v.size() + 1));
}

static void cycle_subtitle_track() {
  auto v = media_streams(AVMEDIA_TYPE_SUBTITLE);
  if (v.empty()) return;
  int cur = -1;
  for (size_t i = 0; i < v.size(); ++i) if (v[i] == subStream) cur = (int)i;
  int next = (cur + 1) % (int)v.size();
  load_subtitles(v[next], L"", true);
  osdShow(L"Subtitle track " + std::to_wstring(next + 1));
}

static void run_player_command(const std::string& cmd, const std::string& param) {
  // seek/step keybinds show the fullscreen timeline even though the mouse never moved
  if (fs && (cmd.rfind("seek", 0) == 0 || cmd.rfind("step", 0) == 0)) reveal_fs_bar();
  if (mediaKind == MK_IMAGE) {  // a still has no clock: arrows browse the playlist instead
    if (cmd == "seek_back" || cmd == "seek_back_alt" || cmd == "step_back") { prev_track(); return; }
    if (cmd == "seek_fwd" || cmd == "seek_forward" || cmd == "seek_fwd_alt" || cmd == "step_fwd") {
      next_track(true);
      return;
    }
    if (cmd == "play_pause" || cmd == "stop") return;
  }
  if (cmd == "play_pause") { toggle_pause(); return; }
  if (cmd == "stop") { set_pause(true); seek_to(tstart, 0, true); return; }
  if (cmd == "prev") { prev_track(); return; }
  if (cmd == "next") { next_track(true); return; }
  if (cmd == "seek_back") { seek_to(curT - seekStep); return; }
  if (cmd == "seek_fwd" || cmd == "seek_forward") { seek_to(curT + seekStep); return; }
  if (cmd == "seek_back_alt") { seek_to(curT - seekAltStep); return; }
  if (cmd == "seek_fwd_alt") { seek_to(curT + seekAltStep); return; }
  if (cmd == "step_back") { step(-frameStep); return; }
  if (cmd == "step_fwd") { step(frameStep); return; }
  if (cmd == "vol_up") { set_vol(vol + 5); return; }
  if (cmd == "vol_down") { set_vol(vol - 5); return; }
  if (cmd == "mute") { toggle_mute(); return; }
  if (cmd == "fullscreen") { toggle_fs(); return; }
  if (cmd == "stats") { toggle_stats(); return; }
  if (cmd == "screenshot") { save_frame(false); return; }
  if (cmd == "open") { open_dialog(); return; }
  if (cmd == "ab_a") { handle_menu_command(CMD_AB_SET_A); return; }
  if (cmd == "ab_b") { handle_menu_command(CMD_AB_SET_B); return; }
  if (cmd == "ab_toggle") { handle_menu_command(CMD_AB_TOGGLE); return; }
  if (cmd == "repeat") { choose_repeat((repeatMode + 1) % 3); return; }
  if (cmd == "shuffle") {
    shuffleMode = !shuffleMode;
    vyk::set("play.shuffle", shuffleMode ? "1" : "0");
    osdShow(shuffleMode ? L"Shuffle on" : L"Shuffle off");
    return;
  }
  if (cmd == "speed_up") { set_speed(playSpeed + speedStep); return; }
  if (cmd == "speed_down") { set_speed(playSpeed - speedStep); return; }
  if (cmd == "speed_reset") { set_speed(1.0); return; }
  if (cmd == "subtitles") {
    subsEnabled = !subsEnabled;
    vyk::set("sub.enabled", subsEnabled ? "1" : "0");
    vyk::save();
    subtitle_tick();
    osdShow(subsEnabled ? L"Subtitles on" : L"Subtitles off");
    return;
  }
  if (cmd == "audio_next") { cycle_audio_track(); return; }
  if (cmd == "sub_next") { cycle_subtitle_track(); return; }
  if (cmd == "aspect") {
    aspectMode = (aspectMode + 1) % 6;
    if (aspectMode == 5) customAspect = std::clamp(vyk::f("video.aspectCustom"), 0.1, 10.0);
    save_aspect(aspectMode);
    if (lastf) draw();
    return;
  }
  if (cmd == "playlist") { show_playlist(); return; }
  if (cmd == "settings") { vyk::openSettings(); return; }
  if (cmd == "osd") {
    vyk::set("osd.enabled", vyk::b("osd.enabled") ? "0" : "1");
    vyk::save();
    osdShow(vyk::b("osd.enabled") ? L"OSD on" : L"OSD off");
    return;
  }
  if (cmd == "ambient") {
    vyk::set("ui.ambient", ambientLight ? "0" : "1");
    vyk::saveNow();
    apply_setting("ui.ambient");
    return;
  }
  if (cmd == "quit") { PostMessageW(hwnd, WM_CLOSE, 0, 0); return; }
  if (cmd == "toggle_controls") { showControls = !showControls; layout(); draw(); return; }
  if (cmd == "context_menu") {
    POINT p;
    GetCursorPos(&p);
    popup_top_menu(0, p.x, p.y);
    return;
  }
  if (cmd == "open_settings") { vyk::openSettings(); return; }

  // ---- macro commands ----
  if (cmd == "set_speed") { double v = atof(param.c_str()); if (v > 0) set_speed(v); return; }
  if (cmd == "set_volume" || cmd == "volume") { set_vol((int)std::lround(atof(param.c_str()))); return; }
  if (cmd == "seek_to" || cmd == "seek") { double v = atof(param.c_str()); seek_to(tstart + std::max(0.0, v), 0, true); return; }
  if (cmd == "set_aspect") {
    aspectMode = param == "16:9" ? 1 : param == "16:10" ? 2 : param == "4:3" ? 3 : param == "1:1" ? 4 : 0;
    save_aspect(aspectMode);
    if (lastf) draw();
    return;
  }
  if (cmd == "audio_track") {
    auto v = media_streams(AVMEDIA_TYPE_AUDIO);
    int i = atoi(param.c_str());
    if (i >= 0 && i < (int)v.size()) { wantAudio = v[i]; reopen_current(true); }
    return;
  }
  if (cmd == "sub_track") {
    auto v = media_streams(AVMEDIA_TYPE_SUBTITLE);
    int i = atoi(param.c_str());
    if (i >= 0 && i < (int)v.size()) load_subtitles(v[i], L"", true);
    return;
  }

  // ---- settings window actions ----
  if (cmd == "open_ambient") { show_ambient_settings(); return; }
  if (cmd == "open_color") { show_color_adjustments(); return; }
  if (cmd == "open_eq") { show_equalizer(); return; }
  if (cmd == "open_cache") { show_cache_settings(); return; }
  if (cmd == "open_perf") { show_performance_monitor(); return; }
  if (cmd == "open_playlist") { show_playlist(); return; }
  if (cmd == "media_info") { show_media_information(false); return; }
  if (cmd == "load_subtitle") { handle_menu_command(CMD_SUB_LOAD); return; }
  if (cmd == "clear_cache") { clear_cache(); return; }
  if (cmd == "create_proxy") { create_proxy(); return; }
  if (cmd == "transcode") { transcode_media(); return; }
  if (cmd == "export_report") { export_debug_log(); return; }
  if (cmd == "clear_history") { recent.clear(); save_recent(); return; }
  if (cmd == "clear_disk_cache") {
    // shortcut: disk caching is not implemented yet; never delete a user-chosen folder, only VYKRON's own cache dir.
    std::wstring dir = vyk::defaultDataDir() + L"\\cache";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
    return;
  }
  if (cmd == "scan_library") {
    std::wstring dir = vyk::w("files.libraryDir");
    std::vector<std::wstring> files;
    std::error_code ec;
    if (!dir.empty())
      for (auto it = std::filesystem::recursive_directory_iterator(std::filesystem::path(dir), ec);
           it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        std::wstring ext = it->path().extension().wstring();
        for (auto& c : ext) c = (wchar_t)towlower(c);
        if (ext == L".mp4" || ext == L".mkv" || ext == L".avi" || ext == L".mov" || ext == L".webm" ||
            ext == L".ts" || ext == L".mp3" || ext == L".flac" || ext == L".wav" || ext == L".m4a")
          files.push_back(it->path().wstring());
        if (files.size() >= 500) break;
      }
    if (files.empty()) show_info(L"VYKRON", L"No media found in the library folder.");
    else start_playlist(files, 0);
    return;
  }
  if (cmd == "list_decoders" || cmd == "list_pixfmts" || cmd == "ffmpeg_buildinfo" || cmd == "hw_caps") {
    std::wstring text;
    if (cmd == "list_decoders") {
      void* op = nullptr;
      const AVCodec* c = nullptr;
      int n = 0;
      while ((c = av_codec_iterate(&op)) && n < 400) {
        if (!av_codec_is_decoder(c)) continue;
        text += std::wstring(c->name, c->name + strlen(c->name)) + L"\n";
        ++n;
      }
    } else if (cmd == "list_pixfmts") {
      const AVPixFmtDescriptor* d = nullptr;
      while ((d = av_pix_fmt_desc_next(d))) text += std::wstring(d->name, d->name + strlen(d->name)) + L"\n";
    } else if (cmd == "ffmpeg_buildinfo") {
      text = L"FFmpeg " + std::wstring(av_version_info(), av_version_info() + strlen(av_version_info())) + L"\n\n" +
             std::wstring(avcodec_configuration(), avcodec_configuration() + strlen(avcodec_configuration()));
    } else {
      enum AVHWDeviceType t = AV_HWDEVICE_TYPE_NONE;
      while ((t = av_hwdevice_iterate_types(t)) != AV_HWDEVICE_TYPE_NONE) {
        const char* n = av_hwdevice_get_type_name(t);
        text += from_utf8(n ? n : "") + L"\n";
      }
    }
    show_info(L"VYKRON", text);
    return;
  }
  if (cmd == "add_queue") {
    if (curPath.empty() || curPath.find(L"://") != std::wstring::npos) return;
    std::filesystem::path p(curPath);
    std::filesystem::path out = p.parent_path() / (p.stem().wstring() + L"-converted.mp4");
    wchar_t args[256];
    swprintf(args, 256, L"-c:v libx264 -crf %d -preset %ls -c:a aac -b:a %dk", std::clamp(vyk::i("tc.crf"), 0, 51),
             vyk::w("tc.preset").c_str(), std::clamp(vyk::i("tc.abitrate"), 32, 512));
    vyk::queueAdd(curPath, out.wstring(), args, p.filename().wstring());
    vyk::queueShow();
    return;
  }
}

static vyk::Host make_settings_host() {
  vyk::Host h;
  h.owner = hwnd;
  h.inst = GetModuleHandleW(nullptr);
  h.scale = uiScale;
  h.dark = darkTheme;
  h.bg = C_BG;
  h.panel = C_PANEL;
  h.text = C_TEXT;
  h.muted = C_MUTED;
  h.accent = C_ACCENT;
  if (themeMode == 3) {
    h.button = vyk::color("ui.button");
    h.control = vyk::color("ui.control");
    h.timeline = vyk::color("ui.timeline");
  } else {
    // Settings inherit the player's actual navy surfaces instead of Windows-like neutral grays.
    h.button = darkTheme ? blend_color(C_PANEL, C_BG, 0.14) : RGB(0xEF, 0xF1, 0xF4);
    h.control = darkTheme ? blend_color(C_PANEL, C_BG, 0.20) : RGB(0xFF, 0xFF, 0xFF);
    h.timeline = C_CYAN;
  }
  h.font = uiFont;
  h.fontSmall = uiFontSmall;
  h.apply = [](const std::string& id) { apply_setting(id); };
  h.applyAll = [] { apply_all_settings(); };
  h.command = [](const std::string& cmd, const std::string& param) { run_player_command(cmd, param); };
  h.playing = [] { return fmt && !paused; };
  h.position = [] { return curT - tstart; };
  h.duration = [] { return dur; };
  h.videoWidth = [] { return lastf ? lastf->width : vc ? vc->width : 0; };
  h.videoHeight = [] { return lastf ? lastf->height : vc ? vc->height : 0; };
  h.codec = [] {
    if (!vc) return std::string();
    const char* n = avcodec_get_name(vc->codec_id);
    return std::string(n ? n : "");
  };
  h.hasAudio = [] { return ai >= 0; };
  h.hasSubtitles = [] { return subStream >= 0 || !subCues.empty(); };
  h.toast = [](const std::wstring& text) { osdShow(text); };
  h.refresh = [] {
    apply_ui_fonts();
    layout();
    draw();
  };
  h.windowIcon = [](HWND w) { apply_app_icon(w); };
  h.audioDevices = [] { return audio_device_list(); };
  h.gpuAdapters = [] { return std::wstring(); };
  h.showText = [](HWND owner, const std::wstring& t, const std::wstring& b) { show_info(t, b, owner); };
  h.confirm = [](HWND owner, const std::wstring& t, const std::wstring& b, const std::wstring& yes) {
    return ask(owner, t, b, yes);
  };
  h.prompt = [](HWND owner, const std::wstring& t, const std::wstring& l, std::wstring& v) {
    return prompt_text(t.c_str(), l.c_str(), v, owner);
  };
  return h;
}

void sync_settings_host() {
  vyk::setHost(make_settings_host());
  vyk::settingsThemeChanged();
}

// One step of playback. It runs from the message loop and from a timer, so the picture keeps moving while a
// blocking modal loop (open menu, window drag) owns the thread.
static void playback_tick() {
  if (reqDirty && now() - lastApply >= kSeekGap) apply_seek();  // trailing edge of a burst of seeks
  ui_tick();
  stats_tick();

  VF v{};
  bool restart = false;
  bool advance = false;
  {
    std::lock_guard<std::mutex> l(mtx);
    // never show frames while a seek is pending: they belong to the old position
    if (!seekReq && !reqDirty && !vq.empty()) {
      if (paused) {
        if (pendingShow > 0) { v = vq.front(); vq.pop_front(); pendingShow--; }  // frame step / frame after a seek
      } else {
        if (ai < 0 && wall0 < 0) wall0 = now() - vq.front().t;
        if (!shownSince) {  // first frame after open/seek: show at once, audio is lined up to it
          v = vq.front(); vq.pop_front();
        } else {
          double c = clock_s();
          while (vq.size() > 1 && vq[1].t <= c) {
            av_frame_free(&vq.front().f);
            vq.pop_front();
            dropped++; dropQueueLate++;
          }  // decoded frames that are already late
          if (vq.front().t <= c) { v = vq.front(); vq.pop_front(); }
        }
      }
    }
    // everything decoded, shown and played: loop or stop
    if (fmt && !paused && !seekReq && !reqDirty && eof && (vi < 0 || vdone) && vq.empty() && aring.empty() &&
        mediaKind != MK_IMAGE) {
      if (repeatMode == 1) restart = true;
      else if (repeatMode == 2 && !playlist.empty()) {
        if (playlist.size() > 1) advance = true;
        else restart = true;
      }
      else finished = true;
    }
  }
  if (restart) seek_to(tstart, 0, true);
  else if (advance) next_track(false);
  if (v.f) {
    cv.notify_all();
    show(v.f, v.t);
    shownSince = true;
    double tn = now();
    if (wantFirst) { firstMs = (tn - tOpen) * 1000; wantFirst = false; }
    if (wantSeek) { seekMs = (tn - tReq) * 1000; wantSeek = false; }
  }
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
  timeBeginPeriod(1);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  INITCOMMONCONTROLSEX icc{sizeof icc, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);
  {
    Gdiplus::GdiplusStartupInput gsi;
    if (Gdiplus::GdiplusStartup(&gdiToken, &gsi, nullptr) != Gdiplus::Ok) gdiToken = 0;
  }
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  vyk::init(hi);
  vyk::load();
  load_theme();
  load_recent();
  {
    std::string t = vyk::s("ui.theme");
    themeMode = t == "Dark" ? 1 : t == "System" ? 2 : t == "Custom" ? 3 : 0;
    uiScale = std::clamp(vyk::i("ui.scale"), 50, 200) / 100.0;
    compactMode = vyk::b("ui.compact");
    alwaysOnTop = vyk::b("win.alwaysOnTop");
  }
  apply_theme(themeMode == 3 ? false : (themeMode == 2 ? system_dark_mode() : themeMode == 1), false);
  uiFont = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  uiFontSmall = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  WNDCLASSW wc{};
  wc.hInstance = hi; wc.hCursor = LoadCursor(0, IDC_ARROW);
  wc.hIcon = app_icon(false);
  wc.lpfnWndProc = proc; wc.hbrBackground = nullptr; wc.lpszClassName = L"VYKRON";
  RegisterClassW(&wc);
  wc.lpfnWndProc = vproc; wc.hbrBackground = nullptr; wc.style = CS_DBLCLKS; wc.lpszClassName = L"VykVideo";
  RegisterClassW(&wc);
  wc.lpfnWndProc = kproc; wc.style = CS_DBLCLKS; wc.lpszClassName = L"VykVulkan";
  RegisterClassW(&wc);
  wc.lpfnWndProc = menubarproc; wc.style = CS_DBLCLKS; wc.lpszClassName = L"VykMenuBar";
  RegisterClassW(&wc);
  wc.lpfnWndProc = barproc; wc.lpszClassName = L"VykControlBar";
  RegisterClassW(&wc);
  wc.lpfnWndProc = capsuleproc; wc.lpszClassName = L"VykCapsule";
  RegisterClassW(&wc);
  wc.lpfnWndProc = pproc; wc.lpszClassName = L"VykPreview";
  RegisterClassW(&wc);
  wc.lpfnWndProc = ambientprefproc; wc.lpszClassName = L"VykAmbientSettings";
  RegisterClassW(&wc);
  wc.lpfnWndProc = subproc; wc.lpszClassName = L"VykSubtitle";
  RegisterClassW(&wc);
  wc.lpfnWndProc = osdproc; wc.lpszClassName = L"VykOsd";
  RegisterClassW(&wc);
  wc.lpfnWndProc = promptproc; wc.lpszClassName = L"VykPrompt";
  RegisterClassW(&wc);
  wc.lpfnWndProc = colorproc; wc.lpszClassName = L"VykColor";
  RegisterClassW(&wc);
  wc.lpfnWndProc = eqproc; wc.lpszClassName = L"VykEq";
  RegisterClassW(&wc);
  wc.lpfnWndProc = cacheproc; wc.lpszClassName = L"VykCache";
  RegisterClassW(&wc);
  wc.lpfnWndProc = perfproc; wc.lpszClassName = L"VykPerf";
  RegisterClassW(&wc);
  wc.lpfnWndProc = playlistproc; wc.lpszClassName = L"VykPlaylist";
  RegisterClassW(&wc);
  wc.lpfnWndProc = infoproc; wc.lpszClassName = L"VykInfo";
  RegisterClassW(&wc);
  wc.lpfnWndProc = photoproc; wc.lpszClassName = L"VykPhotoEditor";
  RegisterClassW(&wc);
  wc.lpfnWndProc = monitorproc; wc.lpszClassName = L"VykAudioMonitor";
  RegisterClassW(&wc);
  wc.lpfnWndProc = aeditproc; wc.lpszClassName = L"VykAudioEditor";
  RegisterClassW(&wc);
  wc.lpfnWndProc = vedproc; wc.lpszClassName = L"VykVideoEditor";
  RegisterClassW(&wc);

  // The window has no native caption: the menu bar is the title bar.
  hwnd = CreateWindowW(L"VYKRON", L"VYKRON", WS_OVERLAPPEDWINDOW & ~WS_CAPTION, CW_USEDEFAULT, CW_USEDEFAULT, 1296,
                       820, 0, 0, hi, 0);
  // CreateWindow puts WS_CAPTION back, so the style is forced afterwards.
  SetWindowLongPtrW(hwnd, GWL_STYLE, (WS_OVERLAPPEDWINDOW & ~WS_CAPTION) | WS_CLIPSIBLINGS);
  SetWindowPos(hwnd, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  apply_titlebar_theme();
  apply_app_icon(hwnd);  // class registration only covers ICON_BIG; the taskbar/Alt-Tab icon needs both
  ShowWindow(hwnd, SW_SHOW);
  SetTimer(hwnd, kPlayTimer, 10, nullptr);
  DragAcceptFiles(hwnd, TRUE);  // a drop over any child window is routed up to this one
  hvideo = CreateWindowW(L"VykVideo", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, hwnd, 0, hi, 0);
  hvk = CreateWindowW(L"VykVulkan", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, hwnd, 0, hi, 0);  // shown only for Vulkan frames
  hprev = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"VykPreview", L"", WS_POPUP,
                          0, 0, 10, 10, hwnd, 0, hi, 0);
  hSubOverlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                                L"VykSubtitle", L"", WS_POPUP, 0, 0, 10, 10, hwnd, nullptr, hi, nullptr);
  hOsd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                         L"VykOsd", L"", WS_POPUP, 0, 0, 10, 10, hwnd, nullptr, hi, nullptr);
  hMenuBar = CreateWindowExW(0, L"VykMenuBar", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10,
                             hwnd, nullptr, hi, nullptr);
  hBar = CreateWindowExW(0, L"VykControlBar", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, hwnd, nullptr, hi,
                         nullptr);
  hCapsule = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"VykCapsule",
                             L"", WS_POPUP, 0, 0, 10, 10, hwnd, nullptr, hi, nullptr);
  vyk::setHost(make_settings_host());
  vyk::applyStartup();
  gStartupPhase = false;
  layout();
  init_d3d();  // D3D11 must exist before the first video decoder opens: FFmpeg decodes on this very device
  init_hw();
  apply_vol();
  tst = std::thread(stats_loop);

  int argc;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc > 1) {  // every path on the command line becomes the playlist
    std::vector<std::wstring> files;
    for (int i = 1; i < argc; ++i) files.emplace_back(argv[i]);
    start_playlist(files, 0);
  }
  else open_dialog();  // cancelled -> empty window, Ctrl+O opens a file

  for (bool run = true; run;) {
    MSG m;
    while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) {
      if (m.message == WM_QUIT) { run = false; break; }
      if ((m.message == WM_MOUSEMOVE || m.message == WM_LBUTTONDOWN) && fs)
        reveal_fs_ui(m.message == WM_LBUTTONDOWN);
      // keys and wheel are handled here so focused child controls can't swallow them; a dialog with
      // its own keys (photo editor) keeps them.
      if ((m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) && !vyk::settingsOpen() &&
          !(hPhoto && (m.hwnd == hPhoto || IsChild(hPhoto, m.hwnd))) &&
          !(hAudioEditor && (m.hwnd == hAudioEditor || IsChild(hAudioEditor, m.hwnd))) &&
          !(hVideoEditor && (m.hwnd == hVideoEditor || IsChild(hVideoEditor, m.hwnd)))) {
        if (on_key(m.wParam, m.lParam)) continue;
      } else if ((m.message == WM_SYSKEYUP && m.wParam == VK_MENU) || m.message == WM_SYSCHAR) {
        continue;  // a bare Alt tap would open the system menu and block this loop
      } else if (m.message == WM_MOUSEWHEEL && (m.hwnd == hwnd || IsChild(hwnd, m.hwnd))) {
        // Only our own windows: a wheel over the settings window or a dialog belongs to that window.
        POINT p{GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
        RECT r; GetWindowRect(hvideo, &r);
        if (PtInRect(&r, p)) { on_wheel(GET_WHEEL_DELTA_WPARAM(m.wParam), GET_KEYSTATE_WPARAM(m.wParam)); continue; }
      }
      TranslateMessage(&m); DispatchMessageW(&m);
    }
    if (!run) break;
    playback_tick();
    Sleep(fmt ? 1 : 15);
  }

  statQuit = true;
  if (tst.joinable()) tst.join();
  vyk::queueShutdown();
  vyk::closeSettings();
  vyk::save();
  cancel_ffmpeg_job();
  close_media();
  if (ffmpegJobThread.joinable()) ffmpegJobThread.join();
  if (hOsd) DestroyWindow(hOsd);
  if (hSubOverlay) DestroyWindow(hSubOverlay);
  if (hCapsule) DestroyWindow(hCapsule);
  vk_shutdown();
  DeleteObject(uiFont); DeleteObject(uiFontSmall);
  DeleteObject(brBg); DeleteObject(brPanel);
  delete gChromeFonts;
  gChromeFonts = nullptr;
  if (gdiToken) { Gdiplus::GdiplusShutdown(gdiToken); gdiToken = 0; }
  CoUninitialize();
  timeEndPeriod(1);
  return 0;
}
