#include "app.h"
// ================= custom chrome =================
// The menu strip and the transport bar are single owner-drawn windows.  GDI+ anti-aliases every
// rounded shape and icon; a cached 32-bit DIB keeps the static layers off the per-frame path.
// In fullscreen the same bar is rendered into a layered capsule so it can float above the video.

enum : int { BB_PREV = 0, BB_BACK, BB_PLAY, BB_FWD, BB_NEXT, BB_LOOP, BB_TOOL1, BB_TOOL2, BB_TOOL3, BB_TOOL4,
             BB_MUTE, BB_GEAR, BB_FS, BB_COUNT };
enum : int { HIT_NONE = -1, HIT_TL = 100, HIT_VOL = 101, HIT_DUR = 102 };

struct Anim { float v = 0, target = 0; };

void dib_free(DIB& d) {
  if (d.dc) {
    if (d.old) SelectObject(d.dc, d.old);
    DeleteDC(d.dc);
  }
  if (d.bmp) DeleteObject(d.bmp);
  d = DIB{};
}

bool dib_ready(DIB& d, HDC ref, int w, int h) {
  if (d.bmp && d.w == w && d.h == h) return true;
  dib_free(d);
  if (w <= 0 || h <= 0) return false;
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bm = CreateDIBSection(ref, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bm || !bits) { if (bm) DeleteObject(bm); return false; }
  HDC dc = CreateCompatibleDC(ref);
  if (!dc) { DeleteObject(bm); return false; }
  d.bmp = bm; d.dc = dc; d.bits = bits; d.w = w; d.h = h;
  d.old = SelectObject(dc, bm);
  return true;
}

Gdiplus::Color gp(COLORREF c, int a) {
  return Gdiplus::Color((BYTE)std::clamp(a, 0, 255), GetRValue(c), GetGValue(c), GetBValue(c));
}

Gdiplus::RectF rectf(const RECT& r) {
  return Gdiplus::RectF((Gdiplus::REAL)r.left, (Gdiplus::REAL)r.top,
                        (Gdiplus::REAL)(r.right - r.left), (Gdiplus::REAL)(r.bottom - r.top));
}

bool rect_empty(const RECT& r) { return r.right <= r.left || r.bottom <= r.top; }

void round_path(Gdiplus::GraphicsPath& p, const Gdiplus::RectF& r, float rad) {
  if (rad <= 0.01f || r.Width <= 0 || r.Height <= 0) { p.AddRectangle(r); return; }
  float d = std::min(rad * 2, std::min(r.Width, r.Height));
  p.AddArc(r.X, r.Y, d, d, 180, 90);
  p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
  p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
  p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
  p.CloseFigure();
}

void fill_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c) {
  Gdiplus::GraphicsPath p;
  round_path(p, r, rad);
  Gdiplus::SolidBrush b(c);
  g.FillPath(&b, &p);
}

void stroke_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c,
                         float width) {
  Gdiplus::GraphicsPath p;
  round_path(p, r, rad);
  Gdiplus::Pen pen(c, width);
  g.DrawPath(&pen, &p);
}
static double gChromeFontScale = -1;

ChromeFonts& chrome_fonts() {
  if (!gChromeFonts || std::fabs(gChromeFontScale - uiScale) > 0.001) {
    delete gChromeFonts;
    gChromeFonts = new ChromeFonts((float)uiScale);
    gChromeFontScale = uiScale;
  }
  return *gChromeFonts;
}

void draw_text(Gdiplus::Graphics& g, const std::wstring& s, const Gdiplus::Font& f,
                      const Gdiplus::RectF& r, const Gdiplus::Color& c, Gdiplus::StringAlignment align,
                      bool ellipsis) {
  Gdiplus::StringFormat sf;
  sf.SetAlignment(align);
  sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
  sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
  sf.SetTrimming(ellipsis ? Gdiplus::StringTrimmingEllipsisCharacter : Gdiplus::StringTrimmingNone);
  Gdiplus::SolidBrush b(c);
  g.DrawString(s.c_str(), (INT)s.size(), &f, r, &sf, &b);
}

struct BarColors {
  Gdiplus::Color text, muted, dim, track, buffer, border, accent;
  bool dark;
};

static BarColors bar_colors(bool capsule) {
  if (capsule)
    return {gp(RGB(0xEA, 0xF1, 0xFF)), gp(RGB(0x93, 0xA3, 0xC8)), gp(RGB(0x76, 0x86, 0xAE)),
            gp(RGB(0x1B, 0x2A, 0x55)), gp(RGB(0x2A, 0x3D, 0x73)), gp(RGB(0x1B, 0x2A, 0x55)),
            gp(C_CYAN), true};  // fullscreen capsule: always the dark navy set, it floats over video
  return {gp(C_TEXT), gp(C_MUTED), gp(C_DIM), gp(C_TRACK), gp(C_BUFFER), gp(C_BORDER), gp(C_CYAN), darkTheme};
}

enum BarIcon { BI_PREV = 0, BI_BACK, BI_PLAY, BI_FWD, BI_NEXT, BI_LOOP, BI_MUTE, BI_GEAR, BI_FS, BI_VOL,
               BI_ROTL, BI_ROTR, BI_CROP, BI_SLIDERS, BI_WAVE, BI_EXPORT };

