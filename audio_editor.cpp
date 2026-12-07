#include "app.h"
// ================= audio editor =================
// Non-destructive: trim, gain, fades, pitch and tempo are applied by ffmpeg.exe on export. The
// waveform envelope is built once in a worker thread; preview loops through the player.
constexpr int kAedRate = 8000;  // envelope sampling rate
constexpr int kAedBucket = 80;  // 10 ms per waveform bucket

struct AudioEdit {
  std::wstring path;
  double duration = 0;
  int rate = 0, channels = 0;
  float peak = 0;
  std::vector<float> waveMin, waveMax;
  double trimA = 0, trimB = 0;
  double selA = -1, selB = -1;
  float gainDb = 0, fadeIn = 0, fadeOut = 0, cents = 0, tempo = 100;
  int hot = -1, active = -1, slider = -1, drag = 0;
  double anchor = 0;
};
static AudioEdit aed;
static std::atomic<bool> aedReady{false}, aedFailed{false}, aedCancel{false};
static std::thread aedThread;
static DIB aedCanvas;
static bool aedPreviewing;
static double aedSavedSpeed = 1, aedSavedA = -1, aedSavedB = -1;
static bool aedSavedLoop;

struct AudioEditorLayout {
  RECT header, wave, preview, trim, reset, selInfo, hint, exportBtn, closeBtn;
  RECT label[5], track[5], value[5];
};

static AudioEditorLayout aed_layout(int W, int H) {
  int pad = px(16), rowH = px(24);
  AudioEditorLayout L{};
  L.header = {pad, px(12), W - pad, px(34)};
  int wh = std::clamp(H - px(330), px(140), px(300));
  L.wave = {pad, px(44), W - pad, px(44) + wh};
  int y = L.wave.bottom + px(12);
  L.preview = {pad, y, pad + px(96), y + px(30)};
  L.trim = {pad + px(102), y, pad + px(212), y + px(30)};
  L.reset = {pad + px(218), y, pad + px(318), y + px(30)};
  L.selInfo = {pad + px(330), y + px(7), W - pad, y + px(27)};
  y += px(44);
  L.label[0] = {pad, y, pad + px(96), y + rowH};
  L.track[0] = {pad + px(102), y, W - pad - px(104), y + rowH};
  L.value[0] = {W - pad - px(94), y, W - pad, y + rowH};
  y += px(34);
  auto pair = [&](int i, int x0, int x1) {
    L.label[i] = {x0, y, x0 + px(86), y + rowH};
    L.track[i] = {x0 + px(92), y, x1 - px(98), y + rowH};
    L.value[i] = {x1 - px(90), y, x1, y + rowH};
  };
  int half = W / 2;
  pair(1, pad, half - px(14));
  pair(2, half + px(14), W - pad);
  y += px(34);
  pair(3, pad, half - px(14));
  pair(4, half + px(14), W - pad);
  int by = H - pad - px(36);
  L.exportBtn = {W - pad - px(140), by, W - pad, by + px(36)};
  L.closeBtn = {L.exportBtn.left - px(8) - px(96), by, L.exportBtn.left - px(8), by + px(36)};
  L.hint = {pad, by + px(6), L.closeBtn.left - px(16), by + px(34)};
  return L;
}

static RECT aed_plot(const RECT& wave) {
  return {wave.left + px(10), wave.top + px(10), wave.right - px(10), wave.bottom - px(24)};
}

