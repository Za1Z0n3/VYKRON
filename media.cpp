#include "app.h"
static constexpr int kRecentMax = 20;
static std::wstring curName;
// Still images are opened through FFmpeg's image2/pipe demuxers. Animated GIFs stay on the video
// path (their demuxer reports a duration), so they are deliberately not in this list.
static bool is_image_ext(const std::wstring& path) {
  size_t q = path.find_first_of(L"?#");
  std::wstring p = q == std::wstring::npos ? path : path.substr(0, q);
  size_t dot = p.rfind(L'.');
  if (dot == std::wstring::npos) return false;
  std::wstring e = p.substr(dot);
  for (auto& c : e) c = (wchar_t)std::towlower(c);
  static const wchar_t* exts[] = {L".jpg",  L".jpeg", L".png",  L".webp", L".bmp", L".tif", L".tiff",
                                  L".avif", L".heic", L".heif", L".jxl",  L".ico", L".tga", L".dds"};
  for (auto x : exts) if (e == x) return true;
  return false;
}
static bool is_image_format(const AVFormatContext* f) {
  const char* n = f && f->iformat ? f->iformat->name : nullptr;
  if (!n) return false;
  std::string s = n;
  return s == "image2" || (s.size() > 5 && s.compare(s.size() - 5, 5, "_pipe") == 0);
}

// ================= open / close =================
void close_media() {
  if (hAudioEditor) DestroyWindow(hAudioEditor);  // its preview refers to the media being closed
  if (hVideoEditor) DestroyWindow(hVideoEditor);
  thumbQuit = true;
  { std::lock_guard<std::mutex> l(mtx); quit = true; }
  cv.notify_all();
  if (tdm.joinable()) tdm.join();
  if (tdv.joinable()) tdv.join();
  if (tat.joinable()) tat.join();
  if (tth.joinable()) tth.join();
  destroy_video_filters();
  thumbQuit = false;
  { std::lock_guard<std::mutex> l(tmtx); thumbs.clear(); thumbN = thumbH = 0; }
  hide_subtitle_overlay();
  subCues.clear(); lastSubText.clear();
  if (hprev) ShowWindow(hprev, SW_HIDE);
  if (wo) { waveOutClose(wo); wo = nullptr; }
  free_vf(vq); free_vf(hist); free_vf(fut);
  for (auto& v : vpq) if (v.p) av_packet_free(&v.p);
  vpq.clear(); vpbytes = 0;
  aring.clear();
  av_frame_free(&lastf);
  avcodec_free_context(&vc); avcodec_free_context(&ac);
  avformat_close_input(&fmt);
  swr_free(&swr);
  sws_freeContext(sws); sws = nullptr;
  srv.Reset(); tex.Reset(); tw = th = 0;
  for (int i = 0; i < 3; i++) { ptex[i].Reset(); psrv[i].Reset(); }
  pkw = pkh = 0; pkf = -1;
  qmax = std::clamp<size_t>(prefQueueFrames, 1, 64); hmax = std::clamp(prefHistFrames, 0, 16); vintra = false; vkActive = false; vkWhy = L"";
  vi = ai = -1;
  mediaKind = MK_NONE;
  imageZoom = 1; imagePanX = imagePanY = 0; imgDragging = false; scrubResume = false;
  barStaticDirty = true;
  abset = eof = vdone = aflush = seekReq = vfirstSet = false;
  dropBefore = -1e9; gser = vser = pendingShow = 0; wall0 = -1;
  curT = lastfT = tstart = dur = 0; fd = 1 / 30.; dar = 1; finished = false;
  reqDirty = shownSince = wantFirst = wantSeek = false; lastApply = 0;
  firstMs = seekMs = -1; seekIoMs = -1;
  dropped = 0; dropDecodeLate = 0; dropQueueLate = 0;
  paused = false; quit = false;
  if (hwnd) SetWindowTextW(hwnd, L"VYKRON");
  if (hvk) select_surface(false);
  draw();
}

