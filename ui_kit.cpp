#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>
#include "ui_kit.h"

namespace G = Gdiplus;

namespace ui {

COLORREF mix(COLORREF a, COLORREF b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  auto m = [&](int x, int y) { return (int)std::lround(x + (y - x) * t); };
  return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

COLORREF surface(Surface s) { return s == BG ? pal.bg : s == CARD ? pal.card : pal.panel; }

HFONT font(int px, bool semibold) {
  struct Entry { int px; bool sb; HFONT f; };
  static std::vector<Entry> cache;
  for (const auto& e : cache)
    if (e.px == px && e.sb == semibold) return e.f;
  HFONT f = CreateFontW(-px, 0, 0, 0, semibold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  cache.push_back({px, semibold, f});
  return f;
}

G::Color col(COLORREF c, int a) {
  return G::Color((BYTE)std::clamp(a, 0, 255), GetRValue(c), GetGValue(c), GetBValue(c));
}

static void rounded(G::GraphicsPath& p, const G::RectF& r, float rad) {
  if (rad <= 0.01f || r.Width <= 0 || r.Height <= 0) { p.AddRectangle(r); return; }
  float d = std::min(rad * 2, std::min(r.Width, r.Height));
  p.AddArc(r.X, r.Y, d, d, 180, 90);
  p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
  p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
  p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
  p.CloseFigure();
}

void fill_round(G::Graphics& g, const G::RectF& r, float rad, const G::Brush& b) {
  G::GraphicsPath p;
  rounded(p, r, rad);
  g.FillPath(&b, &p);
}

void fill_round(G::Graphics& g, const G::RectF& r, float rad, const G::Color& c) {
  G::SolidBrush b(c);
  fill_round(g, r, rad, b);
}

void line_round(G::Graphics& g, const G::RectF& r, float rad, const G::Color& c, float w) {
  G::GraphicsPath p;
  rounded(p, r, rad);
  G::Pen pen(c, w);
  g.DrawPath(&pen, &p);
}

void field_shape(G::Graphics& g, float W, float H, COLORREF around, bool focus, bool hot) {
  G::RectF rf(0.5f, 0.5f, W - 1.f, H - 1.f);
  float rad = std::min(7.f, H * 0.28f);
  fill_round(g, rf, rad, col(pal.bg));
  if (focus) line_round(g, G::RectF(0.75f, 0.75f, W - 1.5f, H - 1.5f), rad, col(pal.accent), 1.5f);
  else line_round(g, rf, rad, col(mix(around, pal.text, (pal.dark ? 0.16 : 0.20) + (hot ? 0.10 : 0))), 1.f);
}

namespace {

constexpr UINT_PTR kFrameId = 0x564B01, kFieldId = 0x564B02, kComboId = 0x564B03, kHoverId = 0x564B04;

bool light(COLORREF c) { return GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114 > 160000; }

void text_out(HDC dc, HFONT f, const wchar_t* s, RECT r, COLORREF c, UINT align) {
  HGDIOBJ of = SelectObject(dc, f ? f : GetStockObject(DEFAULT_GUI_FONT));
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, c);
  DrawTextW(dc, s, -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, of);
}

HFONT font_of(HWND h) { return (HFONT)SendMessageW(h, WM_GETFONT, 0, 0); }

// ---------------- window frame ----------------
struct Frame {
  double s = 1;
  bool active = true, tracking = false;
  int hot = 0, down = 0;
};

int title_h(double s) { return std::max(28, (int)std::lround(34 * s)); }

// Caption buttons from the right edge: close, then maximise and minimise when the style has them.
int caption_buttons(HWND h, const Frame& f, int W, RECT* out, int* codes) {
  LONG st = GetWindowLongW(h, GWL_STYLE);
  int bw = (int)std::lround(40 * f.s), x = W - 1 - (int)std::lround(4 * f.s), T = title_h(f.s), n = 0;
  int want[3] = {HTCLOSE, (st & WS_MAXIMIZEBOX) ? HTMAXBUTTON : 0, (st & WS_MINIMIZEBOX) ? HTMINBUTTON : 0};
  for (int code : want) {
    if (!code) continue;
    out[n] = RECT{x - bw, 0, x, T};
    codes[n++] = code;
    x -= bw;
  }
  return n;
}

void paint_frame(HWND h, const Frame& f) {
  RECT wr;
  GetWindowRect(h, &wr);
  int W = wr.right - wr.left, H = wr.bottom - wr.top, T = title_h(f.s);
  if (W <= 0 || H <= 0) return;
  HDC wdc = GetWindowDC(h);
  if (!wdc) return;
  float s = (float)f.s;
  RECT br[3];
  int codes[3];
  int n = caption_buttons(h, f, W, br, codes);
  {
    Canvas c(wdc, RECT{0, 0, W, T});
    {
      G::Graphics g(c.dc);
      g.SetSmoothingMode(G::SmoothingModeAntiAlias);
      // Same lifted strip and seam as the player's menu bar, which is the main window's title bar.
      G::LinearGradientBrush strip(G::Point(0, 0), G::Point(0, T),
                                   col(mix(pal.bg, pal.text, pal.dark ? 0.045 : 0.02)), col(pal.bg));
      g.FillRectangle(&strip, 0, 0, W, T);
      G::Pen seam(col(pal.border, 190), 1);
      g.DrawLine(&seam, 0.f, T - 0.5f, (G::REAL)W, T - 0.5f);
      for (int i = 0; i < n; ++i) {
        const RECT& r = br[i];
        bool hot = f.hot == codes[i], down = hot && f.down == codes[i], close = codes[i] == HTCLOSE;
        G::RectF rf(r.left + 1.f, r.top + 4 * s, (G::REAL)(r.right - r.left) - 2.f, (G::REAL)(r.bottom - r.top) - 8 * s);
        if (hot)
          fill_round(g, rf, 6 * s,
                  close ? G::Color(down ? 255 : 235, 216, 52, 63)
                        : (pal.dark ? G::Color(down ? 44 : 26, 255, 255, 255) : G::Color(down ? 30 : 18, 0, 0, 0)));
        G::Color gc = hot ? (close ? G::Color(255, 255, 255, 255) : col(pal.text))
                          : col(f.active ? pal.muted : mix(pal.muted, pal.bg, 0.4));
        G::Pen pen(gc, 1.3f * s);
        float cx = (r.left + r.right) * 0.5f, cy = T * 0.5f, q = 4.5f * s;
        if (codes[i] == HTMINBUTTON) {
          g.DrawLine(&pen, cx - q, cy, cx + q, cy);
        } else if (codes[i] == HTMAXBUTTON) {
          if (IsZoomed(h)) {
            g.DrawRectangle(&pen, cx - q + 2 * s, cy - q, q * 2 - 2 * s, q * 2 - 2 * s);
            g.DrawRectangle(&pen, cx - q, cy - q + 2 * s, q * 2 - 2 * s, q * 2 - 2 * s);
          } else {
            g.DrawRectangle(&pen, cx - q, cy - q, q * 2, q * 2);
          }
        } else {
          g.DrawLine(&pen, cx - q, cy - q, cx + q, cy + q);
          g.DrawLine(&pen, cx - q, cy + q, cx + q, cy - q);
        }
      }
    }
    int isz = (int)std::lround(16 * s), ix = (int)std::lround(12 * s);
    HICON ic = (HICON)SendMessageW(h, WM_GETICON, ICON_SMALL, 0);
    if (!ic) ic = (HICON)GetClassLongPtrW(h, GCLP_HICONSM);
    if (ic) DrawIconEx(c.dc, ix, (T - isz) / 2, ic, isz, isz, 0, nullptr, DI_NORMAL);
    wchar_t title[256] = L"";
    GetWindowTextW(h, title, 256);
    RECT tr{ix + isz + (int)std::lround(9 * s), 0, (n ? br[n - 1].left : W) - (int)std::lround(8 * s), T};
    text_out(c.dc, font((int)std::lround(13 * s), true), title, tr, f.active ? pal.text : pal.muted, DT_LEFT);
  }
  HBRUSH edge = CreateSolidBrush(f.active ? mix(pal.border, pal.text, pal.dark ? 0.10 : 0.16) : pal.border);
  RECT all{0, 0, W, H};
  FrameRect(wdc, &all, edge);
  DeleteObject(edge);
  ReleaseDC(h, wdc);
}

bool caption_code(WPARAM w) { return w == HTCLOSE || w == HTMAXBUTTON || w == HTMINBUTTON; }

LRESULT CALLBACK frame_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
  Frame& f = *(Frame*)ref;
  switch (m) {
    case WM_NCCALCSIZE: {
      RECT* r = w ? &((NCCALCSIZE_PARAMS*)l)->rgrc[0] : (RECT*)l;
      r->left += 1;
      r->right -= 1;
      r->bottom -= 1;
      r->top += title_h(f.s);
      return 0;
    }
    case WM_NCPAINT: paint_frame(h, f); return 0;
    case WM_NCACTIVATE:
      // Claim the work is done: the default would paint a classic caption over the strip.
      f.active = w != FALSE;
      paint_frame(h, f);
      return TRUE;
    case WM_SETTEXT:
    case WM_SETICON: {
      LRESULT r = DefSubclassProc(h, m, w, l);
      paint_frame(h, f);
      return r;
    }
    case WM_NCHITTEST: {
      RECT wr;
      GetWindowRect(h, &wr);
      int x = GET_X_LPARAM(l) - wr.left, y = GET_Y_LPARAM(l) - wr.top;
      int W = wr.right - wr.left, H = wr.bottom - wr.top;
      if ((GetWindowLongW(h, GWL_STYLE) & WS_THICKFRAME) && !IsZoomed(h)) {
        int b = (int)std::lround(6 * f.s);
        bool left = x < b, right = x >= W - b, top = y < b, bottom = y >= H - b;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
      }
      if (y >= 0 && y < title_h(f.s)) {
        RECT br[3];
        int codes[3];
        int n = caption_buttons(h, f, W, br, codes);
        POINT p{x, y};
        for (int i = 0; i < n; ++i)
          if (PtInRect(&br[i], p)) return codes[i];
        return HTCAPTION;
      }
      LRESULT r = DefSubclassProc(h, m, w, l);
      return r == HTNOWHERE ? HTBORDER : r;
    }
    case WM_NCMOUSEMOVE: {
      if (!f.tracking) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, h, 0};
        TrackMouseEvent(&t);
        f.tracking = true;
      }
      int code = caption_code(w) ? (int)w : 0;
      if (code != f.hot) {
        f.hot = code;
        paint_frame(h, f);
      }
      break;
    }
    case WM_NCMOUSELEAVE:
      f.tracking = false;
      if (f.hot || f.down) {
        f.hot = f.down = 0;
        paint_frame(h, f);
      }
      break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
      if (caption_code(w)) {
        f.down = f.hot = (int)w;
        paint_frame(h, f);
        return 0;
      }
      break;
    case WM_NCLBUTTONUP:
      if (caption_code(w)) {
        bool fire = f.down == (int)w;
        f.down = 0;
        paint_frame(h, f);
        if (fire)
          PostMessageW(h, WM_SYSCOMMAND,
                       w == HTCLOSE ? SC_CLOSE : w == HTMINBUTTON ? SC_MINIMIZE : (IsZoomed(h) ? SC_RESTORE : SC_MAXIMIZE), 0);
        return 0;
      }
      break;
    case WM_GETMINMAXINFO: {
      // The 1 px frame would otherwise push a maximised window past the work area like a native border.
      LRESULT r = DefSubclassProc(h, m, w, l);
      auto* mm = (MINMAXINFO*)l;
      MONITORINFO mi{sizeof mi};
      GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
      mm->ptMaxPosition = POINT{mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top};
      mm->ptMaxSize = POINT{mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top};
      return r;
    }
    case WM_SIZE: {
      LRESULT r = DefSubclassProc(h, m, w, l);
      paint_frame(h, f);  // the maximise glyph follows the state
      return r;
    }
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, frame_proc, kFrameId);
      delete &f;
      break;
  }
  return DefSubclassProc(h, m, w, l);
}