// Contextual buttons for the per-media tools, in the transport row right after the playback controls.
static int bar_tool_count() {
  switch (mediaKind) {
    case MK_IMAGE: return 4;
    case MK_AUDIO: return 2;
    case MK_VIDEO: return 2;
    default: return 0;
  }
}

static BarIcon bar_tool_icon(int slot) {
  if (mediaKind == MK_IMAGE)
    return slot == 0 ? BI_ROTL : slot == 1 ? BI_ROTR : slot == 2 ? BI_CROP : BI_EXPORT;
  if (mediaKind == MK_AUDIO) return slot == 0 ? BI_SLIDERS : BI_WAVE;
  return slot == 0 ? BI_SLIDERS : BI_CROP;
}

static BarIcon bar_icon_for(int id) {
  switch (id) {
    case BB_PREV: return BI_PREV;
    case BB_BACK: return BI_BACK;
    case BB_PLAY: return BI_PLAY;
    case BB_FWD: return BI_FWD;
    case BB_NEXT: return BI_NEXT;
    case BB_LOOP: return BI_LOOP;
    case BB_MUTE: return (muted || vol == 0) ? BI_MUTE : BI_VOL;
    case BB_GEAR: return BI_GEAR;
    case BB_FS: return BI_FS;
    default: break;
  }
  int slot = id - BB_TOOL1;
  return slot >= 0 && slot < bar_tool_count() ? bar_tool_icon(slot) : BI_PLAY;
}

static void bar_tool_action(int slot);

// The transport uses the same line-icon set as the dialogs and the settings (ui_kit), in BarIcon order.
static void draw_icon(Gdiplus::Graphics& g, BarIcon id, const Gdiplus::RectF& box, const Gdiplus::Color& c,
                      float sw) {
  static const int kGlyph[] = {ui::G_PREV, ui::G_BACK, ui::G_PLAY, ui::G_FWD, ui::G_NEXT, ui::G_LOOP,
                               ui::G_MUTE, ui::G_GEAR, ui::G_FULLSCREEN, ui::G_VOL, ui::G_ROTL, ui::G_ROTR,
                               ui::G_CROP, ui::G_SLIDERS, ui::G_WAVE, ui::G_EXPORT};
  static_assert(sizeof kGlyph / sizeof kGlyph[0] == BI_EXPORT + 1, "one glyph per BarIcon");
  ui::glyph(g, kGlyph[id], box, c, sw);
}

static void draw_play_pause(Gdiplus::Graphics& g, const Gdiplus::RectF& box, const Gdiplus::Color& c, bool paused) {
  Gdiplus::SolidBrush b(c);
  if (paused) {
    Gdiplus::PointF tri[3] = {{box.X + box.Width * 0.12f, box.Y}, {box.X + box.Width * 0.12f, box.Y + box.Height},
                              {box.X + box.Width, box.Y + box.Height * 0.5f}};
    Gdiplus::GraphicsPath p;
    p.AddPolygon(tri, 3);
    g.FillPath(&b, &p);
  } else {
    fill_round(g, Gdiplus::RectF(box.X, box.Y, box.Width * 0.36f, box.Height), box.Width * 0.10f, c);
    fill_round(g, Gdiplus::RectF(box.X + box.Width * 0.64f, box.Y, box.Width * 0.36f, box.Height),
               box.Width * 0.10f, c);
  }
}

struct BarLayout {
  RECT tl{}, cur{}, dur{}, status{}, vol{}, pct{}, vis{};
  RECT btn[BB_COUNT]{};
  int ctlY = 0, ctlH = 0;
  bool minimal = false, showStatus = false, showVol = true, showGear = true, showVis = false, capsule = false;
};

