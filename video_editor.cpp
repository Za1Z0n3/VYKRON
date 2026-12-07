#include "app.h"
// ================= video editor =================
// Non-destructive: trim, crop, rotate/flip, speed and audio gain are applied by ffmpeg.exe on export.
// The still preview comes from its own software decoder thread, so the player keeps running untouched.
struct VidEdit {
  std::wstring path;
  double duration = 0, fps = 0;
  int srcW = 0, srcH = 0;
  bool hasAudio = false;
  double trimA = 0, trimB = 0;
  int rot = 0;                                 // quarter turns clockwise
  bool flipH = false, flipV = false;
  double cu0 = 0, cv0 = 0, cu1 = 1, cv1 = 1;   // crop box in source fractions
  bool cropMode = false;
  int aspect = 0;
  double speed = 1.0, gainDb = 0;
  bool mute = false;
  int hot = -1, active = -1, slider = -1, drag = 0, dragCorner = -1;
  double anchorU = 0, anchorV = 0, dragU0 = 0, dragV0 = 0, dragU1 = 1, dragV1 = 1;
};
static VidEdit ved;
static DIB vedCanvas;
static bool vedPreviewing;
static double vedSavedSpeed = 1, vedSavedA = -1, vedSavedB = -1;
static bool vedSavedLoop;

// Preview decoding on a worker thread; the UI thread only takes finished BGRA frames.
static std::mutex vedMtx;
static std::wstring vedReqPath;
static double vedReqT;
static std::atomic<uint32_t> vedSeq{0}, vedGen{0};
static std::atomic<bool> vedQuit{false};
static std::thread vedThread;
static std::vector<uint8_t> vedPix, vedLocal;
static int vedPixW = 0, vedPixH = 0, vedLocalW = 0, vedLocalH = 0;
static uint32_t vedSeenGen = 0;

struct VedDec {
  AVFormatContext* f = nullptr;
  AVCodecContext* c = nullptr;
  SwsContext* s = nullptr;
  AVPacket* pk = nullptr;
  AVFrame* fr = nullptr;
  std::wstring path;
  int vs = -1;
  double lastT = -1;
};

static void ved_dec_close(VedDec& d) {
  av_frame_free(&d.fr);
  av_packet_free(&d.pk);
  sws_freeContext(d.s);
  d.s = nullptr;
  avcodec_free_context(&d.c);
  avformat_close_input(&d.f);
  d.path.clear();
  d.vs = -1;
  d.lastT = -1;
}

static bool ved_dec_open(VedDec& d, const std::wstring& path) {
  ved_dec_close(d);
  std::string u8 = to_utf8(path);
  if (avformat_open_input(&d.f, u8.c_str(), nullptr, nullptr) < 0) return false;
  if (avformat_find_stream_info(d.f, nullptr) < 0) return false;
  d.vs = av_find_best_stream(d.f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (d.vs < 0) return false;
  const AVCodec* codec = avcodec_find_decoder(d.f->streams[d.vs]->codecpar->codec_id);
  if (!codec) return false;
  d.c = avcodec_alloc_context3(codec);
  if (!d.c || avcodec_parameters_to_context(d.c, d.f->streams[d.vs]->codecpar) < 0 ||
      avcodec_open2(d.c, codec, nullptr) < 0)
    return false;
  d.pk = av_packet_alloc();
  d.fr = av_frame_alloc();
  if (!d.pk || !d.fr) return false;
  d.path = path;
  return true;
}

static bool ved_dec_frame(VedDec& d, double t, std::vector<uint8_t>& out, int& ow, int& oh) {
  AVStream* st = d.f->streams[d.vs];
  double tb = av_q2d(st->time_base);
  if (t < d.lastT - 0.05 || t > d.lastT + 1.0) {
    int64_t ts = (int64_t)(t / tb);
    if (av_seek_frame(d.f, d.vs, ts, AVSEEK_FLAG_BACKWARD) < 0) return false;
    avcodec_flush_buffers(d.c);
  }
  bool got = false;
  for (int n = 0; n < 900 && !vedQuit; n++) {
    int r = avcodec_receive_frame(d.c, d.fr);
    if (r == 0) {
      double ft = d.fr->best_effort_timestamp == AV_NOPTS_VALUE ? t : d.fr->best_effort_timestamp * tb;
      if (ft + 1e-3 >= t || (d.fr->flags & AV_FRAME_FLAG_KEY)) { got = true; break; }
      av_frame_unref(d.fr);
      continue;
    }
    if (r != AVERROR(EAGAIN)) break;
    if (av_read_frame(d.f, d.pk) < 0) break;
    if (d.pk->stream_index == d.vs) avcodec_send_packet(d.c, d.pk);
    av_packet_unref(d.pk);
  }
  if (!got || !d.fr->width || !d.fr->height) { av_frame_unref(d.fr); return false; }
  double fit = std::min(1.0, 960.0 / d.fr->width);
  ow = std::max(2, (int)std::lround(d.fr->width * fit) & ~1);
  oh = std::max(2, (int)std::lround(d.fr->height * fit) & ~1);
  d.s = sws_getCachedContext(d.s, d.fr->width, d.fr->height, (AVPixelFormat)d.fr->format, ow, oh, AV_PIX_FMT_BGRA,
                             SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!d.s) { av_frame_unref(d.fr); return false; }
  out.resize((size_t)ow * oh * 4);
  uint8_t* dst[1] = {out.data()};
  int ls[1] = {ow * 4};
  sws_scale(d.s, d.fr->data, d.fr->linesize, 0, d.fr->height, dst, ls);
  d.lastT = d.fr->best_effort_timestamp == AV_NOPTS_VALUE ? t : d.fr->best_effort_timestamp * tb;
  av_frame_unref(d.fr);
  return true;
}

static void ved_loop() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  VedDec d;
  uint32_t seen = 0;
  while (!vedQuit) {
    uint32_t s = vedSeq.load();
    if (s == seen) { Sleep(20); continue; }
    seen = s;
    std::wstring path;
    double t = 0;
    {
      std::lock_guard<std::mutex> l(vedMtx);
      path = vedReqPath;
      t = vedReqT;
    }
    if (path.empty()) continue;
    if (path != d.path && !ved_dec_open(d, path)) continue;
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!ved_dec_frame(d, t, px, w, h)) continue;
    {
      std::lock_guard<std::mutex> l(vedMtx);
      vedPix.swap(px);
      vedPixW = w; vedPixH = h;
      vedGen++;
    }
  }
  ved_dec_close(d);
}