void install_frame(HWND h, double scale) {
  auto* f = new Frame;
  f->s = scale > 0 ? scale : 1.0;
  SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) & ~(LONG_PTR)WS_CAPTION);
  SetWindowLongPtrW(h, GWL_EXSTYLE,
                    GetWindowLongPtrW(h, GWL_EXSTYLE) & ~(LONG_PTR)(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE));
  // DWM would otherwise compose its own frame over the strip painted in WM_NCPAINT.
  using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  static HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  static auto set = dwm ? (SetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr;
  if (set) {
    int policy = 1;  // DWMWA_NCRENDERING_POLICY = DWMNCRP_DISABLED
    set(h, 2, &policy, sizeof policy);
  }
  SetClassLongPtrW(h, GCL_STYLE, GetClassLongPtrW(h, GCL_STYLE) | CS_DROPSHADOW);
  SetWindowSubclass(h, frame_proc, kFrameId, (DWORD_PTR)f);
  SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// ---------------- fields ----------------
struct Field {
  Surface s;
  int glyph;
  bool focus = false;
};

int text_height(HWND h) {
  HDC dc = GetDC(h);
  HGDIOBJ of = SelectObject(dc, font_of(h) ? (HGDIOBJ)font_of(h) : GetStockObject(DEFAULT_GUI_FONT));
  TEXTMETRICW tm{};
  GetTextMetricsW(dc, &tm);
  SelectObject(dc, of);
  ReleaseDC(h, dc);
  return tm.tmHeight;
}

void paint_field(HWND h, const Field& f) {
  RECT wr, cr;
  GetWindowRect(h, &wr);
  GetClientRect(h, &cr);
  MapWindowPoints(h, nullptr, (POINT*)&cr, 2);
  OffsetRect(&cr, -wr.left, -wr.top);
  int W = wr.right - wr.left, H = wr.bottom - wr.top;
  if (W <= 0 || H <= 0) return;
  HDC dc = GetWindowDC(h);
  if (!dc) return;
  ExcludeClipRect(dc, cr.left, cr.top, cr.right, cr.bottom);
  {
    Canvas c(dc, RECT{0, 0, W, H});
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(surface(f.s)));
    field_shape(g, (float)W, (float)H, surface(f.s), f.focus, false);
    if (f.glyph >= 0)
      glyph(g, f.glyph, G::RectF(H * 0.27f, H * 0.27f, H * 0.46f, H * 0.46f), col(pal.muted),
            std::max(1.2f, H / 20.f));
  }
  ReleaseDC(h, dc);
}