static BarLayout bar_layout(int W, int H, bool capsule) {
  BarLayout L;
  L.capsule = capsule;
  L.minimal = !capsule && (compactMode || vyk::b("ui.minimal"));
  L.showStatus = !capsule && status_shown();
  L.showVol = !L.minimal && !vyk::b("ui.hideVolume");
  L.showGear = !L.minimal && !vyk::b("ui.hideSettings");
  L.showVis = !L.minimal && audioVisualization && !vyk::b("ui.hideVisualizer");
  bool showTime = !L.minimal && !vyk::b("ui.hideTime");
  int pad = px(capsule ? 14 : 14);
  int top = px(capsule ? 8 : 6);
  if (mediaKind == MK_IMAGE) {  // a still needs no timeline, clock or volume: just browsing
    L.minimal = false;
    L.showVol = L.showVis = false;
    L.showGear = !vyk::b("ui.hideSettings");
    int cy = (H - (L.showStatus ? px(20) : 0)) / 2;
    int bs = px(36);
    L.btn[BB_PREV] = {pad, cy - bs / 2, pad + bs, cy + bs / 2};
    L.btn[BB_NEXT] = {pad + bs + px(6), cy - bs / 2, pad + bs * 2 + px(6), cy + bs / 2};
    int rx = W - pad;
    auto rput = [&](int id, int w, int h) {
      rx -= w;
      L.btn[id] = {rx, cy - h / 2, rx + w, cy + h / 2};
      rx -= px(4);
    };
    rput(BB_FS, bs, bs);
    if (L.showGear) rput(BB_GEAR, bs, bs);
    if (L.showStatus) L.status = {pad, H - px(20), W - pad, H};
    int tools = capsule ? 0 : bar_tool_count();
    int tx = L.btn[BB_NEXT].right + px(10);
    for (int i = 0; i < tools; ++i) {
      L.btn[BB_TOOL1 + i] = {tx, cy - bs / 2, tx + bs, cy + bs / 2};
      tx += bs + px(2);
    }
    return L;
  }
  int tlH = px(22);
  int timeW = showTime ? px(58) : 0;
  if (showTime) {
    L.cur = {pad, top, pad + timeW, top + tlH};
    L.dur = {W - pad - timeW, top, W - pad, top + tlH};
    L.tl = {pad + timeW + px(10), top + px(3), W - pad - timeW - px(10), top + tlH - px(3)};
  } else {
    L.tl = {pad, top + px(3), W - pad, top + tlH - px(3)};
  }
  L.ctlY = top + tlH;
  L.ctlH = px(capsule ? 44 : 48);
  int cy = L.ctlY + L.ctlH / 2;
  int bs = px(34), ps = px(40);
  int x = pad;
  auto put = [&](int id, int w, int h) {
    L.btn[id] = {x, cy - h / 2, x + w, cy + h / 2};
    x += w + px(2);
  };
  if (!L.minimal) { put(BB_PREV, bs, bs); put(BB_BACK, bs, bs); }
  else put(BB_BACK, bs, bs);
  x += px(4);
  put(BB_PLAY, ps, ps);
  x += px(4);
  put(BB_FWD, bs, bs);
  if (!L.minimal) { put(BB_NEXT, bs, bs); put(BB_LOOP, bs, bs); }
  int tools = capsule ? 0 : bar_tool_count();
  if (tools > 0) {
    x += px(8);
    for (int i = 0; i < tools; ++i) put(BB_TOOL1 + i, bs, bs);
  }

  int rx = W - pad;
  auto rput = [&](int id, int w, int h) {
    rx -= w;
    L.btn[id] = {rx, cy - h / 2, rx + w, cy + h / 2};
    rx -= px(2);
  };
  rput(BB_FS, bs, bs);
  if (L.showGear) rput(BB_GEAR, bs, bs);
  if (L.showVol) {
    rx -= px(6);
    int vw = px(90);
    rx -= vw;
    L.vol = {rx, cy - px(10), rx + vw, cy + px(10)};
    rx -= px(6);
    int pw = px(38);
    rx -= pw;
    L.pct = {rx, cy - px(10), rx + pw, cy + px(10)};
    rx -= px(6);
    rput(BB_MUTE, bs, bs);
  }
  if (L.showVis) {
    int vw = px(132), vh = px(24);
    RECT vr{W / 2 - vw / 2, cy - vh / 2, W / 2 + vw / 2, cy + vh / 2};
    int leftEdge = L.btn[L.minimal ? BB_FWD : BB_LOOP].right;
    if (tools > 0) leftEdge = L.btn[BB_TOOL1 + tools - 1].right;
    int rightEdge = L.showVol ? L.btn[BB_MUTE].left : L.btn[BB_FS].left;
    if (vr.left > leftEdge + px(16) && vr.right < rightEdge - px(16)) L.vis = vr;
  }
  if (L.showStatus) L.status = {pad, H - px(20), W - pad, H};
  return L;
}

static int bar_hit(const BarLayout& L, POINT p) {
  if (!rect_empty(L.tl) && PtInRect(&L.tl, p)) return HIT_TL;
  for (int i = 0; i < BB_COUNT; ++i)
    if (!rect_empty(L.btn[i]) && PtInRect(&L.btn[i], p)) return i;
  if (!rect_empty(L.vol) && PtInRect(&L.vol, p)) return HIT_VOL;
  if (!rect_empty(L.dur) && PtInRect(&L.dur, p)) return HIT_DUR;
  return HIT_NONE;
}

struct BarState {
  Anim tl, vol, show;
  Anim btn[BB_COUNT];
  int hover = HIT_NONE, pressed = HIT_NONE;
  bool dragTL = false, dragVol = false;
  int hoverX = 0;
  bool timeRemaining = false;
  bool timer = false;
  bool capsule = false;
  DIB frame, base;
  bool baseDirty = true;
};

static BarState* bar_state(HWND h) { return (BarState*)GetWindowLongPtrW(h, GWLP_USERDATA); }

float capsule_show_progress() {
  BarState* st = hCapsule ? bar_state(hCapsule) : nullptr;
  return st ? std::clamp(st->show.v, 0.f, 1.f) : 0.f;
}