std::string to_utf8(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

std::wstring from_utf8(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
  return w;
}

// Menu/macro choices write the matching settings so they survive a restart.
void save_aspect(int mode) {
  static const char* names[] = {"Auto", "16:9", "16:10", "4:3", "1:1", "Custom"};
  aspectMode = std::clamp(mode, 0, 5);
  vyk::set("video.aspect", names[aspectMode]);
  if (aspectMode == 5) {
    wchar_t b[32];
    swprintf(b, 32, L"%.4f", customAspect);
    vyk::set("video.aspectCustom", to_utf8(b));
  }
}

void save_crop(int mode) {
  static const char* names[] = {"None", "16:9", "4:3", "Custom"};
  cropMode = std::clamp(mode, 0, 3);
  vyk::set("video.crop", names[cropMode]);
  if (cropMode == 3) {
    wchar_t b[32];
    swprintf(b, 32, L"%.4f", customCrop);
    vyk::set("video.cropCustom", to_utf8(b));
  }
}

std::wstring display_name(const std::wstring& path) {
  size_t slash = path.find_last_of(L"\\/");
  std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
  size_t query = name.find_first_of(L"?#");
  if (query != std::wstring::npos) name.erase(query);
  if (name.empty()) name = path;
  return name;
}

bool open_media(const wchar_t* wp) {
  close_media();
  auto fail = [&](const char* m) {
    vyk::runTrigger("error");
    MessageBoxA(hwnd, m, "VYKRON", MB_ICONERROR);
    curPath.clear();
    close_media();
    return false;
  };
  std::string u8 = to_utf8(wp);
  tOpen = now();
  curPath = wp;
  if (avformat_open_input(&fmt, u8.c_str(), 0, 0) < 0) return fail("Cannot open file");
  if (avformat_find_stream_info(fmt, 0) < 0) return fail("Cannot read file info");
  int bestV = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, 0, 0);
  int bestA = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, 0, 0);
  int coverStream = -1;
  for (unsigned i = 0; i < fmt->nb_streams; ++i) {
    AVStream* s = fmt->streams[i];
    if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && (s->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
        s->attached_pic.size > 0) {
      if (coverStream < 0) coverStream = (int)i;
      if (bestV == (int)i) bestV = -1;  // a cover is not a playable video track
    }
  }
  if (bestV < 0)  // best_stream may have returned the cover: take any real video stream instead
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
      AVStream* s = fmt->streams[i];
      if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(s->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        bestV = (int)i;
        break;
      }
    }
  auto valid_track = [&](int idx, AVMediaType type) {
    return idx >= 0 && idx < (int)fmt->nb_streams && fmt->streams[idx]->codecpar->codec_type == type &&
           !(fmt->streams[idx]->disposition & AV_DISPOSITION_ATTACHED_PIC);
  };
  vi = valid_track(wantVideo, AVMEDIA_TYPE_VIDEO) ? wantVideo : bestV;
  ai = valid_track(wantAudio, AVMEDIA_TYPE_AUDIO) ? wantAudio : bestA;
  if (vi >= 0) {  // requested/best track first, then any other decodable video track
    vtb = fmt->streams[vi]->time_base;
    vc = open_dec(fmt->streams[vi]);
    for (unsigned i = 0; i < fmt->nb_streams && !vc; ++i) {
      AVStream* s = fmt->streams[i];
      if ((int)i == vi || s->codecpar->codec_type != AVMEDIA_TYPE_VIDEO ||
          (s->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
      vtb = s->time_base;
      vc = open_dec(s);
      if (vc) vi = (int)i;
    }
    if (!vc) vi = -1;
  }
  if (ai >= 0) {  // same for audio
    atb = fmt->streams[ai]->time_base;
    ac = open_dec(fmt->streams[ai]);
    for (unsigned i = 0; i < fmt->nb_streams && !ac; ++i) {
      AVStream* s = fmt->streams[i];
      if ((int)i == ai || s->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
      atb = s->time_base;
      ac = open_dec(s);
      if (ac) ai = (int)i;
    }
    if (!ac) ai = -1;
  }
  wantVideo = vi; wantAudio = ai;
  if (vi < 0 && ai < 0) return fail("No decodable streams (missing codec?)");
  if (vi < 0)
    mediaKind = MK_AUDIO;
  else if (ai < 0 && (is_image_ext(wp) || is_image_format(fmt)))
    mediaKind = MK_IMAGE;
  else
    mediaKind = MK_VIDEO;
  imageZoom = 1; imagePanX = imagePanY = 0; imgDragging = false;
  if (vc) {  // huge frames: keep the queue and history within a memory budget
    int n = av_image_get_buffer_size((AVPixelFormat)fmt->streams[vi]->codecpar->format, vc->width, vc->height, 1);
    size_t fb = n > 0 ? (size_t)n : (size_t)vc->width * vc->height * 4;
    qmax = std::clamp<size_t>((384u << 20) / fb, 2, (size_t)std::clamp(prefQueueFrames, 1, 64));
    if (preRender) qmax = std::min<size_t>(64, qmax + 4);
    hmax = (int)std::clamp<size_t>((256u << 20) / fb, 0, (size_t)std::clamp(prefHistFrames, 0, 16));
  }
  if (ai >= 0) {
    if (ac->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
      av_channel_layout_default(&ac->ch_layout, ac->ch_layout.nb_channels);
    if (!make_swr()) return fail("Audio resampler init failed");
    WAVEFORMATEX w{WAVE_FORMAT_PCM, 2, kRate, kBps, 4, 16, 0};
    MMRESULT mr = waveOutOpen(&wo, audioDevice >= 0 ? (UINT)audioDevice : WAVE_MAPPER, &w, 0, 0, CALLBACK_NULL);
    if (mr != MMSYSERR_NOERROR && audioDevice >= 0) {
      audioDevice = -1;
      mr = waveOutOpen(&wo, WAVE_MAPPER, &w, 0, 0, CALLBACK_NULL);
    }
    if (mr != MMSYSERR_NOERROR) {  // no usable audio output: play the video silently instead of refusing it
      if (vi < 0)
        return fail("Could not open the audio output device.\n\nCheck Windows sound settings and the selected output device.");
      avcodec_free_context(&ac);
      swr_free(&swr);
      ai = -1;
      mediaKind = (is_image_ext(wp) || is_image_format(fmt)) ? MK_IMAGE : MK_VIDEO;
    }
  }
  tstart = fmt->start_time == AV_NOPTS_VALUE ? 0 : fmt->start_time / (double)AV_TIME_BASE;
  dur = fmt->duration > 0 ? fmt->duration / (double)AV_TIME_BASE : 0;
  if (mediaKind == MK_IMAGE) dur = 0;  // a still has no timeline and never "finishes"
  if (vi >= 0) {
    AVRational fr = av_guess_frame_rate(fmt, fmt->streams[vi], nullptr);
    if (fr.num > 0 && fr.den > 0) fd = 1 / av_q2d(fr);
  }
  curT = tstart;
  wantFirst = true;
  std::wstring b = display_name(wp);
  curName = b;
  size_t dot = curName.rfind(L'.');
  if (dot != std::wstring::npos) curName.erase(dot);
  SetWindowTextW(hwnd, (std::wstring(L"VYKRON - ") + b).c_str());
  tdm = std::thread(demux_loop);
  if (vi >= 0) tdv = std::thread(video_loop);
  if (ai >= 0) tat = std::thread(audio_loop);
  if (vi >= 0 && dur > 0) tth = std::thread(thumb_loop, u8, tstart, dur);
  if (mediaKind == MK_AUDIO && coverStream >= 0) {  // show the embedded artwork instead of a black screen
    AVStream* cs = fmt->streams[coverStream];
    const AVCodec* cc = avcodec_find_decoder(cs->codecpar->codec_id);
    AVCodecContext* cctx = cc ? avcodec_alloc_context3(cc) : nullptr;
    AVFrame* cf = av_frame_alloc();
    if (cctx && cf && avcodec_parameters_to_context(cctx, cs->codecpar) >= 0 &&
        avcodec_open2(cctx, cc, nullptr) >= 0 && avcodec_send_packet(cctx, &cs->attached_pic) >= 0 &&
        avcodec_receive_frame(cctx, cf) >= 0)
      show(cf, tstart);
    else
      av_frame_free(&cf);
    avcodec_free_context(&cctx);
  }
  if (subsEnabled) {
    if (!subExternalPath.empty()) {
      load_subtitles(-1, subExternalPath);
    } else {
      int pick = -1;
      std::vector<int> ss;
      for (unsigned i = 0; i < fmt->nb_streams; ++i)
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) ss.push_back((int)i);
      for (int i : ss) if (i == subStream) pick = i;
      if (pick < 0) {
        int want = vyk::i("sub.track");
        if (want >= 0 && want < (int)ss.size()) pick = ss[want];
      }
      std::string lang = vyk::s("sub.language");
      if (pick < 0 && !lang.empty())
        for (int i : ss) {
          const AVDictionaryEntry* e = av_dict_get(fmt->streams[i]->metadata, "language", nullptr, 0);
          if (e && lang == e->value) { pick = i; break; }
        }
      if (pick < 0 && !ss.empty()) pick = ss[0];
      std::wstring ext;
      if (pick < 0 && vyk::b("sub.autoLoad")) {
        std::filesystem::path p(wp);
        for (const wchar_t* e : {L".srt", L".ass", L".ssa", L".vtt", L".sub"}) {
          std::filesystem::path cand = p.parent_path() / (p.stem().wstring() + e);
          std::error_code ec;
          if (std::filesystem::exists(cand, ec)) { ext = cand.wstring(); break; }
        }
      }
      if (pick >= 0) load_subtitles(pick, L"");
      else if (!ext.empty()) load_subtitles(-1, ext);
    }
  }
  vyk::runTrigger("open");
  barStaticDirty = true;
  if (hBar) InvalidateRect(hBar, nullptr, TRUE);
  if (hCapsule) InvalidateRect(hCapsule, nullptr, TRUE);
  layout();  // image mode uses a shorter control bar
  return true;
}

void open_dialog() {
  wchar_t wp[32768]{};
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hwnd; o.lpstrFile = wp; o.nMaxFile = 32768; o.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER;
  o.lpstrFilter = L"Media files\0*.mp4;*.mkv;*.avi;*.mov;*.webm;*.flv;*.wmv;*.mpg;*.mpeg;*.m4v;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.rm;*.rmvb;*.asf;*.mp3;*.flac;*.wav;*.aac;*.ogg;*.opus;*.m4a;*.wma;*.ape;*.alac;*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.tif;*.tiff;*.avif;*.heic;*.heif;*.jxl;*.ico;*.tga;*.dds\0All files\0*.*\0";
  if (GetOpenFileNameW(&o)) start_playlist({wp}, 0);
}

// Save the frame on screen into Pictures\VYKRON (hardware frames are read back from the GPU).
std::wstring screenshots_dir() {
  const wchar_t* up = _wgetenv(L"USERPROFILE");
  std::wstring dir = std::wstring(up ? up : L".") + L"\\Pictures\\VYKRON";
  CreateDirectoryW(dir.c_str(), 0);
  return dir;
}

static const wchar_t* snapshot_ext() {
  return snapshotFormat == 1 ? L".jpg" : snapshotFormat == 2 ? L".bmp" : L".png";
}

void save_frame(bool ask) {
  if (!lastf) { show_info(L"Save Frame", L"No video frame is available yet."); return; }
  AVFrame* src = lastf;
  AVFrame* tmp = nullptr;
  if (lastf->format == AV_PIX_FMT_D3D11 || lastf->format == AV_PIX_FMT_VULKAN) {
    tmp = av_frame_alloc();
    tmp->width = lastf->width; tmp->height = lastf->height;
    if (av_hwframe_transfer_data(tmp, lastf, 0) < 0) { av_frame_free(&tmp); return; }
    src = tmp;
  }
  int w = src->width, h = src->height, dw = (int)(h * dar + 0.5);  // honour pixel aspect
  AVCodecID codecId = snapshotFormat == 1 ? AV_CODEC_ID_MJPEG : snapshotFormat == 2 ? AV_CODEC_ID_BMP : AV_CODEC_ID_PNG;
  AVPixelFormat pix = snapshotFormat == 1 ? AV_PIX_FMT_YUVJ420P : snapshotFormat == 2 ? AV_PIX_FMT_BGR24 : AV_PIX_FMT_RGBA;
  bool ok = w > 0 && h > 0;
  int ms = (int)(std::max(0.0, curT - tstart) * 1000);
  wchar_t stamp[40];
  swprintf(stamp, 40, L"_%02d-%02d-%02d-%03d", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
  std::wstring safe = curName.empty() ? L"frame" : curName;
  for (auto& ch : safe) if (wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
  std::wstring path = screenshots_dir() + L"\\" + safe + stamp + snapshot_ext();
  if (ask) {
    wchar_t file[32768];
    wcsncpy_s(file, path.c_str(), _TRUNCATE);
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = hwnd; o.lpstrFile = file; o.nMaxFile = 32768;
    o.lpstrFilter = snapshotFormat == 1 ? L"JPEG image\0*.jpg\0All files\0*.*\0" :
                    snapshotFormat == 2 ? L"Bitmap image\0*.bmp\0All files\0*.*\0" :
                                          L"PNG image\0*.png\0All files\0*.*\0";
    o.lpstrDefExt = snapshotFormat == 1 ? L"jpg" : snapshotFormat == 2 ? L"bmp" : L"png";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (!GetSaveFileNameW(&o)) ok = false;
    else path = file;
  }
  ok = ok && encode_image_file(src, dw, h, pix, codecId, path);
  if (ok) SetWindowTextW(hwnd, (L"VYKRON - saved: " + path).c_str());
  else SetWindowTextW(hwnd, L"VYKRON - could not save frame");
  av_frame_free(&tmp);
}

// ================= playlist / recent media / open dialogs =================
void save_recent() {
  HKEY key;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\VYKRON", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
    return;
  std::vector<wchar_t> data;
  for (auto& r : recent) { data.insert(data.end(), r.begin(), r.end()); data.push_back(0); }
  data.push_back(0);
  RegSetValueExW(key, L"Recent", 0, REG_MULTI_SZ, (const BYTE*)data.data(), (DWORD)(data.size() * sizeof(wchar_t)));
  RegCloseKey(key);
}

void load_recent() {
  HKEY key;
  DWORD size = 0, type = 0;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\VYKRON", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
  if (RegQueryValueExW(key, L"Recent", nullptr, &type, nullptr, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ && size > 2) {
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 1);
    if (RegQueryValueExW(key, L"Recent", nullptr, &type, (BYTE*)data.data(), &size) == ERROR_SUCCESS) {
      for (const wchar_t* p = data.data(); *p; p += wcslen(p) + 1) recent.emplace_back(p);
    }
  }
  RegCloseKey(key);
  if (recent.size() > (size_t)kRecentMax) recent.resize(kRecentMax);
}

static void add_recent(const std::wstring& path) {
  if (path.empty()) return;
  recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const std::wstring& s) { return _wcsicmp(s.c_str(), path.c_str()) == 0; }), recent.end());
  recent.insert(recent.begin(), path);
  if (recent.size() > (size_t)kRecentMax) recent.resize(kRecentMax);
  save_recent();
}

static bool is_media_file(const std::wstring& path) {
  std::wstring ext = std::filesystem::path(path).extension().wstring();
  for (auto& c : ext) c = (wchar_t)std::towlower(c);
  static const wchar_t* exts[] = {
    L".mp4", L".mkv", L".avi", L".mov", L".webm", L".flv", L".wmv", L".mpg", L".mpeg", L".m4v",
    L".ts", L".m2ts", L".mts", L".vob", L".ogv", L".3gp", L".3g2", L".rm", L".rmvb", L".asf",
    L".mp3", L".flac", L".wav", L".aac", L".ogg", L".opus", L".m4a", L".wma", L".ape", L".alac",
    L".jpg", L".jpeg", L".png", L".webp", L".bmp", L".tif", L".tiff", L".avif", L".heic", L".heif",
    L".jxl", L".ico", L".tga", L".dds"
  };
  for (auto e : exts) if (ext == e) return true;
  return false;
}

static std::vector<std::wstring> enumerate_media(const std::wstring& folder) {
  std::vector<std::wstring> files;
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator(folder, ec)) {
    if (ec) break;
    if (e.is_regular_file(ec) && is_media_file(e.path().wstring())) files.push_back(e.path().wstring());
  }
  std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
  return files;
}