LRESULT CALLBACK field_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
  Field& f = *(Field*)ref;
  switch (m) {
    case WM_NCCALCSIZE: {
      // Pad the text inside the outline and centre the single line vertically.
      RECT* r = w ? &((NCCALCSIZE_PARAMS*)l)->rgrc[0] : (RECT*)l;
      int H = r->bottom - r->top, th = text_height(h);
      int top = std::max(1, (H - th) / 2), bottom = std::max(1, H - th - top), side = std::clamp(H / 3, 4, 10);
      r->left += f.glyph >= 0 ? H - 2 : side;
      r->right -= side;
      r->top += top;
      r->bottom -= bottom;
      return 0;
    }
    case WM_NCPAINT: paint_field(h, f); return 0;
    case WM_NCHITTEST: return HTCLIENT;  // a click on the padding still places the caret
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
      LRESULT r = DefSubclassProc(h, m, w, l);
      f.focus = m == WM_SETFOCUS;
      paint_field(h, f);
      return r;
    }
    case WM_SETFONT: {
      LRESULT r = DefSubclassProc(h, m, w, l);
      SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      return r;
    }
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, field_proc, kFieldId);
      delete &f;
      break;
  }
  return DefSubclassProc(h, m, w, l);
}

// ---------------- drop-down lists ----------------
struct Combo {
  Surface s;
  bool hot = false;
};

void paint_combo(HWND h, HDC target, const Combo& cb) {
  RECT rc;
  GetClientRect(h, &rc);
  int W = rc.right, H = rc.bottom;
  if (W <= 0 || H <= 0) return;
  COLORREF around = surface(cb.s);
  bool open = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0, enabled = IsWindowEnabled(h) != FALSE;
  Canvas c(target, rc);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(around));
    field_shape(g, (float)W, (float)H, around, open || GetFocus() == h, cb.hot);
    float a = H * 0.42f;
    glyph(g, G_CHEVRON, G::RectF(W - H * 0.5f - a * 0.5f - 2, (H - a) * 0.5f, a, a),
          col(enabled ? pal.muted : mix(pal.muted, around, 0.5)), std::max(1.3f, H / 18.f));
  }
  wchar_t text[256] = L"";
  int sel = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
  if (sel >= 0 && SendMessageW(h, CB_GETLBTEXTLEN, sel, 0) < 256) SendMessageW(h, CB_GETLBTEXT, sel, (LPARAM)text);
  RECT tr{std::clamp(H / 3, 6, 12), 0, W - H, H};
  text_out(c.dc, font_of(h), text, tr, enabled ? pal.text : pal.muted, DT_LEFT);
}

LRESULT CALLBACK combo_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
  Combo& cb = *(Combo*)ref;
  switch (m) {
    case WM_PAINT: {
      // Windows 10 leaves a drop-down list's face light even in dark mode, so the whole face is ours.
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      paint_combo(h, dc, cb);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:
      if (!cb.hot) {
        cb.hot = true;
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        InvalidateRect(h, nullptr, FALSE);
      }
      break;
    case WM_MOUSELEAVE:
      cb.hot = false;
      InvalidateRect(h, nullptr, FALSE);
      break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
      LRESULT r = DefSubclassProc(h, m, w, l);
      InvalidateRect(h, nullptr, FALSE);
      return r;
    }
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, combo_proc, kComboId);
      delete &cb;
      break;
  }
  return DefSubclassProc(h, m, w, l);
}