static void draw_vis(Gdiplus::Graphics& g, const Gdiplus::RectF& r, const Gdiplus::Color& accent, float level,
                     bool silent) {
  static float lv[30]{}, peak[30]{};
  static double last = 0;
  const int n = 30;
  (void)level;
  float db[30]{};
  float snap[2048][2];
  MonSnap s = mon_snapshot(snap, 2048);
  double t = now();
  double dt = last > 0 ? std::clamp(t - last, 0.0, 0.1) : 1.0 / 60.0;
  last = t;
  if (!silent && s.live && s.n >= 128) mon_bands(snap, s.n, db, n);
  else for (float& d : db) d = -80.f;
  float bw = r.Width / n;
  Gdiplus::Color top((BYTE)235, accent.GetR(), accent.GetG(), accent.GetB());
  Gdiplus::Color bottom((BYTE)35, accent.GetR(), accent.GetG(), accent.GetB());
  Gdiplus::LinearGradientBrush lg(r, bottom, top, Gdiplus::LinearGradientModeVertical);
  float release = std::min(1.f, (float)(dt * 7.0));
  for (int i = 0; i < n; ++i) {
    float target = std::clamp((db[i] + 60.f) / 60.f, 0.f, 1.f);
    lv[i] += (target - lv[i]) * (target > lv[i] ? 0.6f : release);
    float bh = std::max((float)px(2), lv[i] * r.Height * 1.1f + px(2));
    Gdiplus::RectF bar(r.X + i * bw + px(1), r.Y + r.Height - bh, std::max((float)px(2), bw - px(2)), bh);
    Gdiplus::GraphicsPath p;
    round_path(p, bar, px(2));
    g.FillPath(&lg, &p);
    peak[i] = std::max(lv[i], peak[i] - (float)(dt * 1.4f));  // thin caps make it read like a meter
    if (peak[i] > 0.03f) {
      Gdiplus::SolidBrush cap(Gdiplus::Color(190, accent.GetR(), accent.GetG(), accent.GetB()));
      g.FillRectangle(&cap, bar.X, r.Y + r.Height - peak[i] * r.Height * 1.1f - px(1), bar.Width, 1.5f);
    }
  }
}

static std::wstring bar_status_left() {
  if (!fmt) return L"Ready";
  std::wstring s;
  auto codec_name = [](AVCodecContext* c) {
    const char* cn = c ? avcodec_get_name(c->codec_id) : nullptr;
    return cn ? std::wstring(cn, cn + strlen(cn)) : std::wstring();
  };
  if (mediaKind == MK_IMAGE) {
    s = codec_name(vc);
    if (lastf) {
      if (!s.empty()) s += L" \u00B7 ";
      s += std::to_wstring(lastf->width) + L"\u00D7" + std::to_wstring(lastf->height);
      wchar_t z[32];
      swprintf(z, 32, L" \u00B7 %.0f%%", imageZoom * 100.0f);
      s += z;
    }
    return s.empty() ? L"Image" : s;
  }
  if (mediaKind == MK_AUDIO) {
    const char* fn = fmt->iformat ? fmt->iformat->name : nullptr;
    if (fn) s.assign(fn, fn + strlen(fn));
    if (ac) {
      wchar_t b[64];
      if (!s.empty()) s += L" \u00B7 ";
      swprintf(b, 64, L"%.1f kHz \u00B7 %d ch", ac->sample_rate / 1000.0, ac->ch_layout.nb_channels);
      s += b;
    }
    return s.empty() ? L"Audio" : s;
  }
  s = codec_name(vc);
  if (lastf) {
    if (!s.empty()) s += L" \u00B7 ";
    s += std::to_wstring(lastf->width) + L"\u00D7" + std::to_wstring(lastf->height);
  }
  if (!s.empty()) s += L" \u00B7 ";
  bool hw = lastf && lastf->format == AV_PIX_FMT_D3D11;
  s += hw ? L"HW" : (vkActive ? L"Vulkan" : L"SW");
  return s;
}

