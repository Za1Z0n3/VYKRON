#include "app.h"
// ================= on-screen display =================
LRESULT CALLBACK osdproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_TIMER: ShowWindow(h, SW_HIDE); KillTimer(h, 1); return 0;
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
  }
  return DefWindowProcW(h, m, w, l);
}

void osdShow(const std::wstring& text) {
  if (!hOsd || text.empty() || !gdiToken) return;
  if (!vyk::b("osd.enabled")) return;
  if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return;

  int fontPx = std::clamp((int)std::lround(vyk::i("osd.fontSize") * uiScale), 8, 200);
  int pad = std::max(4, (int)std::lround(10 * uiScale));
  RECT vr;
  GetWindowRect(hvideo, &vr);
  int areaW = std::max(80, (int)(vr.right - vr.left));
  int areaH = std::max(80, (int)(vr.bottom - vr.top));
  int maxTextW = std::max(80, std::min(areaW - pad * 4, (int)std::lround(900 * uiScale)));

  HDC screen = GetDC(nullptr);
  if (!screen) return;
  Gdiplus::Graphics measure(screen);
  Gdiplus::FontFamily family(L"Segoe UI");
  Gdiplus::StringFormat fmt;
  fmt.SetAlignment(Gdiplus::StringAlignmentNear);
  fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
  fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);
  fmt.SetTrimming(Gdiplus::StringTrimmingNone);
  Gdiplus::Font font(&family, (Gdiplus::REAL)fontPx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  Gdiplus::RectF layoutRect(0, 0, (Gdiplus::REAL)maxTextW, (Gdiplus::REAL)areaH);
  Gdiplus::RectF bounds;
  measure.MeasureString(text.c_str(), (INT)text.size(), &font, layoutRect, &fmt, &bounds);
  int textW = std::max(1, (int)std::ceil(bounds.Width) + 2);
  int textH = std::max(1, (int)std::ceil(bounds.Height) + 2);
  int ow = std::min(areaW, textW + pad * 2);
  int oh = std::min(areaH, textH + pad * 2);
  if (ow < 4 || oh < 4) { ReleaseDC(nullptr, screen); return; }

  std::string pos = vyk::s("osd.position");
  int margin = std::max(8, (int)std::lround(28 * uiScale));
  int ox = vr.left + (areaW - ow) / 2, oy = vr.top + areaH - margin - oh;
  if (pos == "Top Left") { ox = vr.left + margin; oy = vr.top + margin; }
  else if (pos == "Top Centre") { ox = vr.left + (areaW - ow) / 2; oy = vr.top + margin; }
  else if (pos == "Top Right") { ox = vr.right - margin - ow; oy = vr.top + margin; }
  else if (pos == "Bottom Left") { ox = vr.left + margin; oy = vr.top + areaH - margin - oh; }
  else if (pos == "Bottom Right") { ox = vr.right - margin - ow; oy = vr.top + areaH - margin - oh; }
  else if (pos == "Centre") { ox = vr.left + (areaW - ow) / 2; oy = vr.top + (areaH - oh) / 2; }

  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = ow;
  bi.bmiHeader.biHeight = -oh;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HDC mem = CreateCompatibleDC(screen);
  HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!mem || !dib || !bits) {
    if (dib) DeleteObject(dib);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return;
  }
  HGDIOBJ old = SelectObject(mem, dib);
  {
    Gdiplus::Bitmap bmp(ow, oh, ow * 4, PixelFormat32bppPARGB, (BYTE*)bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    int alpha = (int)std::lround(std::clamp(vyk::i("osd.opacity"), 0, 100) * 2.55);
    Gdiplus::SolidBrush bg(Gdiplus::Color(alpha, 0, 0, 0));
    int rad = std::max(0, (int)std::lround(8 * uiScale));
    if (rad > 0) {
      Gdiplus::GraphicsPath path;
      int d = rad * 2;
      path.AddArc(0, 0, d, d, 180, 90);
      path.AddArc(ow - d, 0, d, d, 270, 90);
      path.AddArc(ow - d, oh - d, d, d, 0, 90);
      path.AddArc(0, oh - d, d, d, 90, 90);
      path.CloseFigure();
      g.FillPath(&bg, &path);
    } else {
      g.FillRectangle(&bg, 0, 0, ow, oh);
    }
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::RectF tr((Gdiplus::REAL)pad, (Gdiplus::REAL)pad, (Gdiplus::REAL)textW, (Gdiplus::REAL)textH);
    g.DrawString(text.c_str(), (INT)text.size(), &font, tr, &fmt, &brush);
  }
  POINT dst{ox, oy}, src{0, 0};
  SIZE size{ow, oh};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  UpdateLayeredWindow(hOsd, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
  ShowWindow(hOsd, SW_SHOWNOACTIVATE);
  KillTimer(hOsd, 1);
  SetTimer(hOsd, 1, (UINT)std::clamp(vyk::i("osd.duration"), 300, 10000), nullptr);
  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
}