LRESULT CALLBACK hover_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
  switch (m) {
    case WM_MOUSEMOVE:
      if (!GetPropW(h, L"uiHot")) {
        SetPropW(h, L"uiHot", (HANDLE)1);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        InvalidateRect(h, nullptr, FALSE);
      }
      break;
    case WM_MOUSELEAVE:
      RemovePropW(h, L"uiHot");
      InvalidateRect(h, nullptr, FALSE);
      break;
    case WM_LBUTTONDBLCLK:
      m = WM_LBUTTONDOWN;  // a quick second click is another click, not a swallowed double-click
      break;
    case WM_ERASEBKGND: return 1;
    case WM_NCDESTROY:
      RemovePropW(h, L"uiHot");
      RemoveWindowSubclass(h, hover_proc, kHoverId);
      break;
  }
  return DefSubclassProc(h, m, w, l);
}

}  // namespace

// ---------------- public: windows ----------------
HWND create(const wchar_t* cls, const wchar_t* title, int cw, int ch, HWND owner, void* param, double scale,
            DWORD style) {
  if (scale <= 0) scale = 1.0;
  HWND h = CreateWindowExW(0, cls, title, WS_POPUP | WS_SYSMENU | WS_CLIPCHILDREN | style, 0, 0, cw + 2,
                           ch + title_h(scale) + 1, owner, nullptr, GetModuleHandleW(nullptr), param);
  if (!h) return nullptr;
  install_frame(h, scale);
  set_client(h, cw, ch);  // a thick frame changed the client during WM_CREATE; settle it now
  center(h, owner);
  return h;
}