static void draw_bar_dynamic(Gdiplus::Graphics& g, int W, int H, const BarLayout& L, bool capsule, BarState& st) {
  (void)W; (void)H;
  BarColors c = bar_colors(capsule);
  const ChromeFonts& f = chrome_fonts();
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

  if (!rect_empty(L.tl)) {
    float cy = (L.tl.top + L.tl.bottom) * 0.5f;
    float th = px(3) + (px(6) - px(3)) * st.tl.v;
    Gdiplus::RectF track((Gdiplus::REAL)L.tl.left, cy - th / 2, (Gdiplus::REAL)(L.tl.right - L.tl.left), th);
    fill_round(g, track, th / 2, c.track);
    double pos = dur > 0 ? std::clamp(uiPosSec / dur, 0.0, 1.0) : 0.0;
    double buf = std::min(1.0, pos + 0.09);
    if (buf > 0.0005)
      fill_round(g, Gdiplus::RectF(track.X, track.Y, track.Width * (float)buf, track.Height), th / 2, c.buffer);
    if (pos > 0.0005) {
      Gdiplus::RectF pr(track.X, track.Y, track.Width * (float)pos, track.Height);
      Gdiplus::LinearGradientBrush lg(pr, gp(C_GRAD), c.accent,
                                      Gdiplus::LinearGradientModeHorizontal);
      Gdiplus::GraphicsPath p;
      round_path(p, pr, th / 2);
      g.FillPath(&lg, &p);
    }
    if (st.tl.v > 0.02f && st.hover == HIT_TL && !st.dragTL) {
      float hx = (float)std::clamp(st.hoverX, (int)L.tl.left, (int)L.tl.right);
      Gdiplus::Pen pen(Gdiplus::Color((BYTE)(70 * st.tl.v), 255, 255, 255), 1);
      g.DrawLine(&pen, hx, track.Y - px(3), hx, track.Y + track.Height + px(3));
    }
    float thumbS = px(12) * (0.55f + 0.45f * st.tl.v) * (st.dragTL ? 1.18f : 1.0f);
    if (st.tl.v > 0.01f || st.dragTL) {
      float tx = track.X + track.Width * (float)pos;
      Gdiplus::SolidBrush glow(Gdiplus::Color((BYTE)(70 * std::max(st.tl.v, 0.35f)), c.accent.GetR(),
                                              c.accent.GetG(), c.accent.GetB()));
      g.FillEllipse(&glow, tx - thumbS / 2 - px(4), cy - thumbS / 2 - px(4), thumbS + px(8), thumbS + px(8));
      Gdiplus::SolidBrush knob(Gdiplus::Color(255, 255, 255, 255));
      g.FillEllipse(&knob, tx - thumbS / 2, cy - thumbS / 2, thumbS, thumbS);
    }
    if (!rect_empty(L.cur)) draw_text(g, ftime(uiPosSec), f.monoText, rectf(L.cur), c.text,
                                      Gdiplus::StringAlignmentNear);
    if (!rect_empty(L.dur)) {
      std::wstring t = (st.timeRemaining ? L"-" : L"") +
                       ftime(st.timeRemaining ? std::max(0.0, dur - uiPosSec) : dur);
      draw_text(g, t, f.monoText, rectf(L.dur), c.muted, Gdiplus::StringAlignmentFar);
    }
  }

  for (int i = 0; i < BB_COUNT; ++i) {
    if (rect_empty(L.btn[i])) continue;
    int cx = (L.btn[i].left + L.btn[i].right) / 2;
    int cy = (L.btn[i].top + L.btn[i].bottom) / 2;
    float hv = st.btn[i].v;
    bool pressed = st.pressed == i;
    if (i == BB_PLAY) {
      float s = (float)(L.btn[i].right - L.btn[i].left) - px(2) - (pressed ? px(2) : 0);
      Gdiplus::RectF cr(cx - s / 2, cy - s / 2, s, s);
      // Chamfered like the strokes of the icon's V, filled with the icon's cyan -> blue -> navy gradient.
      float k = s * 0.22f;
      Gdiplus::PointF pts[6] = {{cr.X + k, cr.Y}, {cr.X + s, cr.Y}, {cr.X + s, cr.Y + s - k},
                                {cr.X + s - k, cr.Y + s}, {cr.X, cr.Y + s}, {cr.X, cr.Y + k}};
      Gdiplus::GraphicsPath chamfer;
      chamfer.AddPolygon(pts, 6);
      Gdiplus::LinearGradientBrush lg(cr, gp(C_GRAD), gp(C_NAVY), Gdiplus::LinearGradientModeForwardDiagonal);
      Gdiplus::Color stops[3] = {gp(C_GRAD), c.accent, gp(C_NAVY)};
      Gdiplus::REAL at[3] = {0.f, 0.55f, 1.f};
      lg.SetInterpolationColors(stops, at, 3);
      g.FillPath(&lg, &chamfer);
      if (hv > 0.01f) {  // hover: a soft white sheen instead of the old cyan glow
        Gdiplus::SolidBrush sheen(Gdiplus::Color((BYTE)(40 * hv), 255, 255, 255));
        g.FillPath(&sheen, &chamfer);
      }
      draw_play_pause(g, Gdiplus::RectF(cr.X + cr.Width * 0.27f, cr.Y + cr.Height * 0.25f,
                                        cr.Width * 0.46f, cr.Height * 0.5f),
                      Gdiplus::Color(255, 255, 255, 255), paused);
      continue;
    }
    bool active = (i == BB_LOOP && repeatMode != 0) || (i == BB_MUTE && (muted || vol == 0));
    if (hv > 0.01f || pressed) {
      int a = (int)((pressed ? 34 : 18) * std::max(hv, pressed ? 1.f : 0.f));
      fill_round(g, rectf(L.btn[i]), px(6),
                 c.dark ? Gdiplus::Color((BYTE)a, 255, 255, 255) : Gdiplus::Color((BYTE)a, 0, 0, 0));
    }
    BarIcon icon = bar_icon_for(i);
    Gdiplus::Color ic = (active || pressed) ? c.accent : c.text;
    Gdiplus::RectF ib((Gdiplus::REAL)L.btn[i].left + (L.btn[i].right - L.btn[i].left - px(19)) / 2.f,
                      (Gdiplus::REAL)L.btn[i].top + (L.btn[i].bottom - L.btn[i].top - px(19)) / 2.f, px(19), px(19));
    draw_icon(g, icon, ib, ic, std::max(1.f, (float)px(1.5f)));
    if (active)
      fill_round(g, Gdiplus::RectF((float)(cx - px(2)), (float)L.btn[i].bottom - px(5), (float)px(3), (float)px(3)),
                 (float)px(2), c.accent);
  }

  if (!rect_empty(L.vol)) {
    float cy = (L.vol.top + L.vol.bottom) * 0.5f;
    float th = px(3) + px(2) * st.vol.v;
    Gdiplus::RectF tr((Gdiplus::REAL)L.vol.left, cy - th / 2, (Gdiplus::REAL)(L.vol.right - L.vol.left), th);
    fill_round(g, tr, th / 2, c.track);
    float p = muted ? 0.f : vol / 100.f;
    if (p > 0.001f) {
      Gdiplus::RectF pr(tr.X, tr.Y, tr.Width * p, tr.Height);
      Gdiplus::LinearGradientBrush lg(pr, gp(C_GRAD), c.accent,
                                      Gdiplus::LinearGradientModeHorizontal);
      Gdiplus::GraphicsPath path;
      round_path(path, pr, th / 2);
      g.FillPath(&lg, &path);
    }
    float tx = tr.X + tr.Width * p;
    float ts = px(10);
    Gdiplus::SolidBrush glow(Gdiplus::Color(70, c.accent.GetR(), c.accent.GetG(), c.accent.GetB()));
    g.FillEllipse(&glow, tx - ts / 2 - px(3), cy - ts / 2 - px(3), ts + px(6), ts + px(6));
    Gdiplus::SolidBrush knob(Gdiplus::Color(255, 255, 255, 255));
    g.FillEllipse(&knob, tx - ts / 2, cy - ts / 2, ts, ts);
    draw_text(g, std::to_wstring(muted ? 0 : vol) + L"%", f.monoText, rectf(L.pct), c.muted,
              Gdiplus::StringAlignmentFar);
  }

  if (!rect_empty(L.vis)) draw_vis(g, rectf(L.vis), c.accent, visLevel.load(), paused || muted);

  if (!rect_empty(L.status)) {
    Gdiplus::RectF sr = rectf(L.status);
    draw_text(g, bar_status_left(), f.monoSmall,
              Gdiplus::RectF(sr.X, sr.Y, sr.Width * 0.62f, sr.Height), c.dim, Gdiplus::StringAlignmentNear);
    wchar_t right[160];
    int gpu = (int)std::lround(std::max({sDec.load(), s3d.load(), sCompute.load()}));
    swprintf(right, 160, L"CPU %d%% \u00B7 GPU %d%% \u00B7 Dropped %d", (int)std::lround(sCpu.load()), gpu,
             (int)dropped.load());
    draw_text(g, right, f.monoSmall,
              Gdiplus::RectF(sr.X + sr.Width * 0.38f, sr.Y, sr.Width * 0.62f, sr.Height), c.dim,
              Gdiplus::StringAlignmentFar);
  }
}