static bool pick_folder(std::wstring& out, const wchar_t* title) {
  BROWSEINFOW bi{};
  bi.hwndOwner = hwnd;
  bi.lpszTitle = title;
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
  if (!pidl) return false;
  wchar_t path[MAX_PATH]{};
  bool ok = SHGetPathFromIDListW(pidl, path) != FALSE;
  CoTaskMemFree(pidl);
  if (ok) out = path;
  return ok;
}

static void open_folder_path(const std::wstring& folder, bool showError = true) {
  auto files = enumerate_media(folder);
  if (files.empty()) {
    if (showError) show_info(L"Open Folder", L"No playable media was found in:\n" + folder);
    return;
  }
  start_playlist(files, 0);
}

void open_folder_dialog() {
  std::wstring folder;
  if (pick_folder(folder, L"Choose a folder with media files")) open_folder_path(folder);
}

void open_multiple_dialog() {
  std::vector<wchar_t> buf(65536);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hwnd; o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size();
  o.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_ALLOWMULTISELECT;
  o.lpstrFilter = L"Media files\0*.mp4;*.mkv;*.avi;*.mov;*.webm;*.flv;*.wmv;*.mpg;*.mpeg;*.m4v;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.rm;*.rmvb;*.asf;*.mp3;*.flac;*.wav;*.aac;*.ogg;*.opus;*.m4a;*.wma;*.ape;*.alac;*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.tif;*.tiff;*.avif;*.heic;*.heif;*.jxl;*.ico;*.tga;*.dds\0All files\0*.*\0";
  if (!GetOpenFileNameW(&o)) return;
  std::vector<std::wstring> files;
  std::wstring first = buf.data();
  const wchar_t* p = buf.data() + first.size() + 1;
  if (*p == 0) {
    files.push_back(first);
  } else {
    while (*p) {
      files.push_back(first + L"\\" + p);
      p += wcslen(p) + 1;
    }
  }
  if (!files.empty()) start_playlist(files, 0);
}