std::wstring aed_clock(double s) {
  int t = (int)std::max(0.0, s);
  wchar_t b[32];
  if (t >= 3600) swprintf(b, 32, L"%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
  else swprintf(b, 32, L"%d:%02d", t / 60, t % 60);
  return b;
}

std::wstring aed_clock_ms(double s) {
  int ms = (int)std::lround(std::max(0.0, s) * 1000);
  wchar_t b[32];
  swprintf(b, 32, L"%d:%02d.%02d", ms / 60000, ms / 1000 % 60, ms / 10 % 100);
  return b;
}

void aed_slider(Gdiplus::Graphics& g, const RECT& r, float t, bool hot) {
  float cy = (r.top + r.bottom) * 0.5f, th = px(hot ? 5 : 4);
  t = std::clamp(t, 0.f, 1.f);
  Gdiplus::RectF track((Gdiplus::REAL)r.left, cy - th / 2, (Gdiplus::REAL)(r.right - r.left), th);
  fill_round(g, track, th / 2, gp(C_TRACK));
  if (t > 0.001f) {
    Gdiplus::RectF pr(track.X, track.Y, track.Width * t, track.Height);
    Gdiplus::LinearGradientBrush lg(pr, gp(C_GRAD), gp(C_CYAN),
                                    Gdiplus::LinearGradientModeHorizontal);
    Gdiplus::GraphicsPath path;
    round_path(path, pr, th / 2);
    g.FillPath(&lg, &path);
  }
  float tx = track.X + track.Width * t, ts = px(12);
  Gdiplus::SolidBrush glow(Gdiplus::Color(70, GetRValue(C_CYAN), GetGValue(C_CYAN), GetBValue(C_CYAN)));
  g.FillEllipse(&glow, tx - ts / 2 - px(3), cy - ts / 2 - px(3), ts + px(6), ts + px(6));
  Gdiplus::SolidBrush knob(gp(RGB(255, 255, 255)));
  g.FillEllipse(&knob, tx - ts / 2, cy - ts / 2, ts, ts);
}

static void aed_analyze(std::wstring path) {
  std::vector<float> mins, maxs;
  AVFormatContext* f = nullptr;
  AVCodecContext* c = nullptr;
  SwrContext* sw = nullptr;
  AVPacket* pkt = nullptr;
  AVFrame* fr = nullptr;
  float peak = 0;
  double total = 0;
  int rate = 0, channels = 0;
  bool ok = false;
  std::string u8 = to_utf8(path);
  if (avformat_open_input(&f, u8.c_str(), nullptr, nullptr) >= 0 && avformat_find_stream_info(f, nullptr) >= 0) {
    int idx = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (idx >= 0) {
      AVStream* st = f->streams[idx];
      const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
      if (codec) c = avcodec_alloc_context3(codec);
      if (c && avcodec_parameters_to_context(c, st->codecpar) >= 0 && avcodec_open2(c, codec, nullptr) >= 0) {
        AVChannelLayout mono{};
        av_channel_layout_default(&mono, 1);
        if (swr_alloc_set_opts2(&sw, &mono, AV_SAMPLE_FMT_FLT, kAedRate, &c->ch_layout, c->sample_fmt,
                                c->sample_rate, 0, nullptr) >= 0 && swr_init(sw) >= 0 &&
            (pkt = av_packet_alloc()) && (fr = av_frame_alloc())) {
          std::vector<float> out;
          float lo = 0, hi = 0;
          int bucket = 0;
          auto feed = [&](AVFrame* src) {
            out.resize((size_t)src->nb_samples * 2 + 4096);
            uint8_t* dst = (uint8_t*)out.data();
            int n = swr_convert(sw, &dst, (int)out.size(), (const uint8_t**)src->extended_data, src->nb_samples);
            for (int i = 0; i < n; ++i) {
              float v = out[i];
              lo = std::min(lo, v); hi = std::max(hi, v);
              peak = std::max(peak, std::fabs(v));
              if (++bucket >= kAedBucket) { mins.push_back(lo); maxs.push_back(hi); lo = hi = 0; bucket = 0; }
            }
            total += n;
          };
          while (!aedCancel && av_read_frame(f, pkt) >= 0) {
            if (pkt->stream_index == idx && avcodec_send_packet(c, pkt) >= 0)
              while (!aedCancel && avcodec_receive_frame(c, fr) >= 0) { feed(fr); av_frame_unref(fr); }
            av_packet_unref(pkt);
          }
          if (!aedCancel) {
            avcodec_send_packet(c, nullptr);
            while (avcodec_receive_frame(c, fr) >= 0) { feed(fr); av_frame_unref(fr); }
            if (bucket > 0) { mins.push_back(lo); maxs.push_back(hi); }
            ok = !mins.empty();
          }
          rate = c->sample_rate;
          channels = c->ch_layout.nb_channels;
        }
        av_channel_layout_uninit(&mono);
      }
    }
  }
  av_frame_free(&fr); av_packet_free(&pkt); swr_free(&sw); avcodec_free_context(&c); avformat_close_input(&f);
  if (aedCancel || !ok) { if (!aedCancel) aedFailed = true; return; }
  aed.duration = total / kAedRate;
  aed.rate = rate; aed.channels = channels; aed.peak = peak;
  aed.waveMin.swap(mins); aed.waveMax.swap(maxs);
  aed.trimA = 0; aed.trimB = aed.duration;
  aedReady = true;
}

static void aed_preview_stop() {
  if (!aedPreviewing) return;
  aedPreviewing = false;
  if (!fmt) return;
  set_pause(true);
  set_speed(aedSavedSpeed);
  abA = aedSavedA; abB = aedSavedB; abLoopActive = aedSavedLoop;
}

static void aed_sync_loop() {  // preview loop follows the kept range while it is being edited
  if (!aedPreviewing) return;
  abA = tstart + aed.trimA;
  abB = tstart + aed.trimB;
  abLoopActive = abB > abA + 0.05;
}

static void aed_apply_speed() {  // preview only: one speed for both pitch and tempo, export is exact
  if (!aedPreviewing) return;
  set_speed(std::clamp(std::pow(2.0, aed.cents / 1200.0) * aed.tempo / 100.0, 0.25, 4.0));
}

static void aed_toggle_preview() {
  if (!aedReady || !fmt) return;
  if (aedPreviewing) { aed_preview_stop(); InvalidateRect(hAudioEditor, nullptr, FALSE); return; }
  aedSavedSpeed = playSpeed; aedSavedA = abA; aedSavedB = abB; aedSavedLoop = abLoopActive;
  aedPreviewing = true;
  aed_sync_loop();
  aed_apply_speed();
  seek_to(abA, 0, true);
  set_pause(false);
  InvalidateRect(hAudioEditor, nullptr, FALSE);
}

static void aed_trim() {
  if (aed.selB - aed.selA < 0.05) return;
  aed.trimA = std::clamp(std::max(aed.trimA, aed.selA), 0.0, aed.duration);
  aed.trimB = std::clamp(std::min(aed.trimB, aed.selB), aed.trimA, aed.duration);
  aed.selA = aed.selB = -1;
  aed_sync_loop();
  InvalidateRect(hAudioEditor, nullptr, TRUE);
}

static void aed_reset_edits() {
  aed.trimA = 0; aed.trimB = aed.duration;
  aed.selA = aed.selB = -1;
  aed.gainDb = aed.fadeIn = aed.fadeOut = aed.cents = 0;
  aed.tempo = 100;
  aed_sync_loop();
  InvalidateRect(hAudioEditor, nullptr, TRUE);
}

std::wstring af_num(double v) {
  wchar_t b[64];
  swprintf(b, 64, L"%.6f", v);
  std::wstring s = b;
  while (s.size() > 1 && s.back() == L'0') s.pop_back();
  if (!s.empty() && s.back() == L'.') s.pop_back();
  return s;
}

static void aed_export() {
  if (!aedReady || aed.duration <= 0) return;
  double len = std::max(0.01, aed.trimB - aed.trimA);
  std::filesystem::path src(aed.path);
  std::wstring def = (src.parent_path() / (src.stem().wstring() + L"_edited.wav")).wstring();
  wchar_t file[32768]{};
  wcsncpy_s(file, def.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hAudioEditor;
  o.lpstrFile = file; o.nMaxFile = 32768;
  o.lpstrFilter = L"WAV audio\0*.wav\0FLAC audio\0*.flac\0MP3 audio\0*.mp3\0M4A audio\0*.m4a\0OGG audio\0*.ogg\0";
  o.nFilterIndex = 1;
  o.lpstrDefExt = L"wav";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
  if (!GetSaveFileNameW(&o)) return;
  std::wstring output = file;
  std::wstring ext = std::filesystem::path(output).extension().wstring();
  for (auto& ch : ext) ch = (wchar_t)std::towlower(ch);

  double pitch = std::pow(2.0, aed.cents / 1200.0), tempo = aed.tempo / 100.0;
  double outLen = len / tempo;
  std::wstring af = L"atrim=end=" + af_num(len) + L",asetpts=PTS-STARTPTS";
  if (std::fabs(aed.cents) >= 0.5)
    af += L",asetrate=" + std::to_wstring((int)std::lround(aed.rate * pitch)) +
          L",aresample=" + std::to_wstring(aed.rate) + L",atempo=" + af_num(1.0 / pitch);
  if (std::fabs(tempo - 1.0) > 0.001) af += L",atempo=" + af_num(tempo);
  if (std::fabs(aed.gainDb) > 0.05) af += L",volume=" + af_num(aed.gainDb) + L"dB";
  double fin = std::min((double)aed.fadeIn, outLen), fout = std::min((double)aed.fadeOut, outLen);
  if (fin > 0.005) af += L",afade=t=in:st=0:d=" + af_num(fin);
  if (fout > 0.005) af += L",afade=t=out:st=" + af_num(std::max(0.0, outLen - fout)) + L":d=" + af_num(fout);

  std::wstring codec = ext == L".mp3" ? L"-c:a libmp3lame -q:a 2"
                      : ext == L".flac" ? L"-c:a flac"
                      : ext == L".m4a" || ext == L".aac" ? L"-c:a aac -b:a 192k"
                      : ext == L".ogg" ? L"-c:a libvorbis -q:a 5"
                                       : L"-c:a pcm_s16le";
  std::wstring args = L"-y -hide_banner -loglevel error -ss " + af_num(aed.trimA) +
                      L" -i " + quote_arg(aed.path) + L" -vn -af " + quote_arg(af) + L" " + codec + L" " +
                      quote_arg(output);
  start_ffmpeg_job(L"Audio Export", args, output, false);
}

static void aed_set_slider(int i, int x, const RECT& track) {
  float t = std::clamp((x - track.left) / (float)std::max(1, (int)(track.right - track.left)), 0.f, 1.f);
  switch (i) {
    case 0: aed.gainDb = -24.f + t * 48.f; break;
    case 1: aed.fadeIn = t * 10.f; break;
    case 2: aed.fadeOut = t * 10.f; break;
    case 3: aed.cents = -1200.f + t * 2400.f; break;
    default: aed.tempo = 50.f + t * 150.f; break;
  }
  if (i >= 3) aed_apply_speed();
}

static float aed_slider_value(int i) {
  switch (i) {
    case 0: return (aed.gainDb + 24.f) / 48.f;
    case 1: return aed.fadeIn / 10.f;
    case 2: return aed.fadeOut / 10.f;
    case 3: return (aed.cents + 1200.f) / 2400.f;
    default: return (aed.tempo - 50.f) / 150.f;
  }
}

static int aed_hit_control(const AudioEditorLayout& L, POINT p) {
  if (PtInRect(&L.preview, p)) return 10;
  if (PtInRect(&L.trim, p)) return 11;
  if (PtInRect(&L.reset, p)) return 12;
  if (PtInRect(&L.exportBtn, p)) return 13;
  if (PtInRect(&L.closeBtn, p)) return 14;
  for (int i = 0; i < 5; ++i) if (PtInRect(&L.track[i], p)) return 200 + i;
  return -1;
}

static double aed_time_at(const RECT& plot, int x) {
  if (aed.duration <= 0) return 0;
  double t = (x - plot.left) / (double)std::max(1, (int)(plot.right - plot.left)) * aed.duration;
  return std::clamp(t, 0.0, aed.duration);
}

static int aed_x_at(const RECT& plot, double t) {
  if (aed.duration <= 0) return plot.left;
  return plot.left + (int)std::lround((plot.right - plot.left) * std::clamp(t / aed.duration, 0.0, 1.0));
}

static void aed_paint(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT rc;
  GetClientRect(h, &rc);
  int W = rc.right, H = rc.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(aedCanvas, dc, W, H)) { EndPaint(h, &ps); return; }
  AudioEditorLayout L = aed_layout(W, H);
  const ChromeFonts& f = chrome_fonts();
  bool ready = aedReady.load(), failed = aedFailed.load();
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)aedCanvas.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(gp(C_BG));

    // header
    std::filesystem::path src(aed.path);
    std::wstring name = src.filename().wstring();
    draw_text(g, name, f.brand, rectf(L.header), gp(C_TEXT), Gdiplus::StringAlignmentNear);
    if (ready) {
      wchar_t meta[160];
      swprintf(meta, 160, L"%.1f kHz \u00B7 %d ch \u00B7 %s", aed.rate / 1000.0, aed.channels,
               aed_clock(aed.duration).c_str());
      draw_text(g, meta, f.monoSmall, rectf(L.header), gp(C_MUTED), Gdiplus::StringAlignmentFar);
    }

    fill_round(g, rectf(L.wave), px(10), gp(C_PANEL));
    stroke_round(g, rectf(L.wave), px(10), gp(C_BORDER), 1);

    RECT plot = aed_plot(L.wave);
    if (!ready) {
      draw_text(g, failed ? L"Could not read this audio file." : L"Analyzing audio...", f.text,
                rectf(plot), gp(failed ? RGB(0xE8, 0x4D, 0x4D) : C_DIM), Gdiplus::StringAlignmentCenter);
    } else {
      int n = (int)aed.waveMin.size();
      float scale = 1.f / std::max(0.05f, aed.peak);
      scale = std::min(scale, 8.f);
      float cy = (plot.top + plot.bottom) * 0.5f, amp = (plot.bottom - plot.top) * 0.5f - px(2);
      int cols = std::max(1, (int)(plot.right - plot.left));
      g.SetClip(rectf(plot));
      Gdiplus::Pen wave(gp(C_CYAN, 210), 1);
      for (int x = 0; x < cols; ++x) {
        int i0 = (int)((int64_t)x * n / cols), i1 = std::max(i0 + 1, (int)((int64_t)(x + 1) * n / cols));
        float lo = 0, hi = 0;
        for (int i = i0; i < i1 && i < n; ++i) { lo = std::min(lo, aed.waveMin[i]); hi = std::max(hi, aed.waveMax[i]); }
        float y0 = cy - std::clamp(hi * scale, -1.f, 1.f) * amp;
        float y1 = cy - std::clamp(lo * scale, -1.f, 1.f) * amp;
        if (y1 - y0 < 1.f) y1 = y0 + 1.f;
        g.DrawLine(&wave, (float)(plot.left + x), y0, (float)(plot.left + x), y1);
      }
      g.ResetClip();

      // trimmed-away regions
      Gdiplus::SolidBrush dim(Gdiplus::Color(150, 0, 0, 0));
      if (aed.trimA > 0.001) g.FillRectangle(&dim, plot.left, plot.top, aed_x_at(plot, aed.trimA) - plot.left,
                                             plot.bottom - plot.top);
      if (aed.trimB < aed.duration - 0.001)
        g.FillRectangle(&dim, aed_x_at(plot, aed.trimB), plot.top, plot.right - aed_x_at(plot, aed.trimB),
                        plot.bottom - plot.top);
      Gdiplus::Pen edge(gp(C_TEXT, 150), 1);
      for (double t : {aed.trimA, aed.trimB}) {
        int x = aed_x_at(plot, t);
        g.DrawLine(&edge, (float)x, (float)plot.top, (float)x, (float)plot.bottom);
      }

      // selection
      if (aed.selB - aed.selA >= 0.001) {
        int a = aed_x_at(plot, aed.selA), b = aed_x_at(plot, aed.selB);
        Gdiplus::SolidBrush fill(gp(C_CYAN, 46));
        g.FillRectangle(&fill, a, plot.top, std::max(1, b - a), plot.bottom - plot.top);
        Gdiplus::Pen sel(gp(C_CYAN), std::max(1.f, (float)px(1.5f)));
        g.DrawLine(&sel, (float)a, (float)plot.top, (float)a, (float)plot.bottom);
        g.DrawLine(&sel, (float)b, (float)plot.top, (float)b, (float)plot.bottom);
        Gdiplus::SolidBrush knob(gp(C_CYAN));
        g.FillRectangle(&knob, a - px(1), plot.top, px(4), px(10));
        g.FillRectangle(&knob, b - px(1), plot.top, px(4), px(10));
      }

      // playhead
      if (mediaKind == MK_AUDIO) {
        double pos = curT - tstart;
        if (pos >= 0 && pos <= aed.duration) {
          int x = aed_x_at(plot, pos);
          Gdiplus::Pen ph(gp(C_TEXT, 200), std::max(1.f, (float)px(1.2f)));
          g.DrawLine(&ph, (float)x, (float)plot.top, (float)x, (float)plot.bottom);
        }
      }

      // time ruler
      double span = aed.duration;
      static const double steps[] = {0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600};
      double want = span / std::max(2, (int)((plot.right - plot.left) / (float)px(110)));
      double step = steps[std::size(steps) - 1];
      for (double s : steps) if (s >= want) { step = s; break; }
      Gdiplus::Pen tick(gp(C_BORDER, 150), 1);
      for (double t = 0; t <= span + 1e-6; t += step) {
        int x = aed_x_at(plot, t);
        g.DrawLine(&tick, (float)x, (float)plot.bottom - px(6), (float)x, (float)plot.bottom);
        draw_text(g, aed_clock(t), f.monoSmall, rectf({x + px(3), plot.bottom + px(2), x + px(60), plot.bottom + px(18)}),
                  gp(C_DIM), Gdiplus::StringAlignmentNear);
      }
    }

    // actions
    photo_pill(g, L.preview, L"Preview", aedPreviewing, aed.active == 10 ? 2 : aed.hot == 10 ? 1 : 0);
    photo_pill(g, L.trim, L"Trim", false, aed.active == 11 ? 2 : aed.hot == 11 ? 1 : 0);
    photo_pill(g, L.reset, L"Reset", false, aed.active == 12 ? 2 : aed.hot == 12 ? 1 : 0);
    std::wstring sel;
    if (aed.selB - aed.selA >= 0.001)
      sel = L"Selection " + aed_clock_ms(aed.selA) + L" \u2013 " + aed_clock_ms(aed.selB) + L"  (" +
            aed_clock_ms(aed.selB - aed.selA) + L")";
    else if (ready)
      sel = L"Kept " + aed_clock_ms(aed.trimA) + L" \u2013 " + aed_clock_ms(aed.trimB) + L"  (" +
            aed_clock_ms(aed.trimB - aed.trimA) + L")";
    draw_text(g, sel, f.monoSmall, rectf(L.selInfo), gp(C_MUTED), Gdiplus::StringAlignmentNear);

    static const wchar_t* labels[5] = {L"Gain", L"Fade in", L"Fade out", L"Pitch", L"Tempo"};
    wchar_t values[5][24];
    swprintf(values[0], 24, L"%+.1f dB", (double)aed.gainDb);
    swprintf(values[1], 24, L"%.2f s", (double)aed.fadeIn);
    swprintf(values[2], 24, L"%.2f s", (double)aed.fadeOut);
    swprintf(values[3], 24, L"%+.0f ct", (double)aed.cents);
    swprintf(values[4], 24, L"%.0f %%", (double)aed.tempo);
    for (int i = 0; i < 5; ++i) {
      draw_text(g, labels[i], f.text, rectf(L.label[i]), gp(C_MUTED), Gdiplus::StringAlignmentNear);
      aed_slider(g, L.track[i], aed_slider_value(i), aed.hot == 200 + i || (aed.slider == i && aed.slider >= 0));
      draw_text(g, values[i], f.monoText, rectf(L.value[i]), gp(C_TEXT), Gdiplus::StringAlignmentFar);
    }

    bool canExport = ready && aed.duration > 0 && aed.trimB - aed.trimA > 0.01;
    photo_pill(g, L.exportBtn, L"Export...", canExport,
               aed.active == 13 ? 2 : aed.hot == 13 ? 1 : 0);
    photo_pill(g, L.closeBtn, L"Close", false, aed.active == 14 ? 2 : aed.hot == 14 ? 1 : 0);
    draw_text(g, L"Drag on the waveform to select \u00B7 click seeks \u00B7 Space previews \u00B7 export bakes trim, pitch, tempo, gain and fades",
              f.monoSmall, rectf(L.hint), gp(C_MUTED), Gdiplus::StringAlignmentNear);
  }
  BitBlt(dc, 0, 0, W, H, aedCanvas.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static void aed_begin_drag(HWND h, int x, int y) {
  RECT rc;
  GetClientRect(h, &rc);
  AudioEditorLayout L = aed_layout(rc.right, rc.bottom);
  RECT plot = aed_plot(L.wave);
  if (!aedReady || !PtInRect(&plot, POINT{x, y})) return;
  int pa = aed.selB - aed.selA > 0.001 ? aed_x_at(plot, aed.selA) : -1;
  int pb = aed.selB - aed.selA > 0.001 ? aed_x_at(plot, aed.selB) : -1;
  int tol = (int)px(7);
  aed.anchor = aed_time_at(plot, x);
  if (pa >= 0 && std::abs(x - pa) <= tol) aed.drag = 2;
  else if (pb >= 0 && std::abs(x - pb) <= tol) aed.drag = 3;
  else {
    aed.drag = 1;
    aed.selA = aed.selB = aed.anchor;
  }
  SetCapture(h);
}

static void aed_drag_to(HWND h, int x) {
  RECT rc;
  GetClientRect(h, &rc);
  AudioEditorLayout L = aed_layout(rc.right, rc.bottom);
  RECT plot = aed_plot(L.wave);
  double t = aed_time_at(plot, x);
  if (aed.drag == 2) aed.selA = std::clamp(t, aed.trimA, std::max(aed.trimA, aed.selB - 0.01));
  else if (aed.drag == 3) aed.selB = std::clamp(t, std::min(aed.trimB, aed.selA + 0.01), aed.trimB);
  else if (aed.drag == 1) {
    aed.selA = std::min(aed.anchor, t);
    aed.selB = std::max(aed.anchor, t);
  }
}

LRESULT CALLBACK aeditproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      init_dialog(h);
      SetTimer(h, 1, 33, nullptr);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize = {px(860), px(620)};
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: aed_paint(h); return 0;
    case WM_SIZE: InvalidateRect(h, nullptr, TRUE); return 0;
    case WM_TIMER: {
      if (w != 1) return 0;
      static bool lastReady = false, lastFailed = false;
      bool r = aedReady.load(), bad = aedFailed.load();
      if (!paused || r != lastReady || bad != lastFailed || aedPreviewing)
        InvalidateRect(h, nullptr, FALSE);
      lastReady = r; lastFailed = bad;
      return 0;
    }
    case WM_SETCURSOR: {
      if (LOWORD(l) != HTCLIENT) break;
      RECT rc;
      GetClientRect(h, &rc);
      AudioEditorLayout L = aed_layout(rc.right, rc.bottom);
      POINT p;
      GetCursorPos(&p);
      ScreenToClient(h, &p);
      LPCWSTR cur = (LPCWSTR)IDC_ARROW;
      int hit = aed_hit_control(L, p);
      if (hit >= 0) cur = (LPCWSTR)IDC_HAND;
      else if (aedReady && PtInRect(&aed_plot(L.wave), p)) {
        RECT plot = aed_plot(L.wave);
        int tol = (int)px(7);
        int pa = aed_x_at(plot, aed.selA), pb = aed_x_at(plot, aed.selB);
        bool edge = (aed.selB - aed.selA > 0.001) && (std::abs(p.x - pa) <= tol || std::abs(p.x - pb) <= tol);
        cur = (LPCWSTR)(edge ? IDC_SIZEWE : IDC_CROSS);
      }
      SetCursor(LoadCursorW(nullptr, cur));
      return TRUE;
    }
    case WM_MOUSEMOVE: {
      RECT rc;
      GetClientRect(h, &rc);
      AudioEditorLayout L = aed_layout(rc.right, rc.bottom);
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      if (aed.drag) { aed_drag_to(h, p.x); InvalidateRect(h, nullptr, FALSE); return 0; }
      if (aed.slider >= 0) {
        aed_set_slider(aed.slider, p.x, L.track[aed.slider]);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      int hit = aed_hit_control(L, p);
      if (hit != aed.hot) { aed.hot = hit; InvalidateRect(h, nullptr, FALSE); }
      return 0;
    }
    case WM_LBUTTONDOWN: {
      SetFocus(h);
      RECT rc;
      GetClientRect(h, &rc);
      AudioEditorLayout L = aed_layout(rc.right, rc.bottom);
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      int hit = aed_hit_control(L, p);
      aed.active = hit;
      if (hit == 10) aed_toggle_preview();
      else if (hit == 11) aed_trim();
      else if (hit == 12) aed_reset_edits();
      else if (hit == 13) { if (aedReady) aed_export(); }
      else if (hit == 14) DestroyWindow(h);
      else if (hit >= 200) {
        aed.slider = hit - 200;
        aed_set_slider(aed.slider, p.x, L.track[aed.slider]);
        SetCapture(h);
        InvalidateRect(h, nullptr, FALSE);
      } else if (aedReady && PtInRect(&L.wave, p)) {
        aed_begin_drag(h, p.x, p.y);
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      if (aed.drag) {
        if (aed.selB - aed.selA < 0.03) {
          double t = aed.selA;
          aed.selA = aed.selB = -1;
          if (fmt) seek_to(tstart + t, 0, true);
        }
        aed.drag = 0;
        ReleaseCapture();
        InvalidateRect(h, nullptr, FALSE);
      }
      if (aed.slider >= 0) { aed.slider = -1; ReleaseCapture(); }
      aed.active = -1;
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_CAPTURECHANGED:
      aed.drag = 0;
      aed.slider = -1;
      aed.active = -1;
      return 0;
    case WM_KEYDOWN:
      if (w == VK_SPACE) { aed_toggle_preview(); return 0; }
      if (w == VK_ESCAPE) { aed.selA = aed.selB = -1; InvalidateRect(h, nullptr, FALSE); return 0; }
      break;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      aed_preview_stop();
      aedCancel = true;
      if (aedThread.joinable()) aedThread.join();
      hAudioEditor = nullptr;
      aed = AudioEdit{};
      dib_free(aedCanvas);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_audio_editor() {
  if (hAudioEditor) {
    ShowWindow(hAudioEditor, SW_RESTORE);
    SetForegroundWindow(hAudioEditor);
    return;
  }
  if (mediaKind != MK_AUDIO || curPath.empty()) return;
  if (aedThread.joinable()) aedThread.join();
  aed = AudioEdit{};
  aed.path = curPath;
  aedCancel = false;
  aedReady = false;
  aedFailed = false;
  aedThread = std::thread(aed_analyze, curPath);
  RECT wa;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
  int cw = std::min(px(1100), (int)(wa.right - wa.left) - px(40));
  int ch = std::min(px(720), (int)(wa.bottom - wa.top) - px(40));
  hAudioEditor = ui::create(L"VykAudioEditor", L"VYKRON Audio Editor", cw, ch, hwnd, nullptr, uiScale,
                            WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (hAudioEditor) { ShowWindow(hAudioEditor, SW_SHOW); SetForegroundWindow(hAudioEditor); }
}