static void draw_bar_background(Gdiplus::Graphics& g, int W, int H, bool capsule, bool showStatus) {
  BarColors c = bar_colors(capsule);
  if (capsule) {
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    fill_round(g, Gdiplus::RectF(0, 0, (Gdiplus::REAL)W, (Gdiplus::REAL)H), px(14),
               Gdiplus::Color(222, 0x0B, 0x14, 0x30));
    stroke_round(g, Gdiplus::RectF(0.5f, 0.5f, W - 1.f, H - 1.f), px(14), Gdiplus::Color(255, 0x1B, 0x2A, 0x55), 1);
    Gdiplus::Pen hi(Gdiplus::Color(26, 255, 255, 255), 1);
    g.DrawLine(&hi, (Gdiplus::REAL)px(14), 1.5f, (Gdiplus::REAL)(W - px(14)), 1.5f);
  } else {
    Gdiplus::RectF full(0, 0, (Gdiplus::REAL)W, (Gdiplus::REAL)H);
    Gdiplus::LinearGradientBrush lg(full, gp(C_PANEL), gp(C_BG), Gdiplus::LinearGradientModeVertical);
    g.FillRectangle(&lg, full);
    Gdiplus::Pen top(gp(C_BORDER, 170), 1);
    g.DrawLine(&top, 0.f, 0.5f, (Gdiplus::REAL)W, 0.5f);
    if (showStatus) {
      Gdiplus::Pen sep(gp(C_BORDER, 170), 1);
      g.DrawLine(&sep, 0.f, (Gdiplus::REAL)H - px(20) + 0.5f, (Gdiplus::REAL)W, (Gdiplus::REAL)H - px(20) + 0.5f);
    }
  }
}

