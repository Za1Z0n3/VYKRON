#include "app.h"
// ---- top bar / menu state ----

static int openMenuIndex = -1;
static const wchar_t* gMenuNames[7] = {L"File", L"Playback", L"Video", L"Audio", L"Subtitles", L"View", L"Tools"};

struct MenuState {
  int hover = -1, pressed = -1;
  RECT items[7]{};
  RECT windowButtons[3]{};  // minimise, maximise, close: hit codes 7..9
  DIB frame;
};

static MenuState* menu_state(HWND h) { return (MenuState*)GetWindowLongPtrW(h, GWLP_USERDATA); }

static void paint_menu(HWND h, MenuState& st) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT r;
  GetClientRect(h, &r);
  int W = r.right, H = r.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(st.frame, dc, W, H)) { EndPaint(h, &ps); return; }
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)st.frame.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    // A slightly lifted strip reads as the window's title area without a native caption.
    Gdiplus::LinearGradientBrush strip(Gdiplus::Point(0, 0), Gdiplus::Point(0, H),
                                       gp(blend_color(C_BG, C_TEXT, darkTheme ? 0.045 : 0.02)),
                                       gp(C_BG));
    g.FillRectangle(&strip, 0, 0, W, H);
    Gdiplus::Pen seam(gp(C_BORDER, 190), 1);
    g.DrawLine(&seam, 0.f, (Gdiplus::REAL)H - 0.5f, (Gdiplus::REAL)W, (Gdiplus::REAL)H - 0.5f);
    const ChromeFonts& f = chrome_fonts();

    // Brand: the application icon (theme aware) instead of a letter, then the name and version.
    int isz = px(20), ix = px(11);
    float x = (float)(ix + isz + px(8));
    draw_text(g, L"VYKRON", f.brand, Gdiplus::RectF(x, 0, px(76), (Gdiplus::REAL)H), gp(C_TEXT),
              Gdiplus::StringAlignmentNear, false);
    x += px(62);
    draw_text(g, from_utf8(VYKRON_VERSION), f.monoSmall, Gdiplus::RectF(x, px(1), px(40), (Gdiplus::REAL)H),
              gp(C_DIM), Gdiplus::StringAlignmentNear, false);
    x += px(52);

    for (int i = 0; i < 7; ++i) {
      std::wstring label = gMenuNames[i];
      Gdiplus::RectF b;
      g.MeasureString(label.c_str(), (INT)label.size(), &f.sm, Gdiplus::PointF(0, 0), &b);
      int iw = (int)std::ceil(b.Width) + px(20);
      RECT ir{(int)x, px(3), (int)x + iw, H - px(3)};
      st.items[i] = ir;
      bool hot = st.hover == i || openMenuIndex == i;
      if (hot) fill_round(g, rectf(ir), px(6), openMenuIndex == i ? gp(C_RAISED) : gp(C_RAISED, 150));
      draw_text(g, label, f.sm, rectf(ir),
                openMenuIndex == i ? gp(C_TEXT) : (hot ? gp(C_TEXT) : gp(C_MUTED)),
                Gdiplus::StringAlignmentCenter);
      x += iw + px(1);
    }

    // This bar is the title bar: caption buttons and the document title live on the right.
    int bw = px(38), bx = W - 3 * bw - px(6);
    for (int i = 0; i < 3; ++i) st.windowButtons[i] = RECT{bx + i * bw, 0, bx + (i + 1) * bw, H};
    wchar_t title[512] = L"";
    GetWindowTextW(hwnd, title, 512);
    float tx = std::max(x + px(20), (float)bx - px(12) - px(420));
    if (bx - px(12) - tx > px(40))
      draw_text(g, title, f.sm, Gdiplus::RectF(tx, 0, bx - px(12) - tx, (Gdiplus::REAL)H), gp(C_DIM),
                Gdiplus::StringAlignmentFar);

    for (int i = 0; i < 3; ++i) {
      RECT br = st.windowButtons[i];
      br.top += px(3); br.bottom -= px(3); br.left += px(1); br.right -= px(1);
      bool hot = st.hover == 7 + i;
      if (hot)
        fill_round(g, rectf(br), px(6),
                   i == 2 ? Gdiplus::Color(235, 216, 52, 63)
                          : (darkTheme ? Gdiplus::Color(26, 255, 255, 255) : Gdiplus::Color(18, 0, 0, 0)));
      Gdiplus::Color gc = hot ? (i == 2 ? Gdiplus::Color(255, 255, 255, 255) : gp(C_TEXT)) : gp(C_MUTED);
      Gdiplus::Pen pen(gc, px(1.3f));
      float cx = (br.left + br.right) * 0.5f, cy = (br.top + br.bottom) * 0.5f, q = px(4.5f);
      if (i == 0) g.DrawLine(&pen, cx - q, cy, cx + q, cy);
      else if (i == 1) {
        if (IsZoomed(hwnd)) {
          g.DrawRectangle(&pen, cx - q + px(2), cy - q, q * 2 - px(2), q * 2 - px(2));
          g.DrawRectangle(&pen, cx - q, cy - q + px(2), q * 2 - px(2), q * 2 - px(2));
        } else {
          g.DrawRectangle(&pen, cx - q + px(0.5f), cy - q + px(0.5f), q * 2, q * 2);
        }
      } else {
        g.DrawLine(&pen, cx - q, cy - q, cx + q, cy + q);
        g.DrawLine(&pen, cx - q, cy + q, cx + q, cy - q);
      }
    }
  }
  DrawIconEx(st.frame.dc, px(11), (H - px(20)) / 2, app_icon_n(px(20)), px(20), px(20), 0, nullptr, DI_NORMAL);
  BitBlt(dc, 0, 0, W, H, st.frame.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static int menu_hit(MenuState& st, POINT p) {
  for (int i = 0; i < 7; ++i)
    if (PtInRect(&st.items[i], p)) return i;
  for (int i = 0; i < 3; ++i)
    if (PtInRect(&st.windowButtons[i], p)) return 7 + i;
  return -1;
}

// ---- custom popup menus ----
// The native HMENU stays the model: dynamic items, checks, ids and submenus are all read back from it,
// so every existing menu keeps working. Only drawing, hit testing and the open animation are ours.
struct MenuRow {
  std::wstring label, accel;
  HMENU sub = nullptr;
  UINT id = 0, flags = 0;
  bool sep = false;
  RECT r{};
};

struct MenuPopup {
  HMENU menu = nullptr;
  HWND self = nullptr;
  std::vector<MenuRow> items;
  int hover = -1, pressed = -1, anim = 0;
  DIB frame;
};

static MenuPopup* gMenuLevels[6];
static int gMenuDepth = 0;
static HMENU gMenuRoot = nullptr;
static int gMenuBarIndex = -1, gLastMenuBarIndex = -1;
static DWORD gLastMenuClose = 0;
static bool gMenuClosing = false;

static bool is_menu_window(HWND w) {
  wchar_t cls[32] = L"";
  return w && GetClassNameW(w, cls, 32) > 0 && !wcscmp(cls, L"VykMenu");
}

static int menu_level_of(const MenuPopup* p) {
  for (int i = 0; i < gMenuDepth; ++i)
    if (gMenuLevels[i] == p) return i;
  return -1;
}

static void menu_close_from(int level) {
  if (gMenuClosing) return;
  gMenuClosing = true;
  level = std::clamp(level, 0, gMenuDepth);
  for (int i = gMenuDepth - 1; i >= level; --i) {
    MenuPopup* p = gMenuLevels[i];
    gMenuLevels[i] = nullptr;
    if (!p) continue;
    HWND w = p->self;
    p->self = nullptr;
    if (w) DestroyWindow(w);  // WM_DESTROY frees the state
  }
  gMenuDepth = level;
  if (gMenuDepth == 0) {
    gLastMenuBarIndex = gMenuBarIndex;
    gLastMenuClose = GetTickCount();
    gMenuBarIndex = -1;
    if (gMenuRoot) { DestroyMenu(gMenuRoot); gMenuRoot = nullptr; }
    if (openMenuIndex >= 0) {
      openMenuIndex = -1;
      if (hMenuBar) InvalidateRect(hMenuBar, nullptr, TRUE);
    }
    if (!GetFocus()) SetFocus(hwnd);
  }
  gMenuClosing = false;
}

static void menu_close_all() { menu_close_from(0); }

static int menu_hit_row(const MenuPopup& p, POINT pt) {
  for (size_t i = 0; i < p.items.size(); ++i)
    if (!p.items[i].sep && PtInRect(&p.items[i].r, pt)) return (int)i;
  return -1;
}

static LRESULT CALLBACK menuproc(HWND, UINT, WPARAM, LPARAM);

static MenuPopup* menu_popup_open(HMENU menu, int x, int y, int level) {
  if (!menu || level < 0 || level >= (int)(sizeof gMenuLevels / sizeof gMenuLevels[0])) return nullptr;
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = menuproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"VykMenu";
    RegisterClassExW(&wc);
    registered = true;
  }
  const ChromeFonts& f = chrome_fonts();
  Gdiplus::Bitmap probe(1, 1, PixelFormat32bppPARGB);
  Gdiplus::Graphics mg(&probe);
  int pad = px(6), gutter = px(26), rowH = px(30), sepH = px(9), gap = px(24);
  std::vector<MenuRow> rows;
  int width = px(210), height = pad * 2;
  for (int i = 0; i < GetMenuItemCount(menu); ++i) {
    MENUITEMINFOW mi{sizeof mi};
    wchar_t buf[512] = L"";
    mi.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
    mi.dwTypeData = buf;
    mi.cch = 511;
    GetMenuItemInfoW(menu, i, TRUE, &mi);
    MenuRow r;
    r.flags = mi.fType | mi.fState;
    r.id = mi.wID;
    r.sub = mi.hSubMenu;
    r.sep = (mi.fType & MFT_SEPARATOR) != 0;
    if (!r.sep) {
      std::wstring t = buf, clean;
      for (size_t k = 0; k < t.size(); ++k) {
        if (t[k] == L'&') {
          if (k + 1 < t.size() && t[k + 1] == L'&') { clean += L'&'; ++k; }
          continue;
        }
        if (t[k] == L'\t') { r.accel = t.substr(k + 1); break; }
        clean += t[k];
      }
      r.label = clean;
      Gdiplus::RectF b;
      mg.MeasureString(r.label.c_str(), (INT)r.label.size(), &f.text, Gdiplus::PointF(0, 0), &b);
      int need = (int)std::ceil(b.Width) + gutter + pad * 2 + px(14);
      if (!r.accel.empty()) {
        mg.MeasureString(r.accel.c_str(), (INT)r.accel.size(), &f.sm, Gdiplus::PointF(0, 0), &b);
        need += (int)std::ceil(b.Width) + gap;
      }
      if (r.sub) need += px(16);
      width = std::max(width, need);
      height += rowH;
    } else {
      height += sepH;
    }
    rows.push_back(r);
  }
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTONEAREST), &mi);
  RECT wa = mi.rcWork;
  if (level > 0 && x + width > wa.right) x -= width + px(4);  // submenu flips to the left
  x = std::clamp(x, (int)wa.left, std::max((int)wa.left, (int)wa.right - width));
  y = std::clamp(y, (int)wa.top, std::max((int)wa.top, (int)wa.bottom - height));
  MenuPopup* p = new MenuPopup;
  p->menu = menu;
  p->items = std::move(rows);
  int top = pad;
  for (auto& r : p->items) {
    int h = r.sep ? sepH : rowH;
    r.r = RECT{pad, top, width - pad, top + h};
    top += h;
  }
  p->self = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, L"VykMenu", L"", WS_POPUP, x, y, width, height,
                            hwnd, nullptr, GetModuleHandleW(nullptr), p);
  if (!p->self) { delete p; return nullptr; }
  HRGN rgn = CreateRoundRectRgn(0, 0, width + 1, height + 1, 2 * px(10), 2 * px(10));
  SetWindowRgn(p->self, rgn, FALSE);  // the system owns the region
  SetLayeredWindowAttributes(p->self, 0, 0, LWA_ALPHA);
  ShowWindow(p->self, SW_SHOWNOACTIVATE);
  SetTimer(p->self, 1, 15, nullptr);
  gMenuLevels[level] = p;
  gMenuDepth = level + 1;
  if (level == 0) {
    SetForegroundWindow(p->self);
    SetFocus(p->self);
  }
  return p;
}