void set_client(HWND h, int cw, int ch) {
  RECT wr, cr;
  GetWindowRect(h, &wr);
  GetClientRect(h, &cr);
  SetWindowPos(h, nullptr, 0, 0, cw + (wr.right - wr.left) - cr.right, ch + (wr.bottom - wr.top) - cr.bottom,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void center(HWND h, HWND owner) {
  RECT wr, ref;
  GetWindowRect(h, &wr);
  int w = wr.right - wr.left, hh = wr.bottom - wr.top;
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(owner ? owner : h, MONITOR_DEFAULTTONEAREST), &mi);
  if (owner && IsWindowVisible(owner) && !IsIconic(owner)) GetWindowRect(owner, &ref);
  else ref = mi.rcWork;
  int x = ref.left + (ref.right - ref.left - w) / 2, y = ref.top + (ref.bottom - ref.top - hh) / 2;
  x = std::clamp(x, (int)mi.rcWork.left, std::max((int)mi.rcWork.left, (int)mi.rcWork.right - w));
  y = std::clamp(y, (int)mi.rcWork.top, std::max((int)mi.rcWork.top, (int)mi.rcWork.bottom - hh));
  SetWindowPos(h, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------- public: controls ----------------
void field(HWND e, Surface s, int glyph) {
  if (!e) return;
  SetWindowLongPtrW(e, GWL_EXSTYLE, GetWindowLongPtrW(e, GWL_EXSTYLE) & ~(LONG_PTR)WS_EX_CLIENTEDGE);
  SetWindowLongPtrW(e, GWL_STYLE, GetWindowLongPtrW(e, GWL_STYLE) & ~(LONG_PTR)WS_BORDER);
  DWORD_PTR old = 0;
  if (GetWindowSubclass(e, field_proc, kFieldId, &old) && old) {
    ((Field*)old)->s = s;
    ((Field*)old)->glyph = glyph;
  } else {
    SetWindowSubclass(e, field_proc, kFieldId, (DWORD_PTR) new Field{s, glyph});
  }
  SetWindowPos(e, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void combo(HWND box, Surface s, int height) {
  if (!box) return;
  DWORD_PTR old = 0;
  if (GetWindowSubclass(box, combo_proc, kComboId, &old) && old) ((Combo*)old)->s = s;
  else SetWindowSubclass(box, combo_proc, kComboId, (DWORD_PTR) new Combo{s});
  if (height > 0) SendMessageW(box, CB_SETITEMHEIGHT, (WPARAM)-1, std::max(8, height - 6));
  InvalidateRect(box, nullptr, FALSE);
}

void hover(HWND b) {
  if (b) SetWindowSubclass(b, hover_proc, kHoverId, 0);
}

bool hot(HWND b) { return GetPropW(b, L"uiHot") != nullptr; }

void skin(HWND parent, Surface s) {
  struct Ctx { Surface s; } ctx{s};
  EnumChildWindows(parent, [](HWND c, LPARAM p) -> BOOL {
    Surface s = ((Ctx*)p)->s;
    wchar_t cls[32] = L"";
    GetClassNameW(c, cls, 32);
    LONG st = GetWindowLongW(c, GWL_STYLE);
    if (!_wcsicmp(cls, L"EDIT") && !(st & ES_MULTILINE)) field(c, s);
    else if (!_wcsicmp(cls, L"COMBOBOX") && (st & 3) == CBS_DROPDOWNLIST) combo(c, s);
    else if (!_wcsicmp(cls, L"BUTTON") && (st & BS_TYPEMASK) == BS_OWNERDRAW) hover(c);
    return TRUE;
  }, (LPARAM)&ctx);
}

// One brush per surface, remade when the palette changes; WM_CTLCOLOR* answers must outlive the call.
static HBRUSH surface_brush(Surface s) {
  static HBRUSH brush[3] = {};
  static COLORREF made[3] = {CLR_INVALID, CLR_INVALID, CLR_INVALID};
  COLORREF c = surface(s);
  if (made[s] != c) {
    if (brush[s]) DeleteObject(brush[s]);
    brush[s] = CreateSolidBrush(c);
    made[s] = c;
  }
  return brush[s];
}

LRESULT ctl_field(HDC dc) {
  SetTextColor(dc, pal.text);
  SetBkColor(dc, pal.bg);
  return (LRESULT)surface_brush(BG);
}

LRESULT ctl_label(HWND c, HDC dc) {
  SetTextColor(dc, GetPropW(c, L"uiMuted") ? pal.muted : pal.text);
  SetBkColor(dc, pal.panel);
  return (LRESULT)surface_brush(PANEL);
}

void paint_panel(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT r;
  GetClientRect(h, &r);
  {
    Canvas c(dc, r);
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(pal.panel));
    int footer = (int)(INT_PTR)GetPropW(h, L"uiFooter");
    if (footer > 0) {
      G::SolidBrush rule(col(pal.border));
      g.FillRectangle(&rule, 0, footer, (INT)r.right, 1);
    }
    struct Ctx { HWND parent; G::Graphics* g; } ctx{h, &g};
    EnumChildWindows(h, [](HWND ch, LPARAM p) -> BOOL {
      auto* x = (Ctx*)p;
      if (GetParent(ch) != x->parent || !GetPropW(ch, L"uiWell") || !IsWindowVisible(ch)) return TRUE;
      RECT cr;
      GetWindowRect(ch, &cr);
      MapWindowPoints(nullptr, x->parent, (POINT*)&cr, 2);
      InflateRect(&cr, 8, 8);
      G::RectF rf(cr.left + 0.5f, cr.top + 0.5f, (float)(cr.right - cr.left - 1), (float)(cr.bottom - cr.top - 1));
      fill_round(*x->g, rf, 8, col(pal.bg));
      line_round(*x->g, rf, 8, col(pal.border), 1.f);
      return TRUE;
    }, (LPARAM)&ctx);
  }
  EndPaint(h, &ps);
}

void list_row(const DRAWITEMSTRUCT* di) {
  RECT r = di->rcItem;
  int W = r.right - r.left, H = r.bottom - r.top;
  if (W <= 0 || H <= 0) return;
  if (di->itemID == (UINT)-1) {
    FillRect(di->hDC, &r, surface_brush(BG));
    return;
  }
  bool sel = (di->itemState & ODS_SELECTED) != 0;
  int len = (int)SendMessageW(di->hwndItem, LB_GETTEXTLEN, di->itemID, 0);
  std::vector<wchar_t> text(len > 0 ? len + 1 : 1, L'\0');
  if (len > 0) SendMessageW(di->hwndItem, LB_GETTEXT, di->itemID, (LPARAM)text.data());
  Canvas c(di->hDC, r);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(pal.bg));
    if (sel) fill_round(g, G::RectF(0.5f, 1.f, W - 1.f, H - 2.f), std::min(7.f, H * 0.25f),
                        col(mix(pal.bg, pal.accent, pal.dark ? 0.24 : 0.13)));
  }
  text_out(c.dc, font_of(di->hwndItem), text.data(), RECT{10, 0, W - 8, H}, pal.text, DT_LEFT);
}

void button(const DRAWITEMSTRUCT* di, Surface s, Kind kind, int glyphId) {
  RECT r = di->rcItem;
  int W = r.right - r.left, H = r.bottom - r.top;
  if (W <= 0 || H <= 0) return;
  bool down = (di->itemState & ODS_SELECTED) != 0, off = (di->itemState & ODS_DISABLED) != 0;
  bool focus = (di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT);
  bool hov = hot(di->hwndItem) && !off;
  COLORREF around = surface(s), fg = pal.text;
  wchar_t text[256] = L"";
  GetWindowTextW(di->hwndItem, text, 256);
  HFONT f = font_of(di->hwndItem);
  Canvas c(di->hDC, r);
  // Glyph and label are centred together, so measure the label first.
  SIZE ts{};
  HGDIOBJ of = SelectObject(c.dc, f ? (HGDIOBJ)f : GetStockObject(DEFAULT_GUI_FONT));
  if (text[0]) GetTextExtentPoint32W(c.dc, text, (int)wcslen(text), &ts);
  SelectObject(c.dc, of);
  float gs = std::round(H * 0.5f), gap = text[0] && glyphId >= 0 ? std::round(H * 0.22f) : 0.f;
  float content = (glyphId >= 0 ? gs : 0) + gap + std::min<float>((float)ts.cx, W - H * 0.6f);
  float x0 = kind == FIELD ? std::round(H * 0.38f) : std::round((W - content) * 0.5f);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(around));
    G::RectF rf(0.5f, 0.5f, W - 1.f, H - 1.f);
    bool pill = kind == CHIP || kind == CHIP_ON;
    float rad = pill ? (H - 1) * 0.5f : std::min(8.f, H * 0.27f);
    switch (kind) {
      case PRIMARY: {
        // The icon's own run, cyan-tinted to navy-tinted accent, on the one affirmative action.
        COLORREF c0 = mix(pal.accent, kCyan, 0.28), c1 = pal.accent, c2 = mix(pal.accent, kNavy, 0.30);
        if (off) c0 = c1 = c2 = mix(around, pal.text, 0.12);
        else if (down) { c0 = mix(c0, kNavy, 0.2); c1 = mix(c1, kNavy, 0.2); c2 = mix(c2, kNavy, 0.2); }
        else if (hov) { c0 = mix(c0, RGB(255, 255, 255), 0.12); c1 = mix(c1, RGB(255, 255, 255), 0.12); c2 = mix(c2, RGB(255, 255, 255), 0.12); }
        G::LinearGradientBrush br(rf, col(c0), col(c2), G::LinearGradientModeForwardDiagonal);
        G::Color stops[3] = {col(c0), col(c1), col(c2)};
        G::REAL pos[3] = {0.f, 0.5f, 1.f};
        br.SetInterpolationColors(stops, pos, 3);
        fill_round(g, rf, rad, br);
        fg = off ? pal.muted : (light(c1) ? RGB(0x06, 0x18, 0x1C) : RGB(0xFF, 0xFF, 0xFF));
        break;
      }
      case SECONDARY: {
        double t = (pal.dark ? 0.075 : 0.05) + (hov ? 0.045 : 0) + (down ? 0.06 : 0);
        fill_round(g, rf, rad, col(mix(around, pal.text, t)));
        line_round(g, rf, rad, col(mix(around, pal.text, pal.dark ? 0.15 : 0.17)), 1.f);
        fg = off ? mix(pal.muted, around, 0.35) : pal.text;
        break;
      }
      case GHOST:
        if (hov || down) fill_round(g, rf, rad, col(mix(around, pal.text, down ? 0.13 : 0.075)));
        fg = off ? mix(pal.muted, around, 0.35) : (hov ? pal.text : pal.muted);
        break;
      case CHIP:
        if (hov || down) fill_round(g, rf, rad, col(mix(around, pal.text, down ? 0.12 : 0.07)));
        line_round(g, rf, rad, col(mix(around, pal.text, 0.20)), 1.f);
        fg = hov ? pal.text : pal.muted;
        break;
      case CHIP_ON:
        fill_round(g, rf, rad, col(mix(around, pal.accent, pal.dark ? 0.30 : 0.14)));
        line_round(g, rf, rad, col(pal.accent), 1.f);
        fg = pal.dark ? RGB(0xFF, 0xFF, 0xFF) : pal.accent;
        break;
      case FIELD:
        field_shape(g, (float)W, (float)H, around, down, hov);
        break;
    }
    if (focus) line_round(g, G::RectF(1.5f, 1.5f, W - 3.f, H - 3.f), std::max(1.f, rad - 1.f), col(pal.accent, 210), 1.5f);
    if (glyphId >= 0)
      glyph(g, glyphId, G::RectF(x0, (H - gs) * 0.5f, gs, gs), col(fg), std::max(1.3f, H / 19.f));
  }
  if (text[0]) {
    RECT tr{(LONG)(x0 + (glyphId >= 0 ? gs + gap : 0)), 0, W - (LONG)std::round(H * 0.3f), H};
    if (kind != FIELD && glyphId < 0) tr = RECT{(LONG)std::round(H * 0.3f), 0, W - (LONG)std::round(H * 0.3f), H};
    text_out(c.dc, f, text, tr, fg, kind == FIELD || glyphId >= 0 ? DT_LEFT : DT_CENTER);
  }
}