static void paint_bar(HWND h, BarState& st) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT r;
  GetClientRect(h, &r);
  int W = r.right, H = r.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(st.frame, dc, W, H)) { EndPaint(h, &ps); return; }
  if (st.capsule) {
    HDC screen = GetDC(nullptr);
    if (screen) {
      {
        Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)st.frame.bits);
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));
        float sh = std::clamp(st.show.v, 0.f, 1.f);
        g.TranslateTransform(0, (1.f - sh) * px(14));
        draw_bar_background(g, W, H, true, false);
        BarLayout L = bar_layout(W, H, true);
        draw_bar_dynamic(g, W, H, L, true, st);
      }
      POINT src{0, 0};
      SIZE sz{W, H};
      RECT wr;
      GetWindowRect(h, &wr);
      POINT dst{wr.left, wr.top};
      BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)std::clamp((int)std::lround(255 * st.show.v), 0, 255),
                       AC_SRC_ALPHA};
      UpdateLayeredWindow(h, screen, &dst, &sz, st.frame.dc, &src, 0, &bf, ULW_ALPHA);
      ReleaseDC(nullptr, screen);
    }
    EndPaint(h, &ps);
    return;
  }
  if (barStaticDirty || st.baseDirty || !dib_ready(st.base, dc, W, H)) {
    if (!dib_ready(st.base, dc, W, H)) { EndPaint(h, &ps); return; }
    {
      Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)st.base.bits);
      Gdiplus::Graphics g(&bmp);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      g.Clear(gp(C_PANEL));
      draw_bar_background(g, W, H, false, status_shown());
    }
    barStaticDirty = false;
    st.baseDirty = false;
  }
  BitBlt(st.frame.dc, 0, 0, W, H, st.base.dc, 0, 0, SRCCOPY);
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)st.frame.bits);
    Gdiplus::Graphics g(&bmp);
    BarLayout L = bar_layout(W, H, false);
    draw_bar_dynamic(g, W, H, L, false, st);
    if (!rect_empty(L.tl)) {
      POINT tl{L.tl.left, L.tl.top}, br{L.tl.right, L.tl.bottom};
      ClientToScreen(h, &tl);
      ClientToScreen(h, &br);
      tlScreenRect = {tl.x, tl.y, br.x, br.y};
    }
  }
  BitBlt(dc, 0, 0, W, H, st.frame.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static bool anim_step(Anim& a) {
  if (a.v == a.target) return false;
  a.v += (a.target - a.v) * 0.28f;
  if (std::fabs(a.target - a.v) < 0.004f) a.v = a.target;
  return true;
}

static void bar_start_timer(HWND h, BarState& st) {
  if (!st.timer) {
    SetTimer(h, 1, 16, nullptr);
    st.timer = true;
  }
}

static void bar_apply_hover(BarState& st, int hit) {
  st.hover = hit;
  for (int i = 0; i < BB_COUNT; ++i) st.btn[i].target = hit == i ? 1.f : 0.f;
  st.tl.target = hit == HIT_TL ? 1.f : 0.f;
  st.vol.target = hit == HIT_VOL ? 1.f : 0.f;
}

static void bar_seek(const BarLayout& L, int x) {
  if (dur <= 0) return;
  double f = std::clamp((x - L.tl.left) / (double)std::max(1, (int)(L.tl.right - L.tl.left)), 0.0, 1.0);
  seek_to(tstart + f * dur);
}

static void bar_volume(const BarLayout& L, int x) {
  if (rect_empty(L.vol)) return;
  double f = std::clamp((x - L.vol.left) / (double)std::max(1, (int)(L.vol.right - L.vol.left)), 0.0, 1.0);
  set_vol((int)std::lround(f * 100));
}

static void bar_action(int id) {
  switch (id) {
    case BB_PREV: prev_track(); break;
    case BB_BACK: seek_to(curT - vyk::i("seek.step")); break;
    case BB_PLAY: toggle_pause(); break;
    case BB_FWD: seek_to(curT + vyk::i("seek.step")); break;
    case BB_NEXT: next_track(true); break;
    case BB_LOOP: choose_repeat((repeatMode + 1) % 3); break;
    case BB_MUTE: toggle_mute(); break;
    case BB_GEAR: show_settings(); break;
    case BB_FS: toggle_fs(); break;
    default:
      if (id >= BB_TOOL1 && id < BB_TOOL1 + bar_tool_count()) bar_tool_action(id - BB_TOOL1);
      break;
  }
}

static void bar_mouse(HWND h, BarState& st, UINT msg, int x, int y) {
  RECT r;
  GetClientRect(h, &r);
  BarLayout L = bar_layout(r.right, r.bottom, st.capsule);
  POINT p{x, y};
  int hit = bar_hit(L, p);
  if (msg == WM_MOUSEMOVE) {
    if (hit != st.hover) {
      bar_apply_hover(st, hit);
      bar_start_timer(h, st);
    }
    if (hit == HIT_TL || st.dragTL) {
      st.hoverX = x;
      if (dur > 0) {
        double f = std::clamp((x - L.tl.left) / (double)std::max(1, (int)(L.tl.right - L.tl.left)), 0.0, 1.0);
        preview_show((int)std::lround(f * 10000));
      }
    } else if (st.hover == HIT_TL && hit != HIT_TL) {
      ShowWindow(hprev, SW_HIDE);
    }
    if (st.dragTL) bar_seek(L, x);
    if (st.dragVol) bar_volume(L, x);
    if (GetCapture() != h) {
      TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
      TrackMouseEvent(&t);
    }
    InvalidateRect(h, nullptr, FALSE);
  } else if (msg == WM_LBUTTONDOWN) {
    if (hit == HIT_NONE) return;
    SetFocus(hwnd);
    st.pressed = hit;
    st.hover = hit;
    SetCapture(h);
    if (hit == HIT_TL) {
      st.dragTL = true;
      // audio scrub: a paused track comes alive while the timeline is held so the scrub is audible
      if (mediaKind == MK_AUDIO && paused && !finished) { set_pause(false); scrubResume = true; }
      bar_seek(L, x);
    }
    else if (hit == HIT_VOL) { st.dragVol = true; bar_volume(L, x); }
    bar_start_timer(h, st);
    InvalidateRect(h, nullptr, FALSE);
  } else if (msg == WM_LBUTTONUP) {
    int was = st.pressed;
    st.pressed = HIT_NONE;
    st.dragTL = st.dragVol = false;
    if (scrubResume) { scrubResume = false; set_pause(true); }
    if (GetCapture() == h) ReleaseCapture();
    if (hit == was) {
      if (hit >= 0 && hit < BB_COUNT) bar_action(hit);
      else if (hit == HIT_DUR) st.timeRemaining = !st.timeRemaining;
    }
    InvalidateRect(h, nullptr, FALSE);
  } else if (msg == WM_MOUSELEAVE) {
    bar_apply_hover(st, HIT_NONE);
    bar_start_timer(h, st);
    ShowWindow(hprev, SW_HIDE);
    InvalidateRect(h, nullptr, FALSE);
  } else if (msg == WM_CAPTURECHANGED) {
    st.pressed = HIT_NONE;
    st.dragTL = st.dragVol = false;
    if (scrubResume) { scrubResume = false; set_pause(true); }
    InvalidateRect(h, nullptr, FALSE);
  }
}

static void bar_tool_action(int slot) {
  if (mediaKind == MK_IMAGE) {
    if (slot == 0) image_rotate(-1);        // in place: the still is re-uploaded, no editor window
    else if (slot == 1) image_rotate(1);
    else if (slot == 3) save_frame(true);   // export what is on screen, including the turns above
    else {
      show_photo_editor();
      if (hPhoto) { photo.cropMode = true; InvalidateRect(hPhoto, nullptr, TRUE); }
    }
  } else if (mediaKind == MK_AUDIO) {
    if (slot == 0) show_audio_editor();
    else show_audio_monitor();
  } else if (mediaKind == MK_VIDEO) {
    show_video_editor(slot == 1);
  }
}

LRESULT CALLBACK barproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  BarState* st = bar_state(h);
  switch (m) {
    case WM_CREATE:
      st = new BarState;
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
      return 0;
    case WM_DESTROY:
      if (st) {
        dib_free(st->frame);
        dib_free(st->base);
        delete st;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
      }
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
      if (st) paint_bar(h, *st);
      return 0;
    case WM_SIZE:
      if (st) { st->baseDirty = true; barStaticDirty = true; }
      return 0;
    case WM_TIMER:
      if (!st) return 0;
      if (w == 1) {
        bool moving = false;
        for (int i = 0; i < BB_COUNT; ++i) moving |= anim_step(st->btn[i]);
        moving |= anim_step(st->tl);
        moving |= anim_step(st->vol);
        if (!moving && st->timer) { KillTimer(h, 1); st->timer = false; }
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSELEAVE:
    case WM_CAPTURECHANGED:
      if (st) bar_mouse(h, *st, m, GET_X_LPARAM(l), GET_Y_LPARAM(l));
      return 0;
    case WM_MOUSEWHEEL: {
      int d = GET_WHEEL_DELTA_WPARAM(w);
      if (mediaKind == MK_IMAGE) image_zoom_step(d > 0 ? 1 : -1);
      else set_vol(vol + d / 120 * 2);
      return 0;
    }
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT && st) {
        RECT r;
        GetClientRect(h, &r);
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        BarLayout L = bar_layout(r.right, r.bottom, st->capsule);
        if (bar_hit(L, p) != HIT_NONE) {
          SetCursor(LoadCursor(nullptr, IDC_HAND));
          return TRUE;
        }
      }
      break;
  }
  return DefWindowProcW(h, m, w, l);
}