static void ved_request(double t) {
  {
    std::lock_guard<std::mutex> l(vedMtx);
    vedReqPath = ved.path;
    vedReqT = std::max(0.0, t);
  }
  vedSeq++;
}

// Source fractions <-> display fractions, following the rotate/flip the export will apply.
static void ved_fwd_frac(double u, double v, double& du, double& dv) {
  switch (ved.rot & 3) {
    case 1: du = 1 - v; dv = u; break;
    case 2: du = 1 - u; dv = 1 - v; break;
    case 3: du = v; dv = 1 - u; break;
    default: du = u; dv = v; break;
  }
  if (ved.flipH) du = 1 - du;
  if (ved.flipV) dv = 1 - dv;
}

static void ved_inv_frac(double du, double dv, double& u, double& v) {
  if (ved.flipH) du = 1 - du;
  if (ved.flipV) dv = 1 - dv;
  switch (ved.rot & 3) {
    case 1: u = dv; v = 1 - du; break;
    case 2: u = 1 - du; v = 1 - dv; break;
    case 3: u = 1 - dv; v = du; break;
    default: u = du; v = dv; break;
  }
}

struct VideoEditorLayout {
  RECT header, preview, side, bar, hint;
  RECT chipRot[4], chipAspect[5], chipMute;
  RECT label[2], track[2], value[2];
  RECT previewBtn, inBtn, outBtn, resetBtn, exportBtn, closeBtn;
};

static VideoEditorLayout ved_layout(int W, int H) {
  int pad = px(16);
  VideoEditorLayout L{};
  L.header = {pad, px(12), W - pad, px(34)};
  int bottom = px(104);
  int sideW = px(276);
  L.preview = {pad, px(44), W - pad - sideW, std::max(px(200), H - bottom)};
  L.side = {W - pad - sideW + px(16), px(44), W - pad, std::max(px(200), H - bottom)};
  int y = H - bottom + px(10);
  L.bar = {pad, y, W - pad, y + px(34)};
  y += px(44);
  L.previewBtn = {pad, y, pad + px(92), y + px(30)};
  L.inBtn = {pad + px(98), y, pad + px(152), y + px(30)};
  L.outBtn = {pad + px(158), y, pad + px(212), y + px(30)};
  L.resetBtn = {pad + px(222), y, pad + px(300), y + px(30)};
  L.exportBtn = {W - pad - px(132), y, W - pad, y + px(30)};
  L.closeBtn = {L.exportBtn.left - px(102), y, L.exportBtn.left - px(8), y + px(30)};
  L.hint = {pad + px(308), y + px(7), L.closeBtn.left - px(12), y + px(28)};

  int x0 = L.side.left, x1 = L.side.right;
  int cw = (x1 - x0 - px(8)) / 2;
  int cy = L.side.top + px(4);
  cy += px(26);  // caption row
  L.chipRot[0] = {x0, cy, x0 + cw, cy + px(28)};
  L.chipRot[1] = {x1 - cw, cy, x1, cy + px(28)};
  cy += px(34);
  L.chipRot[2] = {x0, cy, x0 + cw, cy + px(28)};
  L.chipRot[3] = {x1 - cw, cy, x1, cy + px(28)};
  cy += px(46);
  cy += px(26);  // caption row
  L.chipAspect[0] = {x0, cy, x0 + cw, cy + px(26)};
  L.chipAspect[1] = {x1 - cw, cy, x1, cy + px(26)};
  cy += px(32);
  L.chipAspect[2] = {x0, cy, x0 + cw, cy + px(26)};
  L.chipAspect[3] = {x1 - cw, cy, x1, cy + px(26)};
  cy += px(32);
  L.chipAspect[4] = {x0, cy, x0 + cw, cy + px(26)};
  cy += px(46);
  for (int i = 0; i < 2; ++i) {
    L.label[i] = {x0, cy, x0 + px(52), cy + px(22)};
    L.track[i] = {x0 + px(56), cy + px(1), x1 - px(62), cy + px(21)};
    L.value[i] = {x1 - px(58), cy, x1, cy + px(22)};
    cy += px(32);
  }
  cy += px(8);
  L.chipMute = {x0, cy, x0 + cw, cy + px(26)};
  return L;
}

struct VedView {
  float cx = 0, cy = 0, bw = 1, bh = 1;
  Gdiplus::RectF quad{};
};

static VedView ved_view(const RECT& preview) {
  VedView v;
  RECT pr = preview;
  InflateRect(&pr, -px(10), -px(10));
  double aw = ved.srcW > 0 ? ved.srcW : 16, ah = ved.srcH > 0 ? ved.srcH : 9;
  bool swap = (ved.rot & 1) != 0;
  double dw = swap ? ah : aw, dh = swap ? aw : ah;
  float scale = (float)std::min((pr.right - pr.left) / dw, (pr.bottom - pr.top) / dh);
  v.bw = (float)(aw * scale);
  v.bh = (float)(ah * scale);
  v.cx = (pr.left + pr.right) * 0.5f;
  v.cy = (pr.top + pr.bottom) * 0.5f;
  float qw = swap ? v.bh : v.bw, qh = swap ? v.bw : v.bh;
  v.quad = Gdiplus::RectF(v.cx - qw * 0.5f, v.cy - qh * 0.5f, qw, qh);
  return v;
}