void toggle(const DRAWITEMSTRUCT* di, Surface s, bool on) {
  RECT r = di->rcItem;
  int W = r.right - r.left, H = r.bottom - r.top;
  if (W <= 0 || H <= 0) return;
  bool off = (di->itemState & ODS_DISABLED) != 0, hov = hot(di->hwndItem) && !off;
  bool focus = (di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT);
  COLORREF around = surface(s);
  wchar_t text[256] = L"";
  GetWindowTextW(di->hwndItem, text, 256);
  // The switch sits at the right end; a label, when the control has one, reads from the left.
  float sh = (float)std::min(H - 2, text[0] ? (int)std::lround(H * 0.78) : H - 2);
  float sw = std::min((float)W - 2, std::round(sh * 1.8f));
  G::RectF tr(W - sw - 1.f, (H - sh) * 0.5f, sw, sh);
  Canvas c(di->hDC, r);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(col(around));
    float rad = sh * 0.5f;
    if (on) {
      COLORREF a = hov ? mix(pal.accent, RGB(255, 255, 255), 0.10) : pal.accent;
      G::LinearGradientBrush br(G::PointF(tr.X - 1, 0), G::PointF(tr.X + tr.Width + 1, 0), col(mix(a, kCyan, 0.35)), col(a));
      fill_round(g, tr, rad, br);
    } else {
      fill_round(g, tr, rad, col(mix(around, pal.text, (pal.dark ? 0.17 : 0.20) + (hov ? 0.06 : 0))));
    }
    float d = std::round(sh - std::max(4.f, sh * 0.26f)), inset = (sh - d) * 0.5f;
    float kx = on ? tr.X + tr.Width - inset - d : tr.X + inset, ky = tr.Y + inset;
    G::SolidBrush shade(G::Color(on ? 60 : 40, 0, 0, 0));
    g.FillEllipse(&shade, kx, ky + 0.8f, d, d);
    G::SolidBrush knob(on || !pal.dark ? G::Color(255, 255, 255, 255) : col(mix(pal.text, around, 0.18)));
    g.FillEllipse(&knob, kx, ky, d, d);
    if (focus) line_round(g, G::RectF(tr.X - 1.5f, tr.Y - 1.5f, tr.Width + 3.f, tr.Height + 3.f), rad + 1.5f, col(pal.accent, 210), 1.5f);
  }
  if (text[0])
    text_out(c.dc, font_of(di->hwndItem), text, RECT{0, 0, (LONG)tr.X - (LONG)std::round(H * 0.4f), H},
             off ? pal.muted : pal.text, DT_LEFT);
}

