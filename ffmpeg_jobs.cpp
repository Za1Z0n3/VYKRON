#include "app.h"
static std::atomic<bool> ffmpegJobCancel{false};
static std::mutex ffmpegProcMtx;
static HANDLE ffmpegJobProc = nullptr;

// ---- ffmpeg helper jobs (proxy / transcode) ----
static std::wstring ffmpeg_exe_path() {  // deterministic: only the copy shipped next to vykron.exe
  wchar_t exe[32768]{};
  GetModuleFileNameW(nullptr, exe, 32768);
  std::filesystem::path p(exe);
  p.replace_filename(L"ffmpeg.exe");
  return p.wstring();
}

static bool is_windows_exe(const std::wstring& path) {  // reject damaged files before CreateProcess shows a system dialog
  std::ifstream f(std::filesystem::path(path), std::ios::binary);
  unsigned char h[64]{};
  if (!f.read(reinterpret_cast<char*>(h), sizeof h) || h[0] != 'M' || h[1] != 'Z') return false;
  uint32_t off = (uint32_t)h[60] | ((uint32_t)h[61] << 8) | ((uint32_t)h[62] << 16) | ((uint32_t)h[63] << 24);
  char sig[4]{};
  f.seekg(off);
  return f.read(sig, 4) && std::memcmp(sig, "PE\0\0", 4) == 0;
}

std::wstring quote_arg(const std::wstring& s) {
  std::wstring q = L"\"";
  for (wchar_t c : s) {
    if (c == L'"') q += L"\\\"";
    else q += c;
  }
  q += L"\"";
  return q;
}

static std::wstring temp_file_path() {
  wchar_t dir[MAX_PATH]{};
  if (!GetTempPathW(MAX_PATH, dir)) return {};
  wchar_t file[MAX_PATH]{};
  if (!GetTempFileNameW(dir, L"vyk", 0, file)) return {};
  return file;
}

static std::wstring read_file_tail(const std::wstring& path) {  // FFmpeg's stderr, last 2 KB
  std::ifstream f(std::filesystem::path(path), std::ios::binary);
  if (!f) return {};
  f.seekg(0, std::ios::end);
  std::streamoff n = f.tellg();
  if (n <= 0) return {};
  f.seekg(std::max<std::streamoff>(0, n - 2048));
  std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  std::wstring w = from_utf8(text);
  while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r')) w.pop_back();
  return w;
}

void cancel_ffmpeg_job() {
  std::lock_guard<std::mutex> l(ffmpegProcMtx);
  ffmpegJobCancel = true;
  if (ffmpegJobProc) TerminateProcess(ffmpegJobProc, 1);
}