static void ved_to_screen(const VedView& v, double u, double dv, float& x, float& y) {
  double rx = (u - 0.5) * v.bw, ry = (dv - 0.5) * v.bh;
  for (int k = 0; k < (ved.rot & 3); ++k) { double t = rx; rx = -ry; ry = t; }
  if (ved.flipH) rx = -rx;
  if (ved.flipV) ry = -ry;
  x = (float)(v.cx + rx);
  y = (float)(v.cy + ry);
}

static void ved_to_source(const VedView& v, float x, float y, double& u, double& dv) {
  double rx = x - v.cx, ry = y - v.cy;
  if (ved.flipH) rx = -rx;
  if (ved.flipV) ry = -ry;
  for (int k = 0; k < (ved.rot & 3); ++k) { double t = rx; rx = ry; ry = -t; }
  u = rx / std::max(1.f, v.bw) + 0.5;
  dv = ry / std::max(1.f, v.bh) + 0.5;
}

static void ved_crop_rect(const VedView& v, Gdiplus::RectF& r) {
  float xs[4], ys[4];
  ved_to_screen(v, ved.cu0, ved.cv0, xs[0], ys[0]);
  ved_to_screen(v, ved.cu1, ved.cv0, xs[1], ys[1]);
  ved_to_screen(v, ved.cu1, ved.cv1, xs[2], ys[2]);
  ved_to_screen(v, ved.cu0, ved.cv1, xs[3], ys[3]);
  float l = xs[0], t = ys[0], rr = xs[0], b = ys[0];
  for (int i = 1; i < 4; ++i) {
    l = std::min(l, xs[i]); rr = std::max(rr, xs[i]);
    t = std::min(t, ys[i]); b = std::max(b, ys[i]);
  }
  r = Gdiplus::RectF(l, t, rr - l, b - t);
}

static void ved_set_aspect(int i) {
  static const double ratios[5] = {0, 16.0 / 9, 9.0 / 16, 1, 4.0 / 3};
  ved.aspect = i;
  double a = ratios[std::clamp(i, 0, 4)];
  bool swap = (ved.rot & 1) != 0;
  double dw = swap ? ved.srcH : ved.srcW, dh = swap ? ved.srcW : ved.srcH;
  if (a <= 0 || dw <= 0 || dh <= 0) {
    ved.cu0 = ved.cv0 = 0; ved.cu1 = ved.cv1 = 1;
    return;
  }
  double w = dw, h = dw / a;
  if (h > dh) { h = dh; w = dh * a; }
  double dl = (1 - w / dw) * 0.5, dt = (1 - h / dh) * 0.5;
  double us[4], vs[4];
  ved_inv_frac(dl, dt, us[0], vs[0]);
  ved_inv_frac(dl + w / dw, dt, us[1], vs[1]);
  ved_inv_frac(dl + w / dw, dt + h / dh, us[2], vs[2]);
  ved_inv_frac(dl, dt + h / dh, us[3], vs[3]);
  ved.cu0 = std::min({us[0], us[1], us[2], us[3]});
  ved.cu1 = std::max({us[0], us[1], us[2], us[3]});
  ved.cv0 = std::min({vs[0], vs[1], vs[2], vs[3]});
  ved.cv1 = std::max({vs[0], vs[1], vs[2], vs[3]});
}

static int ved_hit(const VideoEditorLayout& L, POINT p) {
  if (PtInRect(&L.previewBtn, p)) return 10;
  if (PtInRect(&L.inBtn, p)) return 11;
  if (PtInRect(&L.outBtn, p)) return 12;
  if (PtInRect(&L.resetBtn, p)) return 13;
  if (PtInRect(&L.exportBtn, p)) return 14;
  if (PtInRect(&L.closeBtn, p)) return 15;
  for (int i = 0; i < 4; ++i) if (PtInRect(&L.chipRot[i], p)) return 20 + i;
  for (int i = 0; i < 5; ++i) if (PtInRect(&L.chipAspect[i], p)) return 30 + i;
  if (PtInRect(&L.chipMute, p)) return 40;
  for (int i = 0; i < 2; ++i) if (PtInRect(&L.track[i], p)) return 200 + i;
  if (PtInRect(&L.bar, p)) return 50;
  return -1;
}

static double ved_time_at(const RECT& bar, int x) {
  if (ved.duration <= 0) return 0;
  double t = (x - bar.left) / (double)std::max(1, (int)(bar.right - bar.left)) * ved.duration;
  return std::clamp(t, 0.0, ved.duration);
}

static int ved_x_at(const RECT& bar, double t) {
  if (ved.duration <= 0) return bar.left;
  return bar.left + (int)std::lround((bar.right - bar.left) * std::clamp(t / ved.duration, 0.0, 1.0));
}

