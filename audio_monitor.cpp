#include "app.h"
// ================= audio monitor =================
// Oscilloscope, 64-band spectrum and stereo meters fed by the final waveOut stream. All analysis
// runs here on the UI thread; see mon_push() for the audio-side tap.
struct MonitorLayout { RECT scope, spec, meter[2], status; };

static MonitorLayout monitor_layout(int W, int H) {
  int pad = px(12), meterW = px(92), statusH = px(26);
  RECT area{pad, pad, W - pad - meterW - px(12), H - pad - statusH};
  MonitorLayout L{};
  int scopeH = (int)((area.bottom - area.top) * 0.55f);
  L.scope = {area.left, area.top, area.right, area.top + scopeH - px(6)};
  L.spec = {area.left, L.scope.bottom + px(12), area.right, area.bottom};
  int mx = area.right + px(12);
  for (int i = 0; i < 2; ++i) {
    int x = mx + i * px(38);
    L.meter[i] = {x, area.top + px(20), x + px(26), area.bottom};
  }
  L.status = {pad, H - pad - statusH + px(5), W - pad, H - pad};
  return L;
}

static DIB monitorCanvas;

static void monitor_paint(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT rc;
  GetClientRect(h, &rc);
  int W = rc.right, H = rc.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(monitorCanvas, dc, W, H)) { EndPaint(h, &ps); return; }
  MonitorLayout L = monitor_layout(W, H);

  static float scope[2048][2];
  static int scopeN;
  static float bands[64]{}, bandHold[64]{};
  static double bandHoldT[64]{};
  static float meter[2]{}, meterHold[2]{}, peakDb[2] = {-60.f, -60.f};
  static double meterHoldT[2]{}, lastT;

  float snap[2048][2];
  MonSnap s = mon_snapshot(snap, 2048);
  double t = now();
  double dt = lastT > 0 ? std::clamp(t - lastT, 0.0, 0.1) : 1.0 / 60.0;
  lastT = t;
  if (s.live && s.n > 0) {
    scopeN = s.n;
    memcpy(scope, snap, (size_t)s.n * sizeof scope[0]);
  }

  float pk[2]{}, sq[2]{};
  int m = s.n;
  for (int i = s.n - m; i < s.n; ++i)
    for (int c = 0; c < 2; ++c) {
      float v = snap[i][c];
      pk[c] = std::max(pk[c], std::fabs(v));
      sq[c] += v * v;
    }
  if (m > 0) { sq[0] = sqrtf(sq[0] / m); sq[1] = sqrtf(sq[1] / m); }
  for (int c = 0; c < 2; ++c) {
    float db = s.live ? 20.f * log10f(std::max(pk[c], 1e-6f)) : -120.f;  // gate first: 1e-6 is -120 dB
    float target = std::clamp((std::max(db, -60.f) + 60.f) / 60.f, 0.f, 1.f);
    meter[c] += (target - meter[c]) *
                (target > meter[c] ? std::min(1.f, (float)(dt * 45)) : std::min(1.f, (float)(dt * 7)));
    float holdDb = 20.f * log10f(std::max(pk[c], 1e-6f));
    if (s.live) peakDb[c] = std::clamp(holdDb, -60.f, 0.f);
    if (s.live && holdDb / 60.f + 1.f > meterHold[c]) {
      meterHold[c] = std::clamp(holdDb / 60.f + 1.f, 0.f, 1.f);
      meterHoldT[c] = t + 1.2;
    } else if (t > meterHoldT[c]) {
      meterHold[c] = std::max(0.f, meterHold[c] - (float)(dt * 0.5));
    }
    if (!s.live) peakDb[c] = std::max(-60.f, peakDb[c] - (float)(dt * 24));
  }

  if (s.live && s.n >= 256) {
    float db[64];
    mon_bands(snap, s.n, db, 64);
    for (int b = 0; b < 64; ++b) {
      if (db[b] > bands[b]) bands[b] += (db[b] - bands[b]) * std::min(1.f, (float)(dt * 30));
      else bands[b] = std::max(db[b], bands[b] - (float)(dt * 48));
      if (bands[b] > bandHold[b]) { bandHold[b] = bands[b]; bandHoldT[b] = t + 0.9; }
      else if (t > bandHoldT[b]) bandHold[b] = std::max(bands[b], bandHold[b] - (float)(dt * 26));
    }
  } else {
    for (int b = 0; b < 64; ++b) {
      bands[b] = std::max(-80.f, bands[b] - (float)(dt * 60));
      bandHold[b] = std::max(bands[b], bandHold[b] - (float)(dt * 40));
    }
  }

  const ChromeFonts& f = chrome_fonts();
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)monitorCanvas.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(gp(C_BG));
    fill_round(g, rectf(L.scope), px(9), gp(C_PANEL));
    stroke_round(g, rectf(L.scope), px(9), gp(C_BORDER), 1);
    fill_round(g, rectf(L.spec), px(9), gp(C_PANEL));
    stroke_round(g, rectf(L.spec), px(9), gp(C_BORDER), 1);

    // ---- oscilloscope ----
    RECT si{L.scope.left + px(8), L.scope.top + px(8), L.scope.right - px(8), L.scope.bottom - px(8)};
    Gdiplus::Pen grid(gp(C_BORDER, 150), 1);
    for (int i = 1; i < 4; ++i) {
      float x = si.left + (si.right - si.left) * (i / 4.f);
      g.DrawLine(&grid, x, (float)si.top, x, (float)si.bottom);
    }
    Gdiplus::Pen mid(gp(C_BORDER, 210), 1);
    g.DrawLine(&mid, (float)si.left, (si.top + si.bottom) * 0.5f, (float)si.right, (si.top + si.bottom) * 0.5f);
    if (scopeN > 32) {
      int trig = 0;
      for (int i = 1; i < std::min(scopeN, 1024); ++i) {
        float a = scope[i - 1][0] + scope[i - 1][1], b = scope[i][0] + scope[i][1];
        if (a <= 0 && b > 0) { trig = i; break; }  // rising zero crossing keeps the trace still
      }
      int count = std::min(scopeN - trig, 1536);
      if (count > 2) {
        static Gdiplus::PointF pts[1536];
        float cy = (si.top + si.bottom) * 0.5f, amp = (si.bottom - si.top) * 0.46f;
        Gdiplus::Color col[2] = {gp(RGB(0xF2, 0xA6, 0x3B)), gp(C_CYAN)};
        for (int c = 0; c < 2; ++c) {
          for (int i = 0; i < count; ++i) {
            float x = si.left + (si.right - si.left) * (i / (float)(count - 1));
            pts[i] = Gdiplus::PointF(x, cy - std::clamp(scope[trig + i][c], -1.f, 1.f) * amp);
          }
          Gdiplus::Pen pen(col[c], std::max(1.f, (float)px(1.3f)));
          g.DrawLines(&pen, pts, count);
        }
      }
    } else {
      draw_text(g, L"Waiting for audio", f.monoSmall, rectf(si), gp(C_DIM), Gdiplus::StringAlignmentCenter);
    }

    // ---- spectrum ----
    RECT sp = L.spec;
    int labelW = px(30);
    int bx0 = sp.left + labelW, by0 = sp.top + px(10), bx1 = sp.right - px(8), by1 = sp.bottom - px(10);
    static const int dbLines[] = {0, -12, -24, -36, -48, -60};
    for (int line : dbLines) {
      float y = by0 + (by1 - by0) * (1.f - (line + 60.f) / 60.f);
      Gdiplus::Pen gl(gp(C_BORDER, 130), 1);
      g.DrawLine(&gl, (float)bx0, y, (float)bx1, y);
      wchar_t b[8];
      swprintf(b, 8, L"%d", line);
      draw_text(g, b, f.monoSmall, rectf({sp.left + px(4), (LONG)(y - px(7)), bx0 - px(6), (LONG)(y + px(7))}),
                gp(C_DIM), Gdiplus::StringAlignmentFar);
    }
    for (int fq : {100, 1000, 10000}) {
      float x = bx0 + (bx1 - bx0) * (float)(log(fq / 40.0) / log(16000.0 / 40.0));
      Gdiplus::Pen tick(gp(C_BORDER, 110), 1);
      g.DrawLine(&tick, x, (float)by0, x, (float)by1);
      wchar_t b[16];
      swprintf(b, 16, fq >= 1000 ? L"%dk" : L"%d", fq >= 1000 ? fq / 1000 : fq);
      draw_text(g, b, f.monoSmall, rectf({(LONG)(x - px(14)), by1 - px(14), (LONG)(x + px(14)), by1 - px(2)}),
                gp(C_DIM), Gdiplus::StringAlignmentCenter);
    }
    Gdiplus::LinearGradientBrush sg(Gdiplus::RectF((float)bx0, (float)by0, (float)(bx1 - bx0), (float)(by1 - by0)),
                                    gp(RGB(0xE8, 0x4D, 0x4D)), gp(RGB(0x2E, 0xD5, 0x73)),
                                    Gdiplus::LinearGradientModeVertical);
    Gdiplus::Color stops[] = {gp(RGB(0xE8, 0x4D, 0x4D)), gp(RGB(0xE8, 0xC5, 0x47)), gp(RGB(0x2E, 0xD5, 0x73))};
    Gdiplus::REAL stopPos[] = {0.f, 0.55f, 1.f};
    sg.SetInterpolationColors(stops, stopPos, 3);
    float plotH = (float)(by1 - by0), bw = (bx1 - bx0) / 64.f;
    for (int b = 0; b < 64; ++b) {
      float t01 = std::clamp((bands[b] + 60.f) / 60.f, 0.f, 1.f);
      float bh = t01 * plotH;
      Gdiplus::RectF bar(bx0 + b * bw + 1.f, by1 - bh, std::max(1.f, bw - 2.f), bh);
      if (bh > 1.f) {
        Gdiplus::GraphicsPath p;
        round_path(p, bar, std::min((float)px(2), bh * 0.5f));
        g.FillPath(&sg, &p);
      }
      float ph = std::clamp((bandHold[b] + 60.f) / 60.f, 0.f, 1.f) * plotH;
      if (ph > 1.f) {
        Gdiplus::SolidBrush cap(gp(C_TEXT, 170));
        g.FillRectangle(&cap, bar.X, by1 - ph - px(1), bar.Width, std::max(1.f, (float)px(1.5f)));
      }
    }

    // ---- meters ----
    auto draw_meter = [&](RECT r, float v, float hold, const wchar_t* label) {
      draw_text(g, label, f.monoSmall, rectf({r.left, r.top - px(18), r.right, r.top - px(4)}), gp(C_MUTED),
                Gdiplus::StringAlignmentCenter);
      fill_round(g, rectf(r), px(4), gp(C_TRACK));
      const int segs = 30;
      float sh = (r.bottom - r.top) / (float)segs;
      for (int i = 0; i < segs; ++i) {
        float t0 = i / (float)segs;
        if (t0 >= v) break;
        float db = -60.f + t0 * 60.f;
        Gdiplus::Color c = db < -18.f ? gp(RGB(0x2E, 0xD5, 0x73))
                           : db < -6.f ? gp(RGB(0xE8, 0xC5, 0x47))
                                       : gp(RGB(0xE8, 0x4D, 0x4D));
        Gdiplus::RectF seg(r.left + px(3), r.bottom - (i + 1) * sh + px(1), (r.right - r.left) - px(6),
                           std::max(1.f, sh - px(2)));
        fill_round(g, seg, px(1.5f), c);
      }
      stroke_round(g, rectf(r), px(4), gp(C_BORDER), 1);
      if (hold > 0.01f) {
        float y = r.bottom - (r.bottom - r.top) * hold;
        Gdiplus::Pen p(gp(C_TEXT, 210), 1.5f);
        g.DrawLine(&p, (float)r.left, y, (float)r.right, y);
      }
    };
    draw_meter(L.meter[0], meter[0], meterHold[0], L"L");
    draw_meter(L.meter[1], meter[1], meterHold[1], L"R");

    wchar_t st[192];
    if (!s.live)
      swprintf(st, 192, L"48 kHz \u00B7 16-bit stereo \u00B7 no signal");
    else
      swprintf(st, 192, L"48 kHz \u00B7 16-bit stereo \u00B7 peak %.1f dBFS \u00B7 hold %.1f",
               (double)std::max(peakDb[0], peakDb[1]),
               (double)(-60.f + std::max(meterHold[0], meterHold[1]) * 60.f));
    draw_text(g, st, f.monoSmall, rectf(L.status), gp(C_MUTED), Gdiplus::StringAlignmentNear);
    draw_text(g, L"FFT 2048 \u00B7 64 bands", f.monoSmall, rectf(L.status), gp(C_DIM), Gdiplus::StringAlignmentFar);
  }
  BitBlt(dc, 0, 0, W, H, monitorCanvas.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

LRESULT CALLBACK monitorproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      init_dialog(h);
      SetTimer(h, 1, 16, nullptr);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize = {px(560), px(380)};
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: monitor_paint(h); return 0;
    case WM_SIZE: InvalidateRect(h, nullptr, TRUE); return 0;
    case WM_TIMER:
      if (w == 1 && IsWindowVisible(h) && !IsIconic(h)) InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      hMonitor = nullptr;
      dib_free(monitorCanvas);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_audio_monitor() {
  if (hMonitor) { DestroyWindow(hMonitor); return; }
  RECT wa;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
  int cw = std::min(px(800), (int)(wa.right - wa.left) - px(40));
  int ch = std::min(px(560), (int)(wa.bottom - wa.top) - px(40));
  hMonitor = ui::create(L"VykAudioMonitor", L"VYKRON Audio Monitor", cw, ch, hwnd, nullptr, uiScale,
                        WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (hMonitor) { ShowWindow(hMonitor, SW_SHOW); SetForegroundWindow(hMonitor); }
}