void start_ffmpeg_job(const std::wstring& title, const std::wstring& args, const std::wstring& output, bool openAfter) {
  if (ffmpegJobRunning.load()) {
    show_info(L"VYKRON", L"An FFmpeg job is already running.");
    return;
  }
  if (ffmpegJobThread.joinable()) ffmpegJobThread.join();
  std::wstring exe = ffmpeg_exe_path();
  std::error_code ec;
  if (!std::filesystem::is_regular_file(exe, ec)) {
    show_info(title, L"FFmpeg was not found.\n\nVYKRON needs ffmpeg.exe in the same folder as vykron.exe. "
                     L"Reinstall the portable package or copy ffmpeg.exe there.");
    return;
  }
  if (!is_windows_exe(exe)) {
    show_info(title, L"ffmpeg.exe is damaged or is not a valid Windows program.\n\n"
                     L"Replace it with a working FFmpeg build.");
    return;
  }
  ffmpegJobRunning = true;
  ffmpegJobCancel = false;
  ffmpegJobOpen = openAfter;
  ffmpegJobResult = FfmpegJobResult{};
  std::wstring cmd = quote_arg(exe) + L" " + args;
  ffmpegJobThread = std::thread([cmd, title, output] {
    std::wstring errPath = temp_file_path();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE errFile = INVALID_HANDLE_VALUE;
    if (!errPath.empty())
      errFile = CreateFileW(errPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    if (errFile != INVALID_HANDLE_VALUE) {
      si.dwFlags |= STARTF_USESTDHANDLES;
      si.hStdInput = nul;
      si.hStdOutput = errFile;  // redirected so FFmpeg's diagnostics can be shown on failure
      si.hStdError = errFile;
    }
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmd;
    BOOL started = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr,
                                  errFile != INVALID_HANDLE_VALUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (errFile != INVALID_HANDLE_VALUE) CloseHandle(errFile);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    ffmpegJobResult.output = output;
    if (!started) {
      ffmpegJobResult.message = title + L" could not start FFmpeg.\n\nThe program could not be launched. "
                                        L"Check that ffmpeg.exe is not damaged and can run on this PC.";
    } else {
      CloseHandle(pi.hThread);
      {
        std::lock_guard<std::mutex> l(ffmpegProcMtx);
        ffmpegJobProc = pi.hProcess;
      }
      bool canceled = false;
      for (;;) {
        DWORD wait = WaitForSingleObject(pi.hProcess, 100);
        if (wait == WAIT_OBJECT_0) break;
        if (wait == WAIT_FAILED) break;
        if (ffmpegJobCancel.load()) {  // closing the window must never wait for a long transcode
          TerminateProcess(pi.hProcess, 1);
          WaitForSingleObject(pi.hProcess, INFINITE);
          canceled = true;
          break;
        }
      }
      DWORD code = 1;
      GetExitCodeProcess(pi.hProcess, &code);
      {
        std::lock_guard<std::mutex> l(ffmpegProcMtx);
        ffmpegJobProc = nullptr;
        CloseHandle(pi.hProcess);
      }
      ffmpegJobResult.ok = !canceled && code == 0;
      if (canceled)
        ffmpegJobResult.message = title + L" was canceled.";
      else if (ffmpegJobResult.ok)
        ffmpegJobResult.message = title + L" completed successfully:\n\n" + output;
      else {
        ffmpegJobResult.message = title + L" failed (FFmpeg exit code " + std::to_wstring(code) + L"):\n\n" + output;
        std::wstring tail = read_file_tail(errPath);
        if (!tail.empty()) ffmpegJobResult.message += L"\n\nFFmpeg said:\n" + tail;
      }
      if (!ffmpegJobResult.ok && !output.empty()) DeleteFileW(output.c_str());  // no broken half-file left behind
    }
    if (!errPath.empty()) DeleteFileW(errPath.c_str());
    if (!PostMessageW(hwnd, WM_FFMPEG_DONE, 0, 0)) ffmpegJobRunning = false;  // window is already gone
  });
}

void create_proxy() {
  if (curPath.empty()) { show_info(L"Create Proxy", L"No media is loaded."); return; }
  if (curPath.find(L"://") != std::wstring::npos) {
    show_info(L"Create Proxy", L"Proxy files can only be created for local media.");
    return;
  }
  std::filesystem::path p(curPath);
  std::wstring out = (p.parent_path() / (p.stem().wstring() + L".proxy.mp4")).wstring();
  std::error_code ec;
  if (std::filesystem::exists(out, ec) &&
      !ask(hwnd, L"Create Proxy", L"A proxy file already exists:\n\n" + out + L"\n\nOverwrite it?", L"Overwrite"))
    return;
  std::wstring args = L"-y -hide_banner -loglevel error -i " + quote_arg(curPath) +
                      L" -vf scale=-2:720 -c:v libx264 -preset veryfast -crf 23 -c:a aac -b:a 160k -movflags +faststart " +
                      quote_arg(out);
  start_ffmpeg_job(L"Create Proxy", args, out, true);
}

void transcode_media() {
  if (curPath.empty()) { show_info(L"Transcode", L"No media is loaded."); return; }
  if (curPath.find(L"://") != std::wstring::npos) {
    show_info(L"Transcode", L"Transcoding is only available for local media.");
    return;
  }
  std::filesystem::path p(curPath);
  std::wstring def = (p.parent_path() / (p.stem().wstring() + L".transcoded.mp4")).wstring();
  wchar_t file[32768];
  wcsncpy_s(file, def.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hwnd; o.lpstrFile = file; o.nMaxFile = 32768;
  o.lpstrFilter = L"MP4 video\0*.mp4\0Matroska video\0*.mkv\0All files\0*.*\0";
  o.lpstrDefExt = L"mp4";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
  if (!GetSaveFileNameW(&o)) return;
  std::wstring out = file;
  std::wstring args = L"-y -hide_banner -loglevel error -i " + quote_arg(curPath) +
                      L" -c:v libx264 -preset medium -crf 20 -c:a aac -b:a 192k -movflags +faststart " + quote_arg(out);
  start_ffmpeg_job(L"Transcode", args, out, true);
}

void clear_cache() {
  {
    std::lock_guard<std::mutex> l(tmtx);
    thumbs.clear();
    thumbN = thumbH = 0;
  }
  free_vf(hist);
  free_vf(fut);
  if (hprev) ShowWindow(hprev, SW_HIDE);
  show_info(L"Clear Cache", L"Thumbnail, history and look-ahead caches were cleared.");
}

void export_debug_log() {
  bool mask = vyk::b("privacy.maskPaths");
  auto path = [&](const std::wstring& p) { return mask ? display_name(p) : p; };
  std::wstring s = L"VYKRON debug log\r\n";
  SYSTEMTIME st; GetLocalTime(&st);
  wchar_t b[512];
  swprintf(b, 512, L"Generated: %04d-%02d-%02d %02d:%02d:%02d\r\n\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  s += b;
  s += L"=== SYSTEM ===\r\n";
  s += L"VYKRON " + from_utf8(VYKRON_VERSION) + L" (built " + from_utf8(__DATE__) + L" " + from_utf8(__TIME__) + L")\r\n";
  OSVERSIONINFOW os{sizeof os};
  if (GetVersionExW(&os))
    s += L"Windows " + std::to_wstring(os.dwMajorVersion) + L"." + std::to_wstring(os.dwMinorVersion) +
         L" build " + std::to_wstring(os.dwBuildNumber) + L"\r\n";
  s += L"FFmpeg " + from_utf8(av_version_info()) + L"\r\n";
  if (const char* cfg = avcodec_configuration()) s += L"FFmpeg configuration: " + from_utf8(cfg) + L"\r\n";
  if (dev) {
    ComPtr<IDXGIDevice> dxd;
    ComPtr<IDXGIAdapter> ad;
    if (SUCCEEDED(dev.As(&dxd)) && SUCCEEDED(dxd->GetAdapter(&ad))) {
      DXGI_ADAPTER_DESC d{};
      if (SUCCEEDED(ad->GetDesc(&d))) s += L"GPU: " + std::wstring(d.Description) + L"\r\n";
    }
  }
  swprintf(b, 512, L"Backend: %d (0 auto, 1 software, 2 hardware) | D3D11 device: %s | Vulkan renderer: %s | Vulkan decode: %s\r\n",
           decoderBackend, hwdev ? L"yes" : L"no", vkRender ? L"yes" : L"no", vkActive ? L"yes" : L"no");
  s += b;
  if (const wchar_t* why = vkWhy.load(); why && *why) s += L"Vulkan note: " + std::wstring(why) + L"\r\n";
  s += L"\r\n=== MEDIA ===\r\n";
  std::wstring info = build_media_info(false);
  if (mask && !curPath.empty()) info = replace_all(info, curPath, display_name(curPath));
  s += info + L"\r\n\r\n";
  swprintf(b, 128, L"=== PLAYBACK ===\r\nSpeed: %.2fx\r\nVolume: %d%%\r\nMuted: %s\r\nAudio delay: %+.2f s\r\n",
           playSpeed, vol, muted ? L"yes" : L"no", audioDelay);
  s += b;
  swprintf(b, 128, L"Repeat: %d\r\nShuffle: %s\r\nA-B: %.2f -> %.2f (%s)\r\nDecoder backend: %d\r\nAudio device: %d\r\n",
           repeatMode, shuffleMode ? L"on" : L"off", abA, abB, abLoopActive ? L"active" : L"inactive", decoderBackend, audioDevice);
  s += b;
  swprintf(b, 128, L"Cache: %zu MB / hard %zu MB\r\nQueue: %d frames\r\nHistory: %d frames\r\nPre-render: %s\r\n",
           cacheCap >> 20, hardCap >> 20, prefQueueFrames, prefHistFrames, preRender ? L"on" : L"off");
  s += b;
  swprintf(b, 128, L"Aspect: %d\r\nCrop: %d\r\nZoom: %d%%%s\r\nDeinterlace: %d\r\nSharpen: %s\r\nDenoise: %s\r\n",
           aspectMode, cropMode, (int)std::lround(zoomFactor * 100.0), zoomMode == 4 ? L" (fill)" : L"",
           deintMode.load(), videoSharpen ? L"on" : L"off", videoDenoise ? L"on" : L"off");
  s += b;
  swprintf(b, 128, L"Brightness: %.2f\r\nContrast: %.2f\r\nSaturation: %.2f\r\nGamma: %.2f\r\n",
           brightness, contrast, saturation, gamma);
  s += b;
  swprintf(b, 128, L"EQ: %.1f / %.1f / %.1f dB\r\nNormalize: %s\r\nChannels: %d\r\nVisualization: %s\r\n",
           eqLowDb.load(), eqMidDb.load(), eqHighDb.load(), normalizeVolume.load() ? L"on" : L"off",
           audioChannelMode.load(), audioVisualization ? L"on" : L"off");
  s += b;
  swprintf(b, 128, L"Subtitle stream: %d\r\nSubtitle cues: %zu\r\nSubtitle delay: %+.2f s\r\n",
           subStream, subCues.size(), subDelay);
  s += b;
  s += L"Subtitle file: " + (subExternalPath.empty() ? std::wstring(L"(none)") : path(subExternalPath)) + L"\r\n";
  swprintf(b, 128, L"Theme: %d\r\nUI scale: %d%%\r\nCPU: %.1f%%\r\nGPU decode: %.1f%%\r\n3D: %.1f%%\r\nDropped: %d\r\n",
           themeMode, (int)std::lround(uiScale * 100), (double)sCpu.load(), (double)sDec.load(), (double)s3d.load(), dropped.load());
  s += b;
  s += L"\r\n=== PLAYLIST ===\r\n";
  for (size_t i = 0; i < playlist.size(); ++i)
    s += std::to_wstring(i + 1) + L". " + path(playlist[i]) + (i == (size_t)playlistIndex ? L"  [current]\r\n" : L"\r\n");
  s += L"\r\n=== RECENT ===\r\n";
  for (const auto& r : recent) s += path(r) + L"\r\n";
  std::wstring def = std::wstring(_wgetenv(L"USERPROFILE") ? _wgetenv(L"USERPROFILE") : L".") + L"\\Desktop\\VYKRON-log.txt";
  wchar_t file[32768];
  wcsncpy_s(file, def.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hwnd; o.lpstrFile = file; o.nMaxFile = 32768;
  o.lpstrFilter = L"Text log\0*.txt\0All files\0*.*\0";
  o.lpstrDefExt = L"txt";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
  if (!GetSaveFileNameW(&o)) return;
  std::string u8 = to_utf8(s);
  FILE* fp = _wfopen(file, L"wb");
  bool ok = fp != nullptr;
  if (fp) {
    fwrite("\xEF\xBB\xBF", 1, 3, fp);
    fwrite(u8.data(), 1, u8.size(), fp);
    fclose(fp);
  }
  show_info(L"Export Log", ok ? L"Debug log exported." : L"Could not write the debug log.");
}