static void ved_paint(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT rc;
  GetClientRect(h, &rc);
  int W = rc.right, H = rc.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(vedCanvas, dc, W, H)) { EndPaint(h, &ps); return; }
  VideoEditorLayout L = ved_layout(W, H);
  const ChromeFonts& f = chrome_fonts();
  if (vedSeenGen != vedGen.load()) {
    std::lock_guard<std::mutex> l(vedMtx);
    vedLocal = vedPix;
    vedLocalW = vedPixW;
    vedLocalH = vedPixH;
    vedSeenGen = vedGen.load();
  }
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)vedCanvas.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(gp(C_BG));

    std::filesystem::path src(ved.path);
    draw_text(g, src.filename().wstring(), f.brand, rectf(L.header), gp(C_TEXT), Gdiplus::StringAlignmentNear);
    if (ved.srcW > 0) {
      wchar_t meta[160];
      swprintf(meta, 160, L"%d\u00D7%d \u00B7 %.2f fps \u00B7 %s", ved.srcW, ved.srcH, ved.fps,
               aed_clock(ved.duration).c_str());
      draw_text(g, meta, f.monoSmall, rectf(L.header), gp(C_MUTED), Gdiplus::StringAlignmentFar);
    }

    fill_round(g, rectf(L.preview), px(10), gp(C_PANEL));
    stroke_round(g, rectf(L.preview), px(10), gp(C_BORDER), 1);

    VedView v = ved_view(L.preview);
    if (vedLocalW > 0 && !vedLocal.empty()) {
      Gdiplus::Bitmap img(vedLocalW, vedLocalH, vedLocalW * 4, PixelFormat32bppPARGB, vedLocal.data());
      Gdiplus::Matrix m;
      m.Translate(v.cx, v.cy, Gdiplus::MatrixOrderAppend);
      m.Scale(ved.flipH ? -1.f : 1.f, ved.flipV ? -1.f : 1.f, Gdiplus::MatrixOrderPrepend);
      m.Rotate((Gdiplus::REAL)(90 * (ved.rot & 3)), Gdiplus::MatrixOrderPrepend);
      g.SetTransform(&m);
      g.DrawImage(&img, Gdiplus::RectF(-v.bw * 0.5f, -v.bh * 0.5f, v.bw, v.bh));
      g.ResetTransform();
    } else {
      draw_text(g, L"Decoding preview...", f.text, rectf(L.preview), gp(C_DIM), Gdiplus::StringAlignmentCenter);
    }

    if (ved.cropMode && vedLocalW > 0) {
      Gdiplus::RectF cr;
      ved_crop_rect(v, cr);
      Gdiplus::GraphicsPath shade;
      shade.AddRectangle(v.quad);
      shade.AddRectangle(cr);
      shade.SetFillMode(Gdiplus::FillModeAlternate);
      Gdiplus::SolidBrush dark(Gdiplus::Color(150, 0, 0, 0));
      g.FillPath(&dark, &shade);
      Gdiplus::Pen edge(gp(C_GRAD), std::max(1.f, (float)px(1.5f)));
      g.DrawRectangle(&edge, cr);
      Gdiplus::SolidBrush knob(gp(C_GRAD));
      float hs = px(5);
      for (int i = 0; i < 4; ++i) {
        float kx = (i == 1 || i == 2) ? cr.GetRight() : cr.X;
        float ky = (i >= 2) ? cr.GetBottom() : cr.Y;
        g.FillRectangle(&knob, kx - hs / 2, ky - hs / 2, hs, hs);
      }
      // rule of thirds inside the crop
      Gdiplus::Pen thin(gp(C_TEXT, 60), 1);
      for (int i = 1; i < 3; ++i) {
        g.DrawLine(&thin, cr.X + cr.Width * i / 3, cr.Y, cr.X + cr.Width * i / 3, cr.GetBottom());
        g.DrawLine(&thin, cr.X, cr.Y + cr.Height * i / 3, cr.GetRight(), cr.Y + cr.Height * i / 3);
      }
    }

    // side panel
    fill_round(g, rectf(L.side), px(10), gp(C_PANEL));
    stroke_round(g, rectf(L.side), px(10), gp(C_BORDER), 1);
    auto caption = [&](int y, const wchar_t* s) {
      draw_text(g, s, f.monoSmall, rectf({L.side.left + px(12), y, L.side.right - px(12), y + px(18)}),
                gp(C_DIM), Gdiplus::StringAlignmentNear);
    };
    caption(L.side.top + px(6), L"ROTATE / FLIP");
    photo_pill(g, L.chipRot[0], L"Rotate L", false, ved.active == 20 ? 2 : ved.hot == 20 ? 1 : 0);
    photo_pill(g, L.chipRot[1], L"Rotate R", false, ved.active == 21 ? 2 : ved.hot == 21 ? 1 : 0);
    photo_pill(g, L.chipRot[2], L"Flip H", ved.flipH, ved.active == 22 ? 2 : ved.hot == 22 ? 1 : 0);
    photo_pill(g, L.chipRot[3], L"Flip V", ved.flipV, ved.active == 23 ? 2 : ved.hot == 23 ? 1 : 0);
    caption(L.side.top + px(140), L"CROP");
    static const wchar_t* aspNames[5] = {L"Full", L"16:9", L"9:16", L"1:1", L"4:3"};
    for (int i = 0; i < 5; ++i)
      photo_pill(g, L.chipAspect[i], aspNames[i], ved.aspect == i && ved.cropMode,
               ved.active == 30 + i ? 2 : ved.hot == 30 + i ? 1 : 0);

    static const wchar_t* labels[2] = {L"Speed", L"Audio"};
    wchar_t values[2][24];
    swprintf(values[0], 24, L"%.0f %%", ved.speed * 100.0);
    if (ved.hasAudio) swprintf(values[1], 24, L"%+.1f dB", ved.gainDb);
    else wcscpy_s(values[1], 24, L"no audio");
    for (int i = 0; i < 2; ++i) {
      draw_text(g, labels[i], f.text, rectf(L.label[i]), gp(C_MUTED), Gdiplus::StringAlignmentNear);
      aed_slider(g, L.track[i], i == 0 ? (float)((ved.speed - 0.25) / 3.75) : (float)((ved.gainDb + 24) / 48),
                 ved.hot == 200 + i || ved.slider == i);
      draw_text(g, values[i], f.monoText, rectf(L.value[i]), gp(C_TEXT), Gdiplus::StringAlignmentFar);
    }
    photo_pill(g, L.chipMute, L"Mute audio", ved.mute && ved.hasAudio,
             ved.active == 40 ? 2 : ved.hot == 40 ? 1 : 0);

    // trim bar
    fill_round(g, rectf(L.bar), px(10), gp(C_PANEL));
    stroke_round(g, rectf(L.bar), px(10), gp(C_BORDER), 1);
    RECT track{L.bar.left + px(12), L.bar.top + px(12), L.bar.right - px(12), L.bar.bottom - px(12)};
    fill_round(g, rectf(track), px(5), gp(C_TRACK));
    if (ved.duration > 0) {
      int a = ved_x_at(track, ved.trimA), b = ved_x_at(track, ved.trimB);
      Gdiplus::RectF keep((Gdiplus::REAL)a, (Gdiplus::REAL)track.top, (Gdiplus::REAL)std::max(1, b - a),
                          (Gdiplus::REAL)(track.bottom - track.top));
      Gdiplus::LinearGradientBrush lg(keep, gp(C_GRAD), gp(C_CYAN),
                                      Gdiplus::LinearGradientModeHorizontal);
      Gdiplus::GraphicsPath path;
      round_path(path, keep, px(5));
      g.FillPath(&lg, &path);
      double pos = std::clamp(curT - tstart, 0.0, ved.duration);
      int px0 = ved_x_at(track, pos);
      Gdiplus::Pen ph(gp(C_TEXT, 210), std::max(1.f, (float)px(1.2f)));
      g.DrawLine(&ph, (float)px0, (float)track.top - px(3), (float)px0, (float)track.bottom + px(3));
      Gdiplus::SolidBrush hnd(gp(RGB(255, 255, 255)));
      for (int x : {a, b}) g.FillRectangle(&hnd, x - px(1), track.top - px(4), px(3), track.bottom - track.top + px(8));
      wchar_t tl[64];
      swprintf(tl, 64, L"%s  \u2192  %s   (%.2f s)", aed_clock_ms(ved.trimA).c_str(),
               aed_clock_ms(ved.trimB).c_str(), ved.trimB - ved.trimA);
      draw_text(g, tl, f.monoSmall, rectf({track.left + px(4), track.top - px(20), track.right, track.top}),
                gp(C_MUTED), Gdiplus::StringAlignmentFar);
    }

    photo_pill(g, L.previewBtn, L"Preview", vedPreviewing, ved.active == 10 ? 2 : ved.hot == 10 ? 1 : 0);
    photo_pill(g, L.inBtn, L"Set In", false, ved.active == 11 ? 2 : ved.hot == 11 ? 1 : 0);
    photo_pill(g, L.outBtn, L"Set Out", false, ved.active == 12 ? 2 : ved.hot == 12 ? 1 : 0);
    photo_pill(g, L.resetBtn, L"Reset", false, ved.active == 13 ? 2 : ved.hot == 13 ? 1 : 0);
    bool canExport = ved.srcW > 0 && ved.trimB - ved.trimA > 0.05;
    photo_pill(g, L.exportBtn, L"Export...", canExport, ved.active == 14 ? 2 : ved.hot == 14 ? 1 : 0);
    photo_pill(g, L.closeBtn, L"Close", false, ved.active == 15 ? 2 : ved.hot == 15 ? 1 : 0);
    draw_text(g, L"Drag on the preview to crop \u00B7 preview loops the trim range \u00B7 export re-encodes with ffmpeg",
              f.monoSmall, rectf(L.hint), gp(C_MUTED), Gdiplus::StringAlignmentNear);
  }
  BitBlt(dc, 0, 0, W, H, vedCanvas.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static void ved_preview_stop() {
  if (!vedPreviewing) return;
  vedPreviewing = false;
  if (!fmt) return;
  set_pause(true);
  set_speed(vedSavedSpeed);
  abA = vedSavedA; abB = vedSavedB; abLoopActive = vedSavedLoop;
}

static void ved_sync_loop() {
  if (!vedPreviewing) return;
  abA = tstart + ved.trimA;
  abB = tstart + ved.trimB;
  abLoopActive = abB > abA + 0.05;
}

static void ved_toggle_preview() {
  if (ved.srcW <= 0 || !fmt) return;
  if (vedPreviewing) { ved_preview_stop(); InvalidateRect(hVideoEditor, nullptr, FALSE); return; }
  vedSavedSpeed = playSpeed; vedSavedA = abA; vedSavedB = abB; vedSavedLoop = abLoopActive;
  vedPreviewing = true;
  ved_sync_loop();
  set_speed(std::clamp(ved.speed, 0.25, 4.0));
  seek_to(abA, 0, true);
  set_pause(false);
  InvalidateRect(hVideoEditor, nullptr, FALSE);
}

static void ved_set_slider(int i, int x, const RECT& track) {
  float t = std::clamp((x - track.left) / (float)std::max(1, (int)(track.right - track.left)), 0.f, 1.f);
  if (i == 0) { ved.speed = 0.25 + t * 3.75; if (vedPreviewing) set_speed(ved.speed); }
  else ved.gainDb = -24.0 + t * 48.0;
}

static void ved_crop_start(HWND h, POINT p) {
  RECT rc;
  GetClientRect(h, &rc);
  VideoEditorLayout L = ved_layout(rc.right, rc.bottom);
  VedView v = ved_view(L.preview);
  double u = 0, dv = 0;
  ved_to_source(v, (float)p.x, (float)p.y, u, dv);
  double us[4] = {ved.cu0, ved.cu1, ved.cu1, ved.cu0};
  double vs[4] = {ved.cv0, ved.cv0, ved.cv1, ved.cv1};
  int best = -1;
  double bestD = px(11) * px(11);
  for (int i = 0; i < 4; ++i) {
    float sx, sy;
    ved_to_screen(v, us[i], vs[i], sx, sy);
    double d = (sx - p.x) * (sx - p.x) + (sy - p.y) * (sy - p.y);
    if (d < bestD) { bestD = d; best = i; }
  }
  bool inside = u > std::min(ved.cu0, ved.cu1) && u < std::max(ved.cu0, ved.cu1) &&
                dv > std::min(ved.cv0, ved.cv1) && dv < std::max(ved.cv0, ved.cv1) &&
                (std::max(ved.cu0, ved.cu1) - std::min(ved.cu0, ved.cu1)) < 0.995 &&
                (std::max(ved.cv0, ved.cv1) - std::min(ved.cv0, ved.cv1)) < 0.995;
  if (best >= 0) { ved.drag = 2; ved.dragCorner = best; }
  else if (inside) {
    ved.drag = 3;
    ved.anchorU = u; ved.anchorV = dv;
    ved.dragU0 = ved.cu0; ved.dragV0 = ved.cv0; ved.dragU1 = ved.cu1; ved.dragV1 = ved.cv1;
  } else {
    ved.drag = 1;
    ved.anchorU = u; ved.anchorV = dv;
    ved.cu0 = ved.cu1 = std::clamp(u, 0.0, 1.0);
    ved.cv0 = ved.cv1 = std::clamp(dv, 0.0, 1.0);
    ved.aspect = 0;
  }
  SetCapture(h);
}

static void ved_crop_move(HWND h, POINT p) {
  RECT rc;
  GetClientRect(h, &rc);
  VideoEditorLayout L = ved_layout(rc.right, rc.bottom);
  VedView v = ved_view(L.preview);
  double u = 0, dv = 0;
  ved_to_source(v, (float)p.x, (float)p.y, u, dv);
  u = std::clamp(u, 0.0, 1.0);
  dv = std::clamp(dv, 0.0, 1.0);
  double minU = std::min(0.02, 6.0 / std::max(1, ved.srcW));
  double minV = std::min(0.02, 6.0 / std::max(1, ved.srcH));
  switch (ved.drag) {
    case 1:  // new box
      ved.cu0 = std::min(ved.anchorU, u); ved.cu1 = std::max(ved.anchorU, u);
      ved.cv0 = std::min(ved.anchorV, dv); ved.cv1 = std::max(ved.anchorV, dv);
      break;
    case 2:  // resize one corner
      switch (ved.dragCorner) {
        case 0: ved.cu0 = std::clamp(u, 0.0, ved.cu1 - minU); ved.cv0 = std::clamp(dv, 0.0, ved.cv1 - minV); break;
        case 1: ved.cu1 = std::clamp(u, ved.cu0 + minU, 1.0); ved.cv0 = std::clamp(dv, 0.0, ved.cv1 - minV); break;
        case 2: ved.cu1 = std::clamp(u, ved.cu0 + minU, 1.0); ved.cv1 = std::clamp(dv, ved.cv0 + minV, 1.0); break;
        default: ved.cu0 = std::clamp(u, 0.0, ved.cu1 - minU); ved.cv1 = std::clamp(dv, ved.cv0 + minV, 1.0); break;
      }
      ved.aspect = 0;
      break;
    case 3: {  // move the box
      double du = u - ved.anchorU, dvv = dv - ved.anchorV;
      double w = ved.dragU1 - ved.dragU0, hh = ved.dragV1 - ved.dragV0;
      double u0 = std::clamp(ved.dragU0 + du, 0.0, 1.0 - w);
      double v0 = std::clamp(ved.dragV0 + dvv, 0.0, 1.0 - hh);
      ved.cu0 = u0; ved.cu1 = u0 + w;
      ved.cv0 = v0; ved.cv1 = v0 + hh;
      break;
    }
    default: break;
  }
}

static void ved_reset_edits() {
  ved.trimA = 0; ved.trimB = ved.duration;
  ved.rot = 0; ved.flipH = ved.flipV = false;
  ved.cu0 = ved.cv0 = 0; ved.cu1 = ved.cv1 = 1;
  ved.cropMode = false; ved.aspect = 0;
  ved.speed = 1; ved.gainDb = 0; ved.mute = false;
  ved_sync_loop();
  if (vedPreviewing) set_speed(1.0);
  InvalidateRect(hVideoEditor, nullptr, TRUE);
}

static int ved_even(double v, int lo, int hi) {
  int n = (int)std::lround(v);
  n &= ~1;
  return std::clamp(n, lo, hi);
}

static std::wstring atempo_chain(double s) {
  if (std::fabs(s - 1.0) < 0.001) return L"";
  std::wstring out;
  double v = s;
  while (v > 2.0 + 1e-6) { out += L",atempo=2.0"; v /= 2.0; }
  while (v < 0.5 - 1e-6) { out += L",atempo=0.5"; v *= 2.0; }
  out += L",atempo=" + af_num(v);
  return out;
}

static void ved_export() {
  if (ved.srcW <= 0) return;
  double len = std::max(0.1, ved.trimB - ved.trimA);
  std::filesystem::path src(ved.path);
  std::wstring def = (src.parent_path() / (src.stem().wstring() + L"_edited.mp4")).wstring();
  wchar_t file[32768]{};
  wcsncpy_s(file, def.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hVideoEditor;
  o.lpstrFile = file; o.nMaxFile = 32768;
  o.lpstrFilter = L"MP4 video\0*.mp4\0Matroska video\0*.mkv\0All files\0*.*\0";
  o.nFilterIndex = 1;
  o.lpstrDefExt = L"mp4";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
  if (!GetSaveFileNameW(&o)) return;
  std::wstring output = file;
  std::wstring ext = std::filesystem::path(output).extension().wstring();
  for (auto& ch : ext) ch = (wchar_t)std::towlower(ch);

  int sx = (int)std::lround(ved.cu0 * ved.srcW), sy = (int)std::lround(ved.cv0 * ved.srcH);
  int cw = ved_even((ved.cu1 - ved.cu0) * ved.srcW, 2, ved.srcW);
  int ch = ved_even((ved.cv1 - ved.cv0) * ved.srcH, 2, ved.srcH);
  sx = std::clamp(sx & ~1, 0, std::max(0, ved.srcW - cw));
  sy = std::clamp(sy & ~1, 0, std::max(0, ved.srcH - ch));

  std::wstring vf;
  if (cw < ved.srcW || ch < ved.srcH || sx > 0 || sy > 0)
    vf = L"crop=" + std::to_wstring(cw) + L":" + std::to_wstring(ch) + L":" + std::to_wstring(sx) + L":" +
         std::to_wstring(sy);
  auto add = [&](const std::wstring& s) { vf += (vf.empty() ? L"" : L",") + s; };
  switch (ved.rot & 3) {
    case 1: add(L"transpose=1"); break;
    case 2: add(L"transpose=1,transpose=1"); break;
    case 3: add(L"transpose=2"); break;
    default: break;
  }
  if (ved.flipH) add(L"hflip");
  if (ved.flipV) add(L"vflip");
  if (std::fabs(ved.speed - 1.0) > 0.001) add(L"setpts=PTS/" + af_num(ved.speed));

  std::wstring af;
  if (ved.hasAudio && !ved.mute) {
    af = atempo_chain(ved.speed);
    if (std::fabs(ved.gainDb) > 0.05) af += L",volume=" + af_num(ved.gainDb) + L"dB";
    if (!af.empty() && af[0] == L',') af.erase(0, 1);
  }
  std::wstring args = L"-y -hide_banner -loglevel error -ss " + af_num(ved.trimA) + L" -t " + af_num(len) +
                      L" -i " + quote_arg(ved.path) + L" -map 0:v:0";
  args += ved.hasAudio ? L" -map 0:a:0" : L"";
  args += L" -vf " + quote_arg(vf.empty() ? L"null" : vf);
  if (ved.hasAudio && !ved.mute) {
    if (!af.empty()) args += L" -af " + quote_arg(af);
    args += L" -c:a aac -b:a 192k";
  } else {
    args += L" -an";
  }
  args += L" -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p";
  if (ext == L".mp4") args += L" -movflags +faststart";
  args += L" " + quote_arg(output);
  start_ffmpeg_job(L"Video Export", args, output, false);
}

static void ved_click(HWND h, POINT p) {
  RECT rc;
  GetClientRect(h, &rc);
  VideoEditorLayout L = ved_layout(rc.right, rc.bottom);
  int hit = ved_hit(L, p);
  ved.active = hit;
  if (hit == 10) ved_toggle_preview();
  else if (hit == 11) {
    double t = std::clamp(curT - tstart, 0.0, ved.duration);
    ved.trimA = std::min(t, ved.trimB - 0.05);
    ved_sync_loop();
  } else if (hit == 12) {
    double t = std::clamp(curT - tstart, 0.0, ved.duration);
    ved.trimB = std::max(t, ved.trimA + 0.05);
    ved_sync_loop();
  } else if (hit == 13) ved_reset_edits();
  else if (hit == 14) { if (ved.srcW > 0) ved_export(); }
  else if (hit == 15) DestroyWindow(h);
  else if (hit >= 20 && hit < 24) {
    int i = hit - 20;
    if (i == 0) ved.rot = (ved.rot + 3) & 3;
    else if (i == 1) ved.rot = (ved.rot + 1) & 3;
    else if (i == 2) ved.flipH = !ved.flipH;
    else ved.flipV = !ved.flipV;
    if (ved.aspect > 0) ved_set_aspect(ved.aspect);
  } else if (hit >= 30 && hit < 35) {
    ved.cropMode = true;
    ved_set_aspect(hit - 30);
  } else if (hit == 40) {
    ved.mute = !ved.mute;
  } else if (hit >= 200) {
    ved.slider = hit - 200;
    ved_set_slider(ved.slider, p.x, L.track[ved.slider]);
    SetCapture(h);
  } else if (hit == 50 && ved.duration > 0) {
    ved.drag = 10;
    double t = ved_time_at(L.bar, p.x);
    if (std::abs(p.x - ved_x_at(L.bar, ved.trimA)) <= px(6)) ved.drag = 11;
    else if (std::abs(p.x - ved_x_at(L.bar, ved.trimB)) <= px(6)) ved.drag = 12;
    else if (fmt) seek_to(tstart + t, 0, true);
    SetCapture(h);
  } else if (ved.cropMode && ved.srcW > 0 && PtInRect(&L.preview, p)) {
    ved_crop_start(h, p);
  }
  InvalidateRect(h, nullptr, FALSE);
}

LRESULT CALLBACK vedproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      init_dialog(h);
      SetTimer(h, 1, 33, nullptr);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize = {px(980), px(640)};
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ved_paint(h); return 0;
    case WM_SIZE: InvalidateRect(h, nullptr, TRUE); return 0;
    case WM_TIMER: {
      if (w != 1) return 0;
      static double next = 0;
      static double lastPos = -1;
      static uint32_t lastGen = 0;
      if (now() >= next) {
        next = now() + 0.2;
        double pos = std::max(0.0, curT - tstart);
        if (vedPixW == 0 || std::fabs(pos - lastPos) > 0.04) {
          lastPos = pos;
          ved_request(pos);
        }
      }
      if (!paused || vedSeenGen != lastGen || lastGen != vedGen.load()) InvalidateRect(h, nullptr, FALSE);
      lastGen = vedGen.load();
      return 0;
    }
    case WM_SETCURSOR: {
      if (LOWORD(l) != HTCLIENT) break;
      RECT rc;
      GetClientRect(h, &rc);
      VideoEditorLayout L = ved_layout(rc.right, rc.bottom);
      POINT p;
      GetCursorPos(&p);
      ScreenToClient(h, &p);
      LPCWSTR cur = (LPCWSTR)IDC_ARROW;
      int hit = ved_hit(L, p);
      if (hit >= 0) cur = (LPCWSTR)IDC_HAND;
      else if (ved.cropMode && ved.srcW > 0 && PtInRect(&L.preview, p)) cur = (LPCWSTR)IDC_CROSS;
      SetCursor(LoadCursorW(nullptr, cur));
      return TRUE;
    }
    case WM_MOUSEMOVE: {
      RECT rc;
      GetClientRect(h, &rc);
      VideoEditorLayout L = ved_layout(rc.right, rc.bottom);
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      if (ved.drag && ved.drag != 10 && ved.drag != 11 && ved.drag != 12) {
        ved_crop_move(h, p);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      if (ved.drag == 10 || ved.drag == 11 || ved.drag == 12) {
        double t = ved_time_at(L.bar, p.x);
        if (ved.drag == 10) { if (fmt) seek_to(tstart + t, 0, true); }
        else if (ved.drag == 11) ved.trimA = std::clamp(t, 0.0, ved.trimB - 0.05), ved_sync_loop();
        else ved.trimB = std::clamp(t, ved.trimA + 0.05, ved.duration), ved_sync_loop();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      if (ved.slider >= 0) {
        ved_set_slider(ved.slider, p.x, L.track[ved.slider]);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      int hit = ved_hit(L, p);
      if (hit != ved.hot) { ved.hot = hit; InvalidateRect(h, nullptr, FALSE); }
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(h);
      ved_click(h, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
      return 0;
    case WM_LBUTTONUP:
      if (ved.drag) {
        if (ved.drag == 1) {
          double w = std::fabs(ved.cu1 - ved.cu0), hh = std::fabs(ved.cv1 - ved.cv0);
          if (w < 0.01 || hh < 0.01) { ved.cu0 = ved.cv0 = 0; ved.cu1 = ved.cv1 = 1; ved.aspect = 0; }
        }
        ved.drag = 0;
        ReleaseCapture();
        InvalidateRect(h, nullptr, FALSE);
      }
      if (ved.slider >= 0) { ved.slider = -1; ReleaseCapture(); }
      ved.active = -1;
      ved.dragCorner = -1;
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_CAPTURECHANGED:
      ved.drag = 0;
      ved.slider = -1;
      ved.active = -1;
      return 0;
    case WM_KEYDOWN:
      if (w == VK_SPACE) { ved_toggle_preview(); return 0; }
      if (w == VK_ESCAPE) { ved.cropMode = false; InvalidateRect(h, nullptr, FALSE); return 0; }
      break;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      ved_preview_stop();
      vedQuit = true;
      { std::lock_guard<std::mutex> l(vedMtx); vedReqPath.clear(); }
      vedSeq++;
      if (vedThread.joinable()) vedThread.join();
      hVideoEditor = nullptr;
      ved = VidEdit{};
      {
        std::lock_guard<std::mutex> l(vedMtx);
        vedPix.clear(); vedLocal.clear();
        vedPixW = vedPixH = vedLocalW = vedLocalH = 0;
      }
      vedSeenGen = vedGen.load();
      dib_free(vedCanvas);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_video_editor(bool crop) {
  if (hVideoEditor) {
    ShowWindow(hVideoEditor, SW_RESTORE);
    SetForegroundWindow(hVideoEditor);
    if (crop && !ved.cropMode) {
      ved.cropMode = true;
      ved.aspect = 0;
      InvalidateRect(hVideoEditor, nullptr, FALSE);
    }
    return;
  }
  if (mediaKind != MK_VIDEO || curPath.empty() || !lastf) return;
  ved = VidEdit{};
  ved.path = curPath;
  ved.cropMode = crop;
  ved.duration = dur > 0 ? dur : 0;
  ved.fps = fd > 0.001 ? 1.0 / fd : 0;
  ved.srcW = lastf->width;
  ved.srcH = lastf->height;
  ved.hasAudio = ai >= 0;
  ved.trimA = 0;
  ved.trimB = ved.duration;
  vedPixW = vedPixH = 0;
  {
    std::lock_guard<std::mutex> l(vedMtx);
    vedPix.clear(); vedLocal.clear();
    vedLocalW = vedLocalH = 0;
  }
  vedSeenGen = vedGen.load();
  RECT wa;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
  int cw = std::min(px(1180), (int)(wa.right - wa.left) - px(40));
  int ch = std::min(px(760), (int)(wa.bottom - wa.top) - px(40));
  hVideoEditor = ui::create(L"VykVideoEditor", L"VYKRON Video Editor", cw, ch, hwnd, nullptr, uiScale,
                            WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (!hVideoEditor) return;
  ShowWindow(hVideoEditor, SW_SHOW);
  vedQuit = false;
  vedThread = std::thread(ved_loop);
  ved_request(std::max(0.0, curT - tstart));
  SetForegroundWindow(hVideoEditor);
}