static void menu_activate(MenuPopup& p, int row) {
  if (row < 0 || row >= (int)p.items.size()) return;
  const MenuRow& it = p.items[row];
  if (it.sep || (it.flags & (MF_DISABLED | MF_GRAYED))) return;
  if (it.sub) return;  // already open from the hover
  UINT id = it.id;
  menu_close_all();
  if (id) handle_menu_command(id);
}

static void menu_paint(HWND h, MenuPopup& p) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT cr;
  GetClientRect(h, &cr);
  int W = cr.right, H = cr.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(p.frame, dc, W, H)) { EndPaint(h, &ps); return; }
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)p.frame.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    Gdiplus::RectF rr(0.5f, 0.5f, (Gdiplus::REAL)W - 1.f, (Gdiplus::REAL)H - 1.f);
    fill_round(g, rr, px(10), gp(C_PANEL));
    stroke_round(g, rr, px(10), gp(C_BORDER), 1.f);
    const ChromeFonts& f = chrome_fonts();
    int gutter = px(26);
    Gdiplus::Pen sep(gp(C_BORDER, 200), 1.f);
    for (size_t i = 0; i < p.items.size(); ++i) {
      const MenuRow& it = p.items[i];
      int cy = (it.r.top + it.r.bottom) / 2;
      if (it.sep) {
        g.DrawLine(&sep, (Gdiplus::REAL)it.r.left + px(4), (Gdiplus::REAL)cy,
                   (Gdiplus::REAL)it.r.right - px(4), (Gdiplus::REAL)cy);
        continue;
      }
      bool hot = (int)i == p.hover, dis = (it.flags & (MF_DISABLED | MF_GRAYED)) != 0;
      if (hot && !dis) {
        fill_round(g, rectf(it.r), px(6), gp(C_RAISED));
        fill_round(g, Gdiplus::RectF((float)it.r.left + px(3), (float)cy - px(7), (float)px(3), (float)px(14)),
                   (float)px(1.5f), gp(C_ACCENT));
      }
      Gdiplus::Color tc = dis ? gp(C_DIM) : gp(C_TEXT);
      if (it.flags & MF_CHECKED) {
        Gdiplus::Pen cp(gp(C_ACCENT), px(1.6f));
        cp.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
        float gx = (float)it.r.left + px(9), gy = (float)cy;
        g.DrawLine(&cp, gx, gy, gx + px(3.5f), gy + px(4));
        g.DrawLine(&cp, gx + px(3.5f), gy + px(4), gx + px(10), gy - px(5));
      }
      int right = it.r.right - px(10);
      if (it.sub) {
        Gdiplus::Pen ap(tc, px(1.4f));
        float ax = (float)it.r.right - px(12), ay = (float)cy;
        g.DrawLine(&ap, ax, ay - px(4), ax + px(4), ay);
        g.DrawLine(&ap, ax + px(4), ay, ax, ay + px(4));
        right -= px(10);
      }
      Gdiplus::RectF tr((Gdiplus::REAL)it.r.left + gutter, (Gdiplus::REAL)it.r.top,
                        (Gdiplus::REAL)(right - it.r.left - gutter), (Gdiplus::REAL)(it.r.bottom - it.r.top));
      if (!it.accel.empty()) {
        Gdiplus::RectF ab((Gdiplus::REAL)right - px(52), (Gdiplus::REAL)it.r.top, px(52),
                          (Gdiplus::REAL)(it.r.bottom - it.r.top));
        draw_text(g, it.accel, f.sm, ab, gp(C_DIM), Gdiplus::StringAlignmentFar, false);
        tr.Width = std::max(0.f, ab.X - px(10) - tr.X);
      }
      draw_text(g, it.label, f.text, tr, tc, Gdiplus::StringAlignmentNear);
    }
  }
  BitBlt(dc, 0, 0, W, H, p.frame.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static LRESULT CALLBACK menuproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  MenuPopup* p = (MenuPopup*)GetWindowLongPtrW(h, GWLP_USERDATA);
  switch (m) {
    case WM_CREATE: {
      auto* cs = (CREATESTRUCTW*)l;
      p = (MenuPopup*)cs->lpCreateParams;
      if (p) p->self = h;
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)p);
      return 0;
    }
    case WM_DESTROY:
      if (p) {
        dib_free(p->frame);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        delete p;
      }
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
      if (p) menu_paint(h, *p);
      return 0;
    case WM_TIMER:
      if (p && w == 1) {
        int a = std::min(255, (p->anim += 46));
        SetLayeredWindowAttributes(h, 0, (BYTE)a, LWA_ALPHA);
        if (a >= 255) KillTimer(h, 1);
      }
      return 0;
    case WM_MOUSEMOVE:
      if (p) {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        int hit = menu_hit_row(*p, pt);
        if (hit != p->hover) {
          p->hover = hit;
          InvalidateRect(h, nullptr, FALSE);
          int lvl = menu_level_of(p);
          HMENU want = hit >= 0 ? p->items[hit].sub : nullptr;
          if (lvl >= 0 && lvl + 1 < gMenuDepth && (!want || gMenuLevels[lvl + 1]->menu != want))
            menu_close_from(lvl + 1);
          if (want && lvl >= 0) {
            RECT rr = p->items[hit].r;
            POINT a{rr.left, rr.top}, b{rr.right, rr.bottom};
            ClientToScreen(h, &a);
            ClientToScreen(h, &b);
            if (menu_popup_open(want, b.x + px(2), a.y - px(6), lvl + 1)) SetFocus(gMenuLevels[lvl]->self);
          }
        }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
      }
      return 0;
    case WM_MOUSELEAVE:
      if (p && p->hover >= 0) {
        p->hover = -1;
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (p) {
        p->pressed = menu_hit_row(*p, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONUP:
      if (p) {
        int hit = menu_hit_row(*p, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        bool same = hit == p->pressed;
        p->pressed = -1;
        if (same) menu_activate(*p, hit);
      }
      return 0;
    case WM_LBUTTONDBLCLK:
      if (p) menu_activate(*p, menu_hit_row(*p, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)}));
      return 0;
    case WM_KILLFOCUS:
      if (!is_menu_window(GetFocus())) menu_close_all();
      return 0;
    case WM_KEYDOWN:
      if (p) {
        int n = (int)p->items.size(), hit = p->hover;
        auto move = [&](int d) {
          for (int i = 0; i < n; ++i) {
            hit = (hit + d + n) % n;
            if (!p->items[hit].sep && !(p->items[hit].flags & (MF_DISABLED | MF_GRAYED))) break;
          }
          p->hover = hit;
          InvalidateRect(h, nullptr, FALSE);
        };
        int lvl = menu_level_of(p);
        switch (w) {
          case VK_ESCAPE: menu_close_all(); return 0;
          case VK_UP: move(-1); return 0;
          case VK_DOWN: move(1); return 0;
          case VK_RETURN: menu_activate(*p, hit); return 0;
          case VK_LEFT:
            if (lvl > 0) {
              MenuPopup* par = gMenuLevels[lvl - 1];
              menu_close_from(lvl);
              if (par) SetFocus(par->self);
            } else menu_close_all();
            return 0;
          case VK_RIGHT:
            if (hit >= 0 && p->items[hit].sub && lvl >= 0) {
              RECT rr = p->items[hit].r;
              POINT a{rr.left, rr.top}, b{rr.right, rr.bottom};
              ClientToScreen(h, &a);
              ClientToScreen(h, &b);
              if (menu_popup_open(p->items[hit].sub, b.x + px(2), a.y - px(6), lvl + 1))
                SetFocus(gMenuLevels[lvl + 1]->self);
            }
            return 0;
        }
      }
      return 0;
    case WM_RBUTTONUP: menu_close_all(); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// The bar and the right-click shortcut both open a top menu. The popup is non-blocking: the message
// loop keeps running, and the popup tells the bar when it closes.
void popup_top_menu(int index, int sx, int sy) {
  if (index < 0 || index >= 7) return;
  if (gMenuDepth > 0) {  // a second click on the open title closes it, another title switches
    bool same = gMenuBarIndex == index;
    menu_close_all();
    if (same) return;
  } else if (gLastMenuBarIndex == index && GetTickCount() - gLastMenuClose < 250) {
    gLastMenuBarIndex = -1;  // this click already closed the same menu: treat it as a toggle
    return;
  }
  HMENU m = build_top_menu(index);
  if (!m) return;
  openMenuIndex = index;
  if (hMenuBar) { InvalidateRect(hMenuBar, nullptr, TRUE); UpdateWindow(hMenuBar); }
  SetForegroundWindow(hwnd);
  gMenuRoot = m;
  gMenuBarIndex = index;
  if (!menu_popup_open(m, sx, sy, 0)) {
    gMenuRoot = nullptr;
    gMenuBarIndex = -1;
    openMenuIndex = -1;
    DestroyMenu(m);
    if (hMenuBar) InvalidateRect(hMenuBar, nullptr, TRUE);
  }
}

LRESULT CALLBACK menubarproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  MenuState* st = menu_state(h);
  switch (m) {
    case WM_CREATE:
      st = new MenuState;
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
    case WM_NCHITTEST: {
      // The bar covers the top edge of the frame, so it must hand the resize border back to Windows.
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ScreenToClient(h, &p);
      RECT cr;
      GetClientRect(h, &cr);
      int b = px(6);
      if (p.y < b) {
        bool left = p.x < b, right = p.x >= cr.right - b;
        return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
      }
      break;
    }
    case WM_PAINT:
      if (st) paint_menu(h, *st);
      return 0;
    case WM_SIZE:
      if (st) dib_free(st->frame);
      return 0;
    case WM_MOUSEMOVE:
      if (st) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        int hit = menu_hit(*st, p);
        if (hit != st->hover) {
          st->hover = hit;
          InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
      }
      return 0;
    case WM_MOUSELEAVE:
      if (st) {
        st->hover = -1;
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (st) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        st->pressed = menu_hit(*st, p);
        if (st->pressed >= 0) {
          SetCapture(h);
        } else {  // empty part of the bar: drag the window, like a native caption
          POINT pt;
          GetCursorPos(&pt);
          ReleaseCapture();
          SendMessageW(GetParent(h), WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
        }
      }
      return 0;
    case WM_LBUTTONDBLCLK:
      if (st && menu_hit(*st, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)}) < 0) {
        HWND top = GetParent(h);
        ShowWindow(top, IsZoomed(top) ? SW_RESTORE : SW_MAXIMIZE);
      }
      return 0;
    case WM_LBUTTONUP:
      if (st) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        int hit = menu_hit(*st, p);
        int was = st->pressed;
        st->pressed = -1;
        if (GetCapture() == h) ReleaseCapture();
        if (hit >= 7 && hit == was) {
          HWND top = GetParent(h);
          if (hit == 7) ShowWindow(top, SW_MINIMIZE);
          else if (hit == 8) ShowWindow(top, IsZoomed(top) ? SW_RESTORE : SW_MAXIMIZE);
          else PostMessageW(top, WM_CLOSE, 0, 0);
        } else if (hit >= 0 && hit == was) {
          RECT wr, ir = st->items[hit];
          GetWindowRect(h, &wr);
          popup_top_menu(hit, wr.left + ir.left, wr.top + ir.bottom);
        }
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    case WM_CAPTURECHANGED:
      if (st) st->pressed = -1;
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT && st) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        if (menu_hit(*st, p) >= 0) {
          SetCursor(LoadCursor(nullptr, IDC_HAND));
          return TRUE;
        }
      }
      break;
  }
  return DefWindowProcW(h, m, w, l);
}