LRESULT slider(const NMCUSTOMDRAW* cd, Surface s) {
  if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
  if (cd->dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
  HWND tb = cd->hdr.hwndFrom;
  COLORREF around = surface(s);
  if (cd->dwItemSpec == TBCD_TICS) return CDRF_SKIPDEFAULT;
  if (cd->dwItemSpec == TBCD_CHANNEL) {
    RECT thumb{};
    SendMessageW(tb, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
    const RECT& ch = cd->rc;
    float mid = (ch.top + ch.bottom) * 0.5f, t = 4.f, x0 = ch.left + 2.f, x1 = ch.right - 2.f;
    float xt = std::clamp((thumb.left + thumb.right) * 0.5f, x0, x1);
    G::Graphics g(cd->hdc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    fill_round(g, G::RectF(x0, mid - t * 0.5f, x1 - x0, t), t * 0.5f, col(mix(around, pal.text, pal.dark ? 0.15 : 0.13)));
    if (xt > x0 + 0.5f) {
      // One brush across the whole channel keeps each point's colour fixed while the thumb moves.
      G::LinearGradientBrush br(G::PointF(x0 - 1, 0), G::PointF(x1 + 1, 0), col(mix(pal.accent, kCyan, 0.55)), col(pal.accent));
      fill_round(g, G::RectF(x0, mid - t * 0.5f, xt - x0, t), t * 0.5f, br);
    }
    return CDRF_SKIPDEFAULT;
  }
  if (cd->dwItemSpec == TBCD_THUMB) {
    const RECT& th = cd->rc;
    float cx = (th.left + th.right) * 0.5f, cy = (th.top + th.bottom) * 0.5f, d = 15.f;
    bool active = (cd->uItemState & (CDIS_SELECTED | CDIS_HOT)) != 0;
    G::Graphics g(cd->hdc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    G::SolidBrush shade(G::Color(70, 0, 0, 0));
    g.FillEllipse(&shade, cx - d * 0.5f, cy - d * 0.5f + 1.f, d, d);
    G::SolidBrush knob(G::Color(255, 255, 255, 255));
    g.FillEllipse(&knob, cx - d * 0.5f, cy - d * 0.5f, d, d);
    G::Pen ring(active ? col(pal.accent) : col(mix(pal.accent, RGB(255, 255, 255), 0.45)), active ? 2.f : 1.f);
    g.DrawEllipse(&ring, cx - d * 0.5f + 0.5f, cy - d * 0.5f + 0.5f, d - 1.f, d - 1.f);
    return CDRF_SKIPDEFAULT;
  }
  return CDRF_DODEFAULT;
}

// ---------------- icons ----------------
void glyph(G::Graphics& g, int id, const G::RectF& box, const G::Color& c, float stroke) {
  const float k = box.Width / 24.f;
  auto X = [&](float x) { return box.X + x * k; };
  auto Y = [&](float y) { return box.Y + y * k; };
  G::GraphicsPath p;
  auto poly = [&](std::initializer_list<float> xy, bool close = false) {
    std::vector<G::PointF> pts;
    for (auto it = xy.begin(); it + 1 < xy.end(); it += 2) pts.push_back(G::PointF(X(*it), Y(*(it + 1))));
    p.StartFigure();
    p.AddLines(pts.data(), (INT)pts.size());
    if (close) p.CloseFigure();
  };
  auto arc = [&](float cx, float cy, float r, float a0, float sweep) {
    p.AddArc(X(cx - r), Y(cy - r), 2 * r * k, 2 * r * k, a0, sweep);
  };
  auto circle = [&](float cx, float cy, float r) {
    p.StartFigure();
    p.AddEllipse(X(cx - r), Y(cy - r), 2 * r * k, 2 * r * k);
  };
  auto rrect = [&](float x0, float y0, float x1, float y1, float r) {
    p.StartFigure();
    rounded(p, G::RectF(X(x0), Y(y0), (x1 - x0) * k, (y1 - y0) * k), r * k);
  };
  bool fill = false;
  switch (id) {
    case G_PREV: poly({6, 6, 6, 18}); poly({18, 6.5f, 9.5f, 12, 18, 17.5f}, true); break;
    case G_NEXT: poly({18, 6, 18, 18}); poly({6, 6.5f, 14.5f, 12, 6, 17.5f}, true); break;
    case G_BACK:  // a circle running anticlockwise, the head at the top
      p.StartFigure(); arc(12, 13, 7.5f, -90, 270);
      poly({14.8f, 2.9f, 12, 5.5f, 14.8f, 8.1f});
      break;
    case G_FWD:
      p.StartFigure(); arc(12, 13, 7.5f, -90, -270);
      poly({9.2f, 2.9f, 12, 5.5f, 9.2f, 8.1f});
      break;
    case G_PLAY: poly({8, 5.5f, 18.5f, 12, 8, 18.5f}, true); fill = true; break;
    case G_LOOP:
      p.StartFigure(); p.AddLine(X(4), Y(12), X(4), Y(10)); arc(7, 10, 3, 180, 90); p.AddLine(X(7), Y(7), X(19), Y(7));
      poly({16.5f, 4.5f, 19, 7, 16.5f, 9.5f});
      p.StartFigure(); p.AddLine(X(20), Y(12), X(20), Y(14)); arc(17, 14, 3, 0, 90); p.AddLine(X(17), Y(17), X(5), Y(17));
      poly({7.5f, 14.5f, 5, 17, 7.5f, 19.5f});
      break;
    case G_VOL:
    case G_MUTE:
      poly({3.5f, 9.5f, 7, 9.5f, 11.5f, 5.5f, 11.5f, 18.5f, 7, 14.5f, 3.5f, 14.5f}, true);
      if (id == G_VOL) {
        p.StartFigure(); arc(11.5f, 12, 4, -50, 100);
        p.StartFigure(); arc(11.5f, 12, 7.5f, -50, 100);
      } else {
        poly({15.5f, 9.5f, 20.5f, 14.5f});
        poly({20.5f, 9.5f, 15.5f, 14.5f});
      }
      break;
    case G_GEAR: {
      // Six broad teeth stay readable as an outline at 18 px; eight thin ones blur into a disc.
      const int teeth = 6;
      const float ro = 10.f, ri = 7.4f, step = 6.2831853f / teeth;
      std::vector<G::PointF> pts;
      for (int t = 0; t < teeth; ++t) {
        auto at = [&](float f, float rad) {
          float a = (t + f) * step - 1.5707963f;
          return G::PointF(X(12 + rad * std::cos(a)), Y(12 + rad * std::sin(a)));
        };
        pts.push_back(at(-0.06f, ri));
        pts.push_back(at(0.10f, ro));
        pts.push_back(at(0.40f, ro));
        pts.push_back(at(0.56f, ri));
      }
      p.StartFigure();
      p.AddPolygon(pts.data(), (INT)pts.size());
      circle(12, 12, 3);
      break;
    }
    case G_FULLSCREEN:
      poly({4, 9, 4, 4, 9, 4}); poly({15, 4, 20, 4, 20, 9});
      poly({20, 15, 20, 20, 15, 20}); poly({9, 20, 4, 20, 4, 15});
      break;
    case G_ROTL:  // a quarter turn around the corner of a picture
      p.StartFigure(); arc(11, 11, 6, 270, -90);
      poly({2.5f, 8.5f, 5, 11, 7.5f, 8.5f});
      rrect(9, 9, 19.5f, 19.5f, 1.5f);
      break;
    case G_ROTR:
      p.StartFigure(); arc(13, 11, 6, 270, 90);
      poly({16.5f, 8.5f, 19, 11, 21.5f, 8.5f});
      rrect(4.5f, 9, 15, 19.5f, 1.5f);
      break;
    case G_CROP: poly({7, 3, 7, 17, 21, 17}); poly({3, 7, 17, 7, 17, 21}); break;
    case G_SLIDERS:
      poly({4, 7, 12, 7}); circle(14.5f, 7, 2.3f); poly({17, 7, 20, 7});
      poly({4, 12, 6.5f, 12}); circle(9, 12, 2.3f); poly({11.5f, 12, 20, 12});
      poly({4, 17, 11, 17}); circle(13.5f, 17, 2.3f); poly({16, 17, 20, 17});
      break;
    case G_WAVE:
      poly({4, 10.5f, 4, 13.5f}); poly({8, 7.5f, 8, 16.5f}); poly({12, 4, 12, 20});
      poly({16, 8, 16, 16}); poly({20, 10.5f, 20, 13.5f});
      break;
    case G_EXPORT:
      poly({12, 4, 12, 14.5f}); poly({8, 10.5f, 12, 14.5f, 16, 10.5f});
      poly({5, 15.5f, 5, 19.5f, 19, 19.5f, 19, 15.5f});
      break;
    case G_CLOSE: poly({6, 6, 18, 18}); poly({18, 6, 6, 18}); break;
    case G_CHEVRON: poly({7, 9.5f, 12, 14.5f, 17, 9.5f}); break;
    case G_CHEVRON_LEFT: poly({14.5f, 6, 8.5f, 12, 14.5f, 18}); break;
    case G_SEARCH: circle(10.5f, 10.5f, 6.5f); poly({15.5f, 15.5f, 20.5f, 20.5f}); break;
    case G_FOLDER: poly({3.5f, 18.5f, 3.5f, 6, 9, 6, 11, 8.5f, 20.5f, 8.5f, 20.5f, 18.5f}, true); break;
    case G_CHECK: poly({5, 12.5f, 9.5f, 17, 19, 7}); break;
    case G_KEYBOARD:
      rrect(3, 6, 21, 18, 2.5f);
      for (float x : {7.f, 10.33f, 13.67f, 17.f}) poly({x - 0.3f, 10, x + 0.3f, 10});
      poly({8, 14, 16, 14});
      break;
    case G_LAYOUT: rrect(3.5f, 4.5f, 20.5f, 19.5f, 2.5f); poly({3.5f, 9, 20.5f, 9}); poly({9.5f, 9, 9.5f, 19.5f}); break;
    case G_PLAYCIRCLE: circle(12, 12, 9); poly({10, 8.5f, 15.5f, 12, 10, 15.5f}, true); break;
    case G_MONITOR: rrect(3, 4.5f, 21, 16, 2); poly({8.5f, 20, 15.5f, 20}); poly({12, 16, 12, 20}); break;
    case G_CHIP:
      rrect(6.5f, 6.5f, 17.5f, 17.5f, 2); rrect(10, 10, 14, 14, 0.8f);
      for (float v : {10.f, 14.f}) {
        poly({v, 3.5f, v, 6.5f}); poly({v, 17.5f, v, 20.5f});
        poly({3.5f, v, 6.5f, v}); poly({17.5f, v, 20.5f, v});
      }
      break;
    case G_DATABASE:
      p.StartFigure(); p.AddEllipse(X(5), Y(3.5f), 14 * k, 5 * k);
      poly({5, 6, 5, 18}); poly({19, 6, 19, 18});
      p.StartFigure(); p.AddArc(X(5), Y(9.5f), 14 * k, 5 * k, 0, 180);
      p.StartFigure(); p.AddArc(X(5), Y(15.5f), 14 * k, 5 * k, 0, 180);
      break;
    case G_BOLT: poly({13, 3, 5.5f, 13.5f, 11.5f, 13.5f, 10.5f, 21, 18.5f, 10, 12.5f, 10}, true); break;
    case G_CONVERT:
      poly({4, 8.5f, 18, 8.5f}); poly({15, 5.5f, 18, 8.5f, 15, 11.5f});
      poly({20, 15.5f, 6, 15.5f}); poly({9, 12.5f, 6, 15.5f, 9, 18.5f});
      break;
    case G_CAPTIONS:
      rrect(3, 5, 21, 19, 2.5f);
      poly({6.5f, 12, 12.5f, 12}); poly({14.5f, 12, 17.5f, 12});
      poly({6.5f, 15.5f, 9.5f, 15.5f}); poly({11.5f, 15.5f, 17.5f, 15.5f});
      break;
    case G_PULSE: poly({3, 12, 7, 12, 10, 5, 14, 19, 17, 12, 21, 12}); break;
    case G_SHIELD:
      p.StartFigure();
      p.AddLine(X(12), Y(3), X(19.5f), Y(5.8f));
      p.AddLine(X(19.5f), Y(5.8f), X(19.5f), Y(11.5f));
      p.AddBezier(X(19.5f), Y(11.5f), X(19.5f), Y(16.5f), X(16), Y(19.5f), X(12), Y(21));
      p.AddBezier(X(12), Y(21), X(8), Y(19.5f), X(4.5f), Y(16.5f), X(4.5f), Y(11.5f));
      p.AddLine(X(4.5f), Y(11.5f), X(4.5f), Y(5.8f));
      p.CloseFigure();
      break;
    case G_CODE: poly({8.5f, 7, 3.5f, 12, 8.5f, 17}); poly({15.5f, 7, 20.5f, 12, 15.5f, 17}); poly({13.5f, 5, 10.5f, 19}); break;
    default: return;
  }
  G::SmoothingMode sm = g.GetSmoothingMode();
  g.SetSmoothingMode(G::SmoothingModeAntiAlias);
  G::Pen pen(c, stroke);
  pen.SetLineCap(G::LineCapRound, G::LineCapRound, G::DashCapRound);
  pen.SetLineJoin(G::LineJoinRound);
  if (fill) {
    G::SolidBrush b(c);
    g.FillPath(&b, &p);
  }
  g.DrawPath(&pen, &p);
  g.SetSmoothingMode(sm);
}

}  // namespace ui