void open_network_dialog() {
  std::wstring url = L"https://";
  if (!prompt_text(L"Open Network Stream", L"Enter a network URL (HTTP, RTSP, RTMP, UDP...):", url)) return;
  if (url.empty()) return;
  start_playlist({url}, 0);
}

void open_disc_dialog() {
  wchar_t drives[512]{};
  DWORD n = GetLogicalDriveStringsW(511, drives);
  HMENU m = CreatePopupMenu();
  std::vector<std::wstring> roots;
  for (wchar_t* p = drives; n && p < drives + n; p += wcslen(p) + 1) {
    UINT type = GetDriveTypeW(p);
    std::wstring label = p;
    if (type == DRIVE_CDROM) label += L"  (CD/DVD)";
    else if (type == DRIVE_REMOVABLE) label += L"  (removable)";
    else if (type == DRIVE_FIXED) label += L"  (disk)";
    else if (type == DRIVE_REMOTE) label += L"  (network)";
    roots.push_back(p);
    AppendMenuW(m, MF_STRING, 50000 + (UINT)roots.size() - 1, label.c_str());
  }
  if (!roots.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, 59999, L"Enter device / stream path...");
  POINT pt; GetCursorPos(&pt);
  int cmd = (int)TrackPopupMenu(m, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
  DestroyMenu(m);
  if (!cmd) return;
  if (cmd == 59999) {
    std::wstring path;
    if (prompt_text(L"Open Disc / Device", L"Enter a device, disc or capture path (for example dvd://D: or dshow://):", path) && !path.empty())
      start_playlist({path}, 0);
    return;
  }
  int idx = cmd - 50000;
  if (idx < 0 || idx >= (int)roots.size()) return;
  std::wstring root = roots[idx];
  UINT type = GetDriveTypeW(root.c_str());
  if (type == DRIVE_CDROM) {
    std::wstring dev = L"dvd://" + root.substr(0, 2);
    start_playlist({dev}, 0);
  } else {
    open_folder_path(root);
  }
}

void play_index(int index) {
  if (playlist.empty()) return;
  if (index < 0 || index >= (int)playlist.size()) return;
  playlistIndex = index;
  wantVideo = wantAudio = -1;
  abA = abB = -1; abLoopActive = false;
  subStream = -1; subExternalPath.clear(); subCues.clear(); hide_subtitle_overlay();
  subsEnabled = vyk::b("sub.enabled");
  if (open_media(playlist[index].c_str())) add_recent(playlist[index]);
  refresh_playlist_window();
}

void start_playlist(const std::vector<std::wstring>& files, int index) {
  if (files.empty()) return;
  playlist = files;
  if (playlist.size() > 5000) playlist.resize(5000);
  play_index(std::clamp(index, 0, (int)playlist.size() - 1));
}

bool reopen_current(bool preservePosition) {
  if (curPath.empty()) return false;
  std::wstring path = curPath;
  double rel = std::max(0.0, curT - tstart);
  bool wasPaused = paused;
  bool wasFinished = finished;
  if (!open_media(path.c_str())) return false;
  if (preservePosition && dur > 0) seek_to(tstart + std::min(rel, dur), 0, true);
  if (wasPaused) set_pause(true);
  if (wasFinished) finished = true;
  refresh_playlist_window();
  return true;
}

void next_track(bool manual) {
  if (playlist.empty()) return;
  int next;
  if (shuffleMode && playlist.size() > 1) {
    do { next = rand() % (int)playlist.size(); } while (next == playlistIndex);
  } else {
    next = playlistIndex + 1;
    if (next >= (int)playlist.size()) {
      if (!manual && repeatMode != 2) { finished = true; return; }
      next = 0;
    }
  }
  play_index(next);
}

void prev_track() {
  if (playlist.empty()) return;
  int prev;
  if (shuffleMode && playlist.size() > 1) {
    do { prev = rand() % (int)playlist.size(); } while (prev == playlistIndex);
  } else {
    prev = playlistIndex - 1;
    if (prev < 0) prev = (int)playlist.size() - 1;
  }
  play_index(prev);
}