void capsule_layout(bool show) {
  if (!hCapsule) return;
  if (!fs) { ShowWindow(hCapsule, SW_HIDE); return; }
  RECT wr;
  GetWindowRect(hwnd, &wr);
  int W = wr.right - wr.left;
  int w = std::min(px(960), std::max(px(420), W - px(36)));
  int h = px(84);
  int x = wr.left + (W - w) / 2;
  int y = wr.bottom - h - px(18);
  SetWindowPos(hCapsule, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0));
  SendMessageW(hCapsule, WM_APP + 1, show ? 1 : 0, 0);
}

LRESULT CALLBACK capsuleproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  BarState* st = bar_state(h);
  switch (m) {
    case WM_CREATE:
      st = new BarState;
      st->capsule = true;
      st->show.v = 0;
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
      return 0;
    case WM_DESTROY:
      if (st) {
        dib_free(st->frame);
        delete st;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
      }
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
      if (st) paint_bar(h, *st);
      return 0;
    case WM_APP + 1:
      if (st) {
        st->show.target = w ? 1.f : 0.f;
        if (w && st->show.v < 0.01f) st->show.v = 0.01f;
        if (w) ShowWindow(h, SW_SHOWNOACTIVATE);
        bar_start_timer(h, *st);
      }
      return 0;
    case WM_TIMER:
      if (st && w == 1) {
        bool moving = false;
        for (int i = 0; i < BB_COUNT; ++i) moving |= anim_step(st->btn[i]);
        moving |= anim_step(st->tl);
        moving |= anim_step(st->vol);
        moving |= anim_step(st->show);
        if (!moving && st->timer) { KillTimer(h, 1); st->timer = false; }
        if (st->show.v <= 0.004f && st->show.target <= 0.f) {
          ShowWindow(h, SW_HIDE);
          KillTimer(h, 1);
          st->timer = false;
          return 0;
        }
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEMOVE:
      reveal_fs_ui();
      if (st) bar_mouse(h, *st, m, GET_X_LPARAM(l), GET_Y_LPARAM(l));
      return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSELEAVE:
    case WM_CAPTURECHANGED:
      if (st) bar_mouse(h, *st, m, GET_X_LPARAM(l), GET_Y_LPARAM(l));
      return 0;
    case WM_MOUSEWHEEL: {
      int d = GET_WHEEL_DELTA_WPARAM(w);
      if (mediaKind == MK_IMAGE) image_zoom_step(d > 0 ? 1 : -1);
      else set_vol(vol + d / 120 * 2);
      return 0;
    }
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT && st) {
        RECT r;
        GetClientRect(h, &r);
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        BarLayout L = bar_layout(r.right, r.bottom, true);
        if (bar_hit(L, p) != HIT_NONE) {
          SetCursor(LoadCursor(nullptr, IDC_HAND));
          return TRUE;
        }
      }
      break;
  }
  return DefWindowProcW(h, m, w, l);
}
