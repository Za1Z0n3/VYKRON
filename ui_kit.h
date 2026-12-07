#pragma once
// One look for every VYKRON window other than the player surface: the main window's title strip, flat
// rounded fields, buttons, switches and sliders, and a single line-icon set.  Colours come from `ui::pal`,
// which the app refreshes on every theme change; sizes follow the rectangles the caller gives.
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>  // GDI+ needs IStream and PROPID even under WIN32_LEAN_AND_MEAN
#include <gdiplus.h>

namespace ui {

struct Palette {
  COLORREF bg = RGB(0x06, 0x0B, 0x1A), panel = RGB(0x0B, 0x14, 0x30), card = RGB(0x13, 0x1C, 0x37),
           raised = RGB(0x16, 0x22, 0x4A), border = RGB(0x1B, 0x2A, 0x55), text = RGB(0xEA, 0xF1, 0xFF),
           muted = RGB(0x93, 0xA3, 0xC8), accent = RGB(0x1F, 0x7B, 0xFF);
  bool dark = true;
};
inline Palette pal;
inline constexpr COLORREF kCyan = RGB(0x18, 0xE0, 0xF0), kNavy = RGB(0x0B, 0x2C, 0x96);  // the icon's ends

// The surface a control sits on, resolved from `pal` at paint time so a theme switch needs no re-skin.
enum Surface { BG, PANEL, CARD };
COLORREF surface(Surface s);
COLORREF mix(COLORREF a, COLORREF b, double t);
HFONT font(int px, bool semibold = false);  // Segoe UI, shared for the process lifetime

// ---- drawing ----
Gdiplus::Color col(COLORREF c, int alpha = 255);
void fill_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Brush& b);
void fill_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c);
void line_round(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float rad, const Gdiplus::Color& c, float width);
// The input outline every field, drop-down and value button shares: fill, then an edge that turns accent on focus.
void field_shape(Gdiplus::Graphics& g, float w, float h, COLORREF around, bool focus, bool hot);

// Paints into an off-screen bitmap and copies it to `target` on destruction, so repaints never flash.
// Draw at 0,0 into `dc`; destroy any Graphics on it before the Canvas.
struct Canvas {
  HDC target, dc;
  HBITMAP bmp;
  HGDIOBJ old;
  RECT r;
  Canvas(HDC t, const RECT& rc) : target(t), r(rc) {
    dc = CreateCompatibleDC(t);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    bmp = CreateCompatibleBitmap(t, w > 0 ? w : 1, h > 0 ? h : 1);
    old = SelectObject(dc, bmp);
  }
  ~Canvas() {
    BitBlt(target, r.left, r.top, r.right - r.left, r.bottom - r.top, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
  }
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;
};

// ---- windows ----
// Hidden top-level window with the custom title strip; its client area is cw x ch.  `style` adds e.g.
// WS_THICKFRAME | WS_MAXIMIZEBOX for resizable windows.
HWND create(const wchar_t* cls, const wchar_t* title, int cw, int ch, HWND owner, void* param = nullptr,
            double scale = 1.0, DWORD style = 0);
void set_client(HWND h, int cw, int ch);  // resize so the client area is cw x ch
void center(HWND h, HWND owner);          // over the owner, kept inside its monitor's work area

// ---- controls ----
void skin(HWND parent, Surface s);  // every single-line edit, drop-down list and owner-drawn button below parent
void field(HWND edit, Surface s, int glyph = -1);
void combo(HWND box, Surface s, int height = 0);
void hover(HWND button);            // repaint an owner-drawn button on enter/leave
bool hot(HWND button);
LRESULT ctl_field(HDC dc);          // WM_CTLCOLOREDIT answer for skinned fields, and for lists inside wells
LRESULT ctl_label(HWND c, HDC dc);  // WM_CTLCOLORSTATIC on a PANEL; the "uiMuted" property marks secondary text

// A dialog body: PANEL fill, a recessed BG well behind every child carrying the "uiWell" property, and a rule
// above the button row at the y stored in the window's "uiFooter" property.  The whole WM_PAINT.
void paint_panel(HWND h);
void list_row(const DRAWITEMSTRUCT* di);  // owner-drawn list-box row inside a well (LBS_HASSTRINGS)

enum Kind { PRIMARY, SECONDARY, GHOST, CHIP, CHIP_ON, FIELD };
void button(const DRAWITEMSTRUCT* di, Surface s, Kind kind, int glyph = -1);
void toggle(const DRAWITEMSTRUCT* di, Surface s, bool on);
LRESULT slider(const NMCUSTOMDRAW* cd, Surface s);  // trackbar NM_CUSTOMDRAW

// ---- icons: 24-unit line drawings, stroked with round caps ----
enum Glyph {
  G_PREV, G_NEXT, G_BACK, G_FWD, G_PLAY, G_LOOP, G_VOL, G_MUTE, G_GEAR, G_FULLSCREEN, G_ROTL, G_ROTR, G_CROP,
  G_SLIDERS, G_WAVE, G_EXPORT, G_CLOSE, G_CHEVRON, G_CHEVRON_LEFT, G_SEARCH, G_FOLDER, G_CHECK, G_KEYBOARD,
  G_LAYOUT, G_PLAYCIRCLE, G_MONITOR, G_CHIP, G_DATABASE, G_BOLT, G_CONVERT, G_CAPTIONS, G_PULSE, G_SHIELD,
  G_CODE,
};
void glyph(Gdiplus::Graphics& g, int id, const Gdiplus::RectF& box, const Gdiplus::Color& c, float stroke);

}  // namespace ui
