#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings_internal.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>
#include "ui_kit.h"

namespace vyk {
namespace internal {
namespace {

constexpr int ID_NAV = 1000, ID_SEARCH = 1001, ID_ADV = 1002, ID_STATUS = 1003;
constexpr int ID_BACK = 1010, ID_RESETCAT = 1011, ID_APPLY = 1012, ID_SAVE = 1013, ID_CLOSE = 1014;
constexpr int ID_SET_BASE = 2000;    // + definition index
constexpr int ID_AUX_BASE = 3000;    // + definition index
constexpr int ID_AUX2_BASE = 3500;   // + definition index
constexpr int ID_ACTION_BASE = 4000; // custom action buttons
constexpr int ID_PROFILE = 4500;

enum CustomAction {
  CA_NONE,
  CA_AMBIENT, CA_COLOR, CA_EQ, CA_CACHE, CA_PERF, CA_PLAYLIST, CA_MEDIAINFO,
  CA_LOAD_SUB, CA_SAVE_FRAME, CA_CLEAR_CACHE, CA_CLEAR_DISK, CA_CREATE_PROXY, CA_TRANSCODE,
  CA_ADD_QUEUE, CA_QUEUE, CA_MACROS, CA_SCAN_LIBRARY, CA_CLEAR_HISTORY, CA_EXPORT_REPORT,
  CA_VIEW_LOGS, CA_CLEAR_LOGS, CA_DECODERS, CA_PIXFMTS, CA_BUILDINFO, CA_HW_CAPS,
  CA_LAYOUT_SAVE, CA_LAYOUT_LOAD, CA_LAYOUT_EXPORT, CA_LAYOUT_IMPORT,
  CA_PROFILE_NEW, CA_PROFILE_SAVE, CA_PROFILE_DELETE, CA_PROFILE_LOAD,
  CA_CONFIG_EXPORT, CA_CONFIG_IMPORT, CA_BACKUP, CA_RESTORE, CA_COMPARE_DEFAULT,
  CA_COMPARE_FILE, CA_MODIFIED, CA_RESET_ALL, CA_OPEN_DATA, CA_OPEN_LOG,
  CA_KEYS_DEFAULT, CA_KEYS_VLC, CA_KEYS_RESET,
};

namespace G = Gdiplus;

HWND hSet, hNav, hSearch, hAdv, hPage, hStatus, hBack, hReset, hApply, hSave, hClose, hProfile, hManage;
HFONT fTitle, fBold, fBody, fSmall, fHeader;
HBRUSH brBgSet, brPanelSet, brCardSet;
int currentCat = 0;
std::vector<int> history;
std::string searchText;
bool advancedMode = false;
int captureDef = -1;
std::string capturePrefix;
int pageScroll = 0, pageContentH = 0, pageBuiltW = 0;
std::vector<HWND> pageCtrls;

struct PItem { HWND hwnd; int x, y, w, h; };
std::vector<PItem> pageItems;
// Page geometry in content coordinates (before scrolling): one rounded card per group, hairlines between rows.
std::vector<RECT> pageCards, pageRules;
int navHot = -1;                    // category row under the pointer
int dragFrom = -1, dragScroll = 0;  // scrollbar drag: pointer y and scroll position at the press

int S(int v) { return std::max(1, (int)std::lround(v * (gHost.scale > 0 ? gHost.scale : 1.0))); }
// The window shares the app palette through the ui kit, so it matches every other VYKRON window.
COLORREF cBg() { return ui::pal.bg; }
COLORREF cPanel() { return ui::pal.panel; }
COLORREF cCard() { return ui::pal.card; }
COLORREF cText() { return ui::pal.text; }
COLORREF cMuted() { return ui::pal.muted; }
COLORREF cAccent() { return ui::pal.accent; }
COLORREF cLine(COLORREF on) { return ui::mix(on, cText(), ui::pal.dark ? 0.085 : 0.10); }

void makeBrushes() {
  for (HBRUSH* b : {&brBgSet, &brPanelSet, &brCardSet})
    if (*b) DeleteObject(*b);
  brBgSet = CreateSolidBrush(cBg());
  brPanelSet = CreateSolidBrush(cPanel());
  brCardSet = CreateSolidBrush(cCard());
}

void makeFonts() {
  fTitle = ui::font(S(24), true);
  fBold = ui::font(S(14), true);
  fBody = ui::font(S(14));
  fSmall = ui::font(S(13));
  fHeader = ui::font(S(12), true);
}

const wchar_t* catNameUnused() { return L""; }
std::wstring catNameW(const std::string& id) {
  for (const auto& c : categories())
    if (id == c.id) return u2w(c.name);
  return L"";
}

std::wstring catHintW(const std::string& id) {
  for (const auto& c : categories())
    if (id == c.id) return u2w(c.hint ? c.hint : "");
  return L"";
}

int catGlyph(const std::string& id) {
  static const std::pair<const char*, int> kMap[] = {
      {"interface", ui::G_LAYOUT},   {"playback", ui::G_PLAYCIRCLE}, {"video", ui::G_MONITOR},
      {"audio", ui::G_VOL},          {"decoder", ui::G_CHIP},        {"cache", ui::G_DATABASE},
      {"input", ui::G_KEYBOARD},     {"macros", ui::G_BOLT},         {"transcode", ui::G_CONVERT},
      {"subtitles", ui::G_CAPTIONS}, {"files", ui::G_FOLDER},        {"performance", ui::G_PULSE},
      {"privacy", ui::G_SHIELD},     {"advanced", ui::G_CODE},       {"config", ui::G_GEAR}};
  for (const auto& m : kMap)
    if (id == m.first) return m.second;
  return ui::G_SLIDERS;
}

void forwardCommand(HWND from, WPARAM w, LPARAM l) { SendMessageW(hSet, WM_COMMAND, w, l); }

void drawText(HDC dc, HFONT f, const wchar_t* s, RECT r, COLORREF c, UINT fmt) {
  HGDIOBJ of = SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, c);
  DrawTextW(dc, s, -1, &r, fmt | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, of);
}

// The page draws a thin scrollbar of its own: a native one would be the only square, light-grey part of the window.
bool thumbRect(const RECT& client, RECT& out) {
  int H = client.bottom, maxScroll = pageContentH - H;
  if (maxScroll <= 0 || H <= S(40)) return false;
  int track = H - S(16), len = std::max(S(40), track * H / pageContentH);
  int top = S(8) + (track - len) * std::clamp(pageScroll, 0, maxScroll) / maxScroll;
  out = RECT{client.right - S(11), top, client.right - S(5), top + len};
  return true;
}

LRESULT paintPage(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT r;
  GetClientRect(h, &r);
  {
    ui::Canvas c(dc, r);
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(ui::col(cBg()));
    float rad = (float)S(10);
    for (const RECT& k : pageCards) {
      G::RectF rf(k.left + 0.5f, k.top - pageScroll + 0.5f, (float)(k.right - k.left - 1), (float)(k.bottom - k.top - 1));
      if (rf.Y > r.bottom || rf.Y + rf.Height < 0) continue;
      ui::fill_round(g, rf, rad, ui::col(cCard()));
      ui::line_round(g, rf, rad, ui::col(cLine(cCard())), 1.f);
    }
    G::SolidBrush rule(ui::col(cLine(cCard())));
    for (const RECT& k : pageRules)
      g.FillRectangle(&rule, (INT)k.left, (INT)(k.top - pageScroll), (INT)(k.right - k.left), (INT)1);
    RECT t;
    if (thumbRect(r, t))
      ui::fill_round(g, G::RectF((float)t.left, (float)t.top, (float)(t.right - t.left), (float)(t.bottom - t.top)),
                     (t.right - t.left) * 0.5f, ui::col(ui::mix(cBg(), cText(), dragFrom >= 0 ? 0.38 : 0.2)));
  }
  EndPaint(h, &ps);
  return 0;
}

LRESULT CALLBACK pageproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: return paintPage(h);
    case WM_COMMAND: forwardCommand(h, w, l); return 0;
    case WM_DRAWITEM: SendMessageW(hSet, WM_DRAWITEM, w, l); return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
      return SendMessageW(hSet, m, w, l);
    case WM_KEYDOWN: SendMessageW(hSet, WM_KEYDOWN, w, l); return 0;
    case WM_MOUSEWHEEL:
      pageScroll = std::max(0, pageScroll - GET_WHEEL_DELTA_WPARAM(w) * S(64) / WHEEL_DELTA);
      SendMessageW(hSet, WM_APP + 10, 0, 0);
      return 0;
    case WM_LBUTTONDOWN: {
      RECT r, t;
      GetClientRect(h, &r);
      int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
      if (!thumbRect(r, t) || x < t.left - S(5)) break;
      if (y < t.top || y >= t.bottom) {  // a click on the track pages towards the pointer
        pageScroll += (y < t.top ? -1 : 1) * std::max(S(40), (int)r.bottom - S(60));
        SendMessageW(hSet, WM_APP + 10, 0, 0);
        return 0;
      }
      dragFrom = y;
      dragScroll = pageScroll;
      SetCapture(h);
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (dragFrom >= 0) {
        RECT r, t;
        GetClientRect(h, &r);
        if (thumbRect(r, t)) {
          int travel = (int)r.bottom - S(16) - (int)(t.bottom - t.top);
          if (travel > 0)
            pageScroll = dragScroll + (GET_Y_LPARAM(l) - dragFrom) * (pageContentH - (int)r.bottom) / travel;
          SendMessageW(hSet, WM_APP + 10, 0, 0);
        }
        return 0;
      }
      break;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
      if (dragFrom >= 0) {
        dragFrom = -1;
        if (m == WM_LBUTTONUP) ReleaseCapture();
        InvalidateRect(h, nullptr, FALSE);
      }
      break;
    case WM_SIZE: SendMessageW(hSet, WM_APP + 10, 0, 0); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void drawSButton(const DRAWITEMSTRUCT* di) {
  int id = (int)di->CtlID;
  bool browse = id >= ID_AUX_BASE && id < ID_AUX_BASE + (int)defs().size();
  ui::Kind kind = id == ID_APPLY ? ui::PRIMARY : id == ID_BACK ? ui::GHOST : ui::SECONDARY;
  int glyph = id == ID_BACK ? ui::G_CHEVRON_LEFT : browse ? ui::G_FOLDER : -1;
  ui::button(di, GetParent(di->hwndItem) == hPage ? ui::CARD : ui::BG, kind, glyph);
}

// BS_OWNERDRAW cannot be combined with a check-box style, so the checked state lives in a window property.
bool isChecked(HWND h) { return GetPropW(h, L"vykChecked") != nullptr; }
void setChecked(HWND h, bool v) {
  if (!h) return;
  if (v) SetPropW(h, L"vykChecked", (HANDLE)1);
  else RemovePropW(h, L"vykChecked");
  InvalidateRect(h, nullptr, TRUE);
}

void drawSCheck(const DRAWITEMSTRUCT* di) {
  ui::toggle(di, GetParent(di->hwndItem) == hPage ? ui::CARD : ui::PANEL, isChecked(di->hwndItem));
}

// A colour value reads like a field: round swatch, then the hex code.
void drawSColor(const DRAWITEMSTRUCT* di) {
  RECT r = di->rcItem;
  int W = r.right - r.left, H = r.bottom - r.top;
  if (W <= 0 || H <= 0) return;
  wchar_t text[32]{};
  GetWindowTextW(di->hwndItem, text, 32);
  unsigned rr = 0, gg = 0, bb = 0;
  swscanf(text, L"#%2x%2x%2x", &rr, &gg, &bb);
  bool active = (di->itemState & (ODS_SELECTED | ODS_FOCUS)) != 0;
  float d = std::round(H * 0.5f), x = std::round(H * 0.28f);
  ui::Canvas c(di->hDC, r);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(ui::col(cCard()));
    ui::field_shape(g, (float)W, (float)H, cCard(), active, ui::hot(di->hwndItem));
    G::SolidBrush sw(G::Color(255, (BYTE)rr, (BYTE)gg, (BYTE)bb));
    g.FillEllipse(&sw, x, (H - d) * 0.5f, d, d);
    G::Pen ring(ui::col(cText(), 70), 1.f);
    g.DrawEllipse(&ring, x, (H - d) * 0.5f, d, d);
  }
  RECT tr{(LONG)(x + d + S(10)), 0, W - S(8), H};
  drawText(c.dc, fBody, text, tr, cText(), DT_LEFT);
}

void drawNav(const DRAWITEMSTRUCT* di) {
  RECT r = di->rcItem;
  int W = r.right - r.left, H = r.bottom - r.top;
  const auto& cats = categories();
  if (W <= 0 || H <= 0 || di->itemID >= cats.size()) {
    FillRect(di->hDC, &r, brPanelSet);
    return;
  }
  bool sel = (di->itemState & ODS_SELECTED) != 0, hov = (int)di->itemID == navHot;
  wchar_t text[128]{};
  SendMessageW(hNav, LB_GETTEXT, di->itemID, (LPARAM)text);
  float gs = (float)S(18), gx = (float)S(14);
  ui::Canvas c(di->hDC, r);
  {
    G::Graphics g(c.dc);
    g.SetSmoothingMode(G::SmoothingModeAntiAlias);
    g.Clear(ui::col(cPanel()));
    G::RectF row(0.5f, 2.f, W - 1.f, H - 4.f);
    if (sel) {
      ui::fill_round(g, row, (float)S(8), ui::col(ui::mix(cPanel(), cAccent(), ui::pal.dark ? 0.18 : 0.10)));
      ui::fill_round(g, G::RectF(0.5f, H * 0.3f, (float)S(3), H * 0.4f), S(3) * 0.5f, ui::col(cAccent()));
    } else if (hov) {
      ui::fill_round(g, row, (float)S(8), ui::col(ui::mix(cPanel(), cText(), 0.06)));
    }
    COLORREF gc = sel ? (ui::pal.dark ? ui::mix(cAccent(), ui::kCyan, 0.4) : cAccent()) : cMuted();
    ui::glyph(g, catGlyph(cats[di->itemID].id), G::RectF(gx, std::round((H - gs) * 0.5f), gs, gs), ui::col(gc),
              std::max(1.4f, gs / 11.f));
  }
  RECT tr{(LONG)(gx + gs + S(12)), 0, W - S(8), H};
  drawText(c.dc, sel ? fBold : fBody, text, tr, sel || hov ? cText() : ui::mix(cMuted(), cText(), 0.3), DT_LEFT);
}

std::wstring numText(const SDef& d) {
  auto it = values.find(d.id);
  return u2w(it == values.end() ? d.def : it->second);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public helpers used by the rest of the module
// ---------------------------------------------------------------------------
HWND uiHwnd() { return hSet; }

void uiToast(const std::wstring& text) {
  if (gHost.toast) gHost.toast(text);
}

void uiShowText(const std::wstring& title, const std::wstring& body) {
  HWND owner = hSet ? hSet : gHost.owner;
  if (gHost.showText) gHost.showText(owner, title, body);
  else MessageBoxW(owner, body.c_str(), title.c_str(), MB_ICONINFORMATION | MB_OK);
}

static bool uiConfirm(const std::wstring& title, const std::wstring& body, const std::wstring& yes = L"Yes") {
  HWND owner = hSet ? hSet : gHost.owner;
  if (gHost.confirm) return gHost.confirm(owner, title, body, yes);
  return MessageBoxW(owner, body.c_str(), title.c_str(), MB_ICONQUESTION | MB_YESNO) == IDYES;
}

bool uiPrompt(const std::wstring& title, const std::wstring& label, std::wstring& value) {
  if (gHost.prompt) return gHost.prompt(hSet ? hSet : gHost.owner, title, label, value);
  return false;
}

std::wstring uiPickFile(bool save, const wchar_t* filter, const std::wstring& defName) {
  wchar_t file[32768]{};
  wcsncpy_s(file, defName.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hSet;
  o.lpstrFile = file;
  o.nMaxFile = 32768;
  o.lpstrFilter = filter;
  o.lpstrDefExt = L"json";
  o.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  if (save ? !GetSaveFileNameW(&o) : !GetOpenFileNameW(&o)) return L"";
  return file;
}

std::wstring uiPickFolder(const std::wstring& current) {
  BROWSEINFOW bi{};
  bi.hwndOwner = hSet;
  bi.lpszTitle = L"Select folder";
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST idl = SHBrowseForFolderW(&bi);
  if (!idl) return L"";
  wchar_t path[MAX_PATH]{};
  SHGetPathFromIDListW(idl, path);
  CoTaskMemFree(idl);
  return path;
}

// ---------------------------------------------------------------------------
// Page construction
// ---------------------------------------------------------------------------
static std::vector<HWND> ctrlOf, auxOf;
static std::vector<int> pageActionCodes;
static bool building = false;

static std::string lowerStr(std::string t) {
  for (auto& c : t) c = (char)tolower((unsigned char)c);
  return t;
}

static bool searchMatch(const SDef& d, const std::vector<std::string>& words) {
  std::string hay = std::string(d.name ? d.name : "") + " " + (d.desc ? d.desc : "") + " " +
                    (d.cat ? d.cat : "") + " " + (d.group ? d.group : "") + " " + (d.id ? d.id : "") + " " +
                    (d.keywords ? d.keywords : "") + " " + w2u(catNameW(d.cat ? d.cat : ""));
  hay = lowerStr(hay);
  for (const auto& w : words)
    if (hay.find(w) == std::string::npos) return false;
  return true;
}

static std::vector<std::string> splitWords(const std::string& text) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (c == ' ' || c == '\t') {
      if (!cur.empty()) out.push_back(lowerStr(cur));
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) out.push_back(lowerStr(cur));
  return out;
}

// Native edits, combos and list boxes ignore the app palette; the uxtheme dark variants are the only way to
// keep them from flashing white inside the dark settings window.
static void dark_control(HWND c, bool dark) {
  if (!c) return;
  // Without this opt-in the dark theme name is ignored and the combo arrow stays white.
  static HMODULE ux = LoadLibraryW(L"uxtheme.dll");
  static auto allow = ux ? (bool(WINAPI*)(HWND, bool))GetProcAddress(ux, (LPCSTR)133) : nullptr;
  if (allow) allow(c, dark);
  if (dark) SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
  else SetWindowTheme(c, L"", L"");
}

// The wheel belongs to the page even when the pointer is over an edit box or a combo: it scrolls the list.
static LRESULT CALLBACK pageChildProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
  if (m == WM_MOUSEWHEEL) {
    SendMessageW(GetParent(h), m, w, l);
    return 0;
  }
  return DefSubclassProc(h, m, w, l);
}

static HWND mk(const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex, int x, int y, int w, int h,
               int id) {
  HWND c = CreateWindowExW(ex, cls, text, style | WS_CHILD | WS_VISIBLE, x, y, w, h, hPage,
                           (HMENU)(INT_PTR)id, gHost.inst, nullptr);
  if (c) {
    // No redraw: a label must not paint before addLabel has marked which surface it sits on.
    SendMessageW(c, WM_SETFONT, (WPARAM)fBody, FALSE);  // before the skins below measure the text
    SetWindowSubclass(c, pageChildProc, 1, 0);
    if (!wcscmp(cls, L"EDIT")) {
      ui::field(c, ui::CARD);
    } else if (!wcscmp(cls, L"COMBOBOX")) {
      dark_control(c, gHost.dark);  // the dropped list's scrollbar
      ui::combo(c, ui::CARD, S(34));
    } else if (!wcscmp(cls, L"BUTTON") && (style & BS_TYPEMASK) == BS_OWNERDRAW) {
      ui::hover(c);
    }
    pageCtrls.push_back(c);
    pageItems.push_back({c, x, y, w, h});
  }
  return c;
}

// Labels paint opaque so scrolling never smears them: on a card by default, or on the page background.
static HWND addLabel(const std::wstring& text, int x, int y, int w, int h, HFONT f, bool muted, bool onBg = false) {
  HWND c = mk(L"STATIC", text.c_str(), SS_LEFT | SS_NOPREFIX, 0, x, y, w, h, 0);
  if (!c) return nullptr;
  SendMessageW(c, WM_SETFONT, (WPARAM)f, FALSE);
  if (muted) SetPropW(c, L"vykMutedLabel", (HANDLE)1);
  if (onBg) SetPropW(c, L"vykOnBg", (HANDLE)1);
  return c;
}

// Text extent on the page: one line when wrap is 0, otherwise word-wrapped to that width like an SS_LEFT label.
static RECT measure(const std::wstring& t, HFONT f, int wrap) {
  RECT r{0, 0, wrap, 0};
  if (t.empty()) return r;
  HDC dc = GetDC(hPage);
  HGDIOBJ of = SelectObject(dc, f);
  DrawTextW(dc, t.c_str(), -1, &r, DT_CALCRECT | DT_NOPREFIX | (wrap > 0 ? DT_WORDBREAK : DT_SINGLELINE));
  SelectObject(dc, of);
  ReleaseDC(hPage, dc);
  return r;
}

static std::wstring upper(std::wstring t) {
  if (!t.empty()) CharUpperBuffW(&t[0], (DWORD)t.size());
  return t;
}

struct CatAction {
  const char* cat;
  const char* label;
  int code;
};

static const CatAction kCatActions[] = {
    {"interface", "Ambient light", CA_AMBIENT},
    {"playback", "Media information", CA_MEDIAINFO},
    {"playback", "Playlist", CA_PLAYLIST},
    {"playback", "Save screenshot", CA_SAVE_FRAME},
    {"video", "Colour adjustments", CA_COLOR},
    {"audio", "Equalizer", CA_EQ},
    {"decoder", "Hardware capabilities", CA_HW_CAPS},
    {"decoder", "List decoders", CA_DECODERS},
    {"decoder", "List pixel formats", CA_PIXFMTS},
    {"decoder", "FFmpeg build info", CA_BUILDINFO},
    {"cache", "Clear memory cache", CA_CLEAR_CACHE},
    {"cache", "Clear disk cache", CA_CLEAR_DISK},
    {"cache", "Cache settings", CA_CACHE},
    {"input", "Reset bindings to default", CA_KEYS_DEFAULT},
    {"input", "Load VLC-like bindings", CA_KEYS_VLC},
    {"input", "Clear all bindings", CA_KEYS_RESET},
    {"macros", "Open macro editor", CA_MACROS},
    {"transcode", "Create proxy", CA_CREATE_PROXY},
    {"transcode", "Transcode file", CA_TRANSCODE},
    {"transcode", "Add job to queue", CA_ADD_QUEUE},
    {"transcode", "Open job queue", CA_QUEUE},
    {"subtitles", "Load subtitle file", CA_LOAD_SUB},
    {"files", "Open data folder", CA_OPEN_DATA},
    {"files", "Scan library", CA_SCAN_LIBRARY},
    {"files", "Clear history", CA_CLEAR_HISTORY},
    {"performance", "Performance monitor", CA_PERF},
    {"performance", "Export report", CA_EXPORT_REPORT},
    {"privacy", "View logs", CA_VIEW_LOGS},
    {"privacy", "Clear logs", CA_CLEAR_LOGS},
    {"privacy", "Export diagnostics", CA_EXPORT_REPORT},
    {"privacy", "Open data folder", CA_OPEN_DATA},
    {"config", "New profile", CA_PROFILE_NEW},
    {"config", "Save profile", CA_PROFILE_SAVE},
    {"config", "Delete profile", CA_PROFILE_DELETE},
    {"config", "Export configuration", CA_CONFIG_EXPORT},
    {"config", "Import configuration", CA_CONFIG_IMPORT},
    {"config", "Backup configuration", CA_BACKUP},
    {"config", "Restore from backup", CA_RESTORE},
    {"config", "Compare with defaults", CA_COMPARE_DEFAULT},
    {"config", "Compare with file", CA_COMPARE_FILE},
    {"config", "Show modified settings", CA_MODIFIED},
    {"config", "Reset all settings", CA_RESET_ALL},
    {"config", "Open data folder", CA_OPEN_DATA},
};

static void buildPage();
static void layoutWindow();
static void updateScroll();
static void setStatus();
static void doAction(int code);
static void createChildren();

static void addActions(int& y, int x0, int cardW, const std::string& cat) {
  std::vector<const CatAction*> list;
  for (const auto& a : kCatActions)
    if (cat == a.cat) list.push_back(&a);
  if (list.empty()) return;
  addLabel(L"ACTIONS", x0 + S(4), y, cardW - S(8), S(18), fHeader, true, true);
  y += S(28);
  int top = y, pad = S(16), bh = S(34), gap = S(8);
  int left = x0 + pad, right = x0 + cardW - pad, x = left, row = top + pad;
  for (const auto* a : list) {
    std::wstring label = u2w(a->label);
    int bw = std::min(std::max(S(96), (int)measure(label, fBold, 0).right + S(36)), right - left);
    if (x > left && x + bw > right) {
      x = left;
      row += bh + gap;
    }
    HWND c = mk(L"BUTTON", label.c_str(), BS_PUSHBUTTON | BS_OWNERDRAW, 0, x, row, bw, bh,
                ID_ACTION_BASE + (int)pageActionCodes.size());
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)fBold, FALSE);
    pageActionCodes.push_back(a->code);
    x += bw + gap;
  }
  y = row + bh + pad;
  pageCards.push_back(RECT{x0, top, x0 + cardW, y});
  y += S(24);
}

static void buildPage() {
  if (!hPage) return;
  building = true;
  for (HWND c : pageCtrls)
    if (IsWindow(c)) DestroyWindow(c);
  pageCtrls.clear();
  pageItems.clear();
  pageCards.clear();
  pageRules.clear();
  pageActionCodes.clear();
  ctrlOf.assign(defs().size(), nullptr);
  auxOf.assign(defs().size(), nullptr);
  pageScroll = 0;

  RECT pr{};
  GetClientRect(hPage, &pr);
  pageBuiltW = pr.right;
  int W = pr.right > S(300) ? pr.right : S(760);
  int x0 = S(32), cardW = W - S(32) - S(30);  // the right margin leaves room for the scrollbar
  int pad = S(20), inner = cardW - 2 * pad;
  int y = S(26);

  bool searching = !searchText.empty();
  std::vector<std::string> words = splitWords(searchText);
  std::string curCatId = categories()[currentCat].id;
  addLabel(searching ? L"Search" : catNameW(curCatId), x0, y, cardW, S(34), fTitle, false, true);
  y += S(38);
  addLabel(searching ? L"Results for \u201C" + u2w(searchText) + L"\u201D" : catHintW(curCatId), x0, y, cardW, S(20),
           fBody, true, true);
  y += S(40);

  std::string lastCat, lastGroup;
  bool any = false, hiddenAdvanced = false;
  int cardTop = -1;
  auto closeCard = [&] {
    if (cardTop < 0) return;
    pageCards.push_back(RECT{x0, cardTop, x0 + cardW, y});
    cardTop = -1;
    y += S(24);
  };

  for (size_t idx = 0; idx < defs().size(); ++idx) {
    const SDef& d = defs()[idx];
    if (!available(d.id)) continue;
    if (d.type == SType::Object || d.type == SType::Array) continue;
    if (searching) {
      if (!searchMatch(d, words)) continue;
    } else {
      if (curCatId != (d.cat ? d.cat : "")) continue;
      if (d.advanced && !advancedMode) {
        hiddenAdvanced = true;
        continue;
      }
    }

    std::string catId = d.cat ? d.cat : "";
    std::string grp = d.group ? d.group : "";
    if (cardTop < 0 || catId != lastCat || grp != lastGroup) {
      closeCard();
      std::wstring header = searching ? (catNameW(catId) + L"  \u00B7  " + u2w(grp)) : u2w(grp);
      addLabel(upper(header), x0 + S(4), y, cardW - S(8), S(18), fHeader, true, true);
      y += S(28);
      cardTop = y;
      lastCat = catId;
      lastGroup = grp;
    } else {
      pageRules.push_back(RECT{x0 + pad, y, x0 + cardW - pad, y + 1});
    }

    // Each row: name and description on the left, the control right-aligned and centred on the row.
    int wide = std::clamp(inner * 36 / 100, S(180), S(300));
    int cw = wide, ch = S(34);
    switch (d.type) {
      case SType::Bool: cw = S(44); ch = S(24); break;
      case SType::Color: cw = S(150); break;
      case SType::Int:
      case SType::Float: cw = S(130); break;
      case SType::Keybind: cw = wide + S(72); break;
      case SType::FilePath:
      case SType::DirPath: cw = std::clamp(inner * 45 / 100, S(220), S(380)); break;
      default: break;
    }
    int cx = x0 + cardW - pad - cw, lx = x0 + pad, lw = std::max(S(120), cx - S(24) - lx);
    std::wstring name = u2w(d.name ? d.name : d.id);
    std::wstring desc = u2w(d.desc ? d.desc : "");
    if (d.restart) desc += desc.empty() ? L"Takes effect after a restart." : L"  Takes effect after a restart.";
    int descH = desc.empty() ? 0 : (int)measure(desc, fSmall, lw).bottom + S(2);
    int rowH = std::max(S(62), S(13) + S(20) + S(2) + descH + S(13));
    int ny = desc.empty() ? y + (rowH - S(20)) / 2 : y + S(13);
    addLabel(name, lx, ny, lw, S(20), fBold, false);
    if (!desc.empty()) addLabel(desc, lx, ny + S(22), lw, descH, fSmall, true);
    int cy = y + (rowH - ch) / 2;

    std::wstring val = numText(d);
    HWND c = nullptr;
    switch (d.type) {
      case SType::Bool: {
        c = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, cx, cy, cw, ch, ID_SET_BASE + (int)idx);
        if (c) setChecked(c, val == L"1");
        break;
      }
      case SType::Enum: {
        c = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, cx, cy, cw, S(260), ID_SET_BASE + (int)idx);
        if (c && d.options) {
          std::string opts = d.options, item;
          std::stringstream ss(opts);
          while (std::getline(ss, item, '|')) {
            std::wstring wi = u2w(item);
            SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)wi.c_str());
          }
          int sel = (int)SendMessageW(c, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)val.c_str());
          SendMessageW(c, CB_SETCURSEL, sel >= 0 ? sel : 0, 0);
        }
        break;
      }
      case SType::Color: {
        c = mk(L"BUTTON", val.c_str(), BS_OWNERDRAW, 0, cx, cy, cw, ch, ID_SET_BASE + (int)idx);
        break;
      }
      case SType::FilePath:
      case SType::DirPath: {
        c = mk(L"EDIT", val.c_str(), ES_AUTOHSCROLL, 0, cx, cy, cw - S(42), ch, ID_SET_BASE + (int)idx);
        auxOf[idx] = mk(L"BUTTON", L"", BS_PUSHBUTTON | BS_OWNERDRAW, 0, cx + cw - S(34), cy, S(34), ch,
                        ID_AUX_BASE + (int)idx);
        break;
      }
      case SType::Keybind: {
        c = mk(L"BUTTON", val.c_str(), BS_PUSHBUTTON | BS_OWNERDRAW, 0, cx, cy, cw - S(72), ch,
               ID_SET_BASE + (int)idx);
        auxOf[idx] = mk(L"BUTTON", L"Edit", BS_PUSHBUTTON | BS_OWNERDRAW, 0, cx + cw - S(64), cy, S(64), ch,
                        ID_AUX2_BASE + (int)idx);
        break;
      }
      case SType::Int: {
        c = mk(L"EDIT", val.c_str(), ES_AUTOHSCROLL | ES_NUMBER, 0, cx, cy, cw, ch, ID_SET_BASE + (int)idx);
        break;
      }
      default: {  // Float and free text
        c = mk(L"EDIT", val.c_str(), ES_AUTOHSCROLL, 0, cx, cy, cw, ch, ID_SET_BASE + (int)idx);
        break;
      }
    }
    ctrlOf[idx] = c;
    any = true;
    y += rowH;
  }
  closeCard();

  if (!searching) {
    addActions(y, x0, cardW, curCatId);
    if (hiddenAdvanced) {
      addLabel(L"Some advanced parameters are hidden. Enable \"Show advanced settings\" to see them.", x0 + S(4), y,
               cardW - S(8), S(20), fSmall, true, true);
      y += S(28);
    }
  } else if (!any) {
    addLabel(L"No settings match this search.", x0, y, cardW, S(24), fBody, true, true);
    y += S(30);
  }

  pageContentH = y + S(16);
  building = false;
  layoutWindow();
  updateScroll();
  InvalidateRect(hPage, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Value handling
// ---------------------------------------------------------------------------
static void commitDef(int idx) {
  if (building) return;
  if (idx < 0 || idx >= (int)defs().size()) return;
  const SDef& d = defs()[idx];
  HWND c = ctrlOf[idx];
  if (!c) return;
  std::string v;
  if (d.type == SType::Bool) {
    v = isChecked(c) ? "1" : "0";
  } else {
    wchar_t buf[4096]{};
    GetWindowTextW(c, buf, 4096);
    v = w2u(buf);
  }
  std::string nv = v;
  normalize(d, nv);
  std::string old = s(d.id);
  if (nv == old) return;
  values[d.id] = nv;
  if (d.id == std::string("input.profile")) applyKeyProfile(nv);
  if (d.apply == SApply::Immediate && gHost.apply) gHost.apply(d.id);
  saveProfileIfCustom();
  save();
  setStatus();
  if (std::string(d.id).rfind("key.", 0) == 0) PostMessageW(hSet, WM_APP + 11, 0, 0);
}

static void pickColorFor(int idx) {
  const SDef& d = defs()[idx];
  static COLORREF custom[16]{};
  CHOOSECOLORW cc{sizeof cc};
  cc.hwndOwner = hSet;
  cc.rgbResult = color(d.id);
  cc.lpCustColors = custom;
  cc.Flags = CC_FULLOPEN | CC_RGBINIT;
  if (!ChooseColorW(&cc)) return;
  wchar_t buf[16];
  swprintf(buf, 16, L"#%02X%02X%02X", GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
  SetWindowTextW(ctrlOf[idx], buf);
  commitDef(idx);
  InvalidateRect(ctrlOf[idx], nullptr, TRUE);
}

static std::string captureText;
static void startCapture(int idx) {
  captureDef = idx;
  captureText.clear();
  HWND c = ctrlOf[idx];
  if (c) SetWindowTextW(c, L"Press keys...  (Enter = OK, Esc = cancel)");
  SetFocus(hSet);
}

static void stopCapture(bool ok) {
  if (captureDef < 0) return;
  int idx = captureDef;
  captureDef = -1;
  HWND c = ctrlOf[idx];
  if (ok) {
    SetWindowTextW(c, u2w(captureText).c_str());
    commitDef(idx);
  } else {
    SetWindowTextW(c, numText(defs()[idx]).c_str());
  }
  if (c) InvalidateRect(c, nullptr, TRUE);
}

static bool handleCaptureKey(WPARAM w) {
  if (captureDef < 0) return false;
  UINT vk = (UINT)w;
  if (vk == VK_ESCAPE) {
    stopCapture(false);
    return true;
  }
  if (vk == VK_RETURN) {
    stopCapture(true);
    return true;
  }
  if (vk == VK_BACK) {
    size_t p = captureText.find_last_of(' ');
    if (p == std::string::npos) captureText.clear();
    else captureText.resize(p);
    HWND c = ctrlOf[captureDef];
    if (c) SetWindowTextW(c, captureText.empty() ? L"Press keys..." : u2w(captureText).c_str());
    return true;
  }
  if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return true;
  KeyChord ch;
  ch.vk = vk;
  ch.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  ch.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
  ch.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  std::string name = keyChordName(ch);
  if (!captureText.empty()) captureText += " ";
  captureText += name;
  HWND c = ctrlOf[captureDef];
  if (c) SetWindowTextW(c, u2w(captureText).c_str());
  return true;
}

// ---------------------------------------------------------------------------
// Layouts, comparison and configuration actions
// ---------------------------------------------------------------------------
static void snapInterface(J& out) {
  out = J{};
  out.t = J::Obj;
  for (const auto& d : defs()) {
    if (!available(d.id)) continue;
    if (std::string(d.cat ? d.cat : "") != "interface") continue;
    if (d.type == SType::Object || d.type == SType::Array) continue;
    auto it = values.find(d.id);
    J v;
    v.t = J::Str;
    v.s = it == values.end() ? d.def : it->second;
    out.set(d.id, v);
  }
}

static void applySnapshot(const J& snap) {
  if (snap.t != J::Obj) return;
  for (const auto& kv : snap.o) {
    const SDef* d = def(kv.first);
    if (!d || kv.second.t != J::Str) continue;
    std::string v = kv.second.s;
    normalize(*d, v);
    values[d->id] = v;
  }
}

static std::wstring compareText(const J* other) {
  std::wstring out;
  int n = 0;
  for (const auto& d : defs()) {
    if (!available(d.id)) continue;
    if (d.type == SType::Object || d.type == SType::Array) continue;
    std::string cur = s(d.id);
    std::string ref = d.def;
    if (other) {
      const J* v = other->get(d.id);
      if (v && v->t == J::Str) ref = v->s;
    }
    if (cur != ref) {
      ++n;
      out += u2w(std::string(d.id) + "   " + (d.name ? d.name : "") + "\n    current: " + cur + "\n    other:   " +
                 ref + "\n\n");
    }
  }
  if (!n) out = L"The configurations are identical.";
  else out = L"Differences: " + std::to_wstring(n) + L"\n\n" + out;
  return out;
}

static void saveLayout() {
  std::wstring name = L"Layout";
  if (!uiPrompt(L"Save layout", L"Layout name:", name) || name.empty()) return;
  J root;
  std::string err, raw = s("ui.layouts");
  if (!parseJson(raw, root, err) || root.t != J::Obj) {
    root = J{};
    root.t = J::Obj;
  }
  J snap;
  snapInterface(snap);
  root.set(w2u(name), snap);
  set("ui.layouts", dumpJson(root));
  save();
  uiToast(L"Layout saved: " + name);
  buildPage();
}

static void loadLayout() {
  J root;
  std::string err, raw = s("ui.layouts");
  if (!parseJson(raw, root, err) || root.t != J::Obj || root.o.empty()) {
    uiShowText(L"Layouts", L"No saved layouts yet.");
    return;
  }
  std::wstring names;
  for (const auto& kv : root.o) {
    if (!names.empty()) names += L", ";
    names += u2w(kv.first);
  }
  std::wstring name = u2w(root.o[0].first);
  if (!uiPrompt(L"Load layout", L"Available: " + names + L"\nLayout name:", name) || name.empty()) return;
  const J* snap = root.get(w2u(name));
  if (!snap) {
    uiShowText(L"Layouts", L"Layout not found: " + name);
    return;
  }
  applySnapshot(*snap);
  if (gHost.applyAll) gHost.applyAll();
  save();
  buildPage();
  uiToast(L"Layout loaded: " + name);
}

static void exportLayout() {
  std::wstring file = uiPickFile(true, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0", L"vykron-layout.json");
  if (file.empty()) return;
  J snap;
  snapInterface(snap);
  if (writeFile(file, dumpJson(snap) + "\n")) uiToast(L"Layout exported");
  else uiShowText(L"Export", L"The layout could not be written.");
}

static void importLayout() {
  std::wstring file = uiPickFile(false, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0", L"");
  if (file.empty()) return;
  std::string text;
  if (!readFile(file, text)) {
    uiShowText(L"Import", L"The file could not be read.");
    return;
  }
  J root;
  std::string err;
  if (!parseJson(text, root, err) || root.t != J::Obj) {
    uiShowText(L"Import", L"This file is not a valid layout.");
    return;
  }
  applySnapshot(root);
  if (gHost.applyAll) gHost.applyAll();
  save();
  buildPage();
  uiToast(L"Layout imported");
}

// ---------------------------------------------------------------------------
// Category actions
// ---------------------------------------------------------------------------
static void refreshProfileCombo();

static void doAction(int code) {
  auto cmd = [](const char* c, const char* p = "") {
    if (gHost.command) gHost.command(c, p);
  };
  switch (code) {
    case CA_AMBIENT: cmd("open_ambient"); break;
    case CA_COLOR: cmd("open_color"); break;
    case CA_EQ: cmd("open_eq"); break;
    case CA_CACHE: cmd("open_cache"); break;
    case CA_PERF: cmd("open_perf"); break;
    case CA_PLAYLIST: cmd("open_playlist"); break;
    case CA_MEDIAINFO: cmd("media_info"); break;
    case CA_LOAD_SUB: cmd("load_subtitle"); break;
    case CA_SAVE_FRAME: cmd("screenshot"); break;
    case CA_CLEAR_CACHE: cmd("clear_cache"); break;
    case CA_CLEAR_DISK: cmd("clear_disk_cache"); break;
    case CA_CREATE_PROXY: cmd("create_proxy"); break;
    case CA_TRANSCODE: cmd("transcode"); break;
    case CA_ADD_QUEUE: cmd("add_queue"); break;
    case CA_QUEUE: queueShow(); break;
    case CA_MACROS: openMacroEditor(); break;
    case CA_SCAN_LIBRARY: cmd("scan_library"); break;
    case CA_CLEAR_HISTORY: cmd("clear_history"); break;
    case CA_EXPORT_REPORT: cmd("export_report"); break;
    case CA_VIEW_LOGS: openLogFile(); break;
    case CA_CLEAR_LOGS:
      clearLogFile();
      uiToast(L"Log cleared");
      break;
    case CA_DECODERS: cmd("list_decoders"); break;
    case CA_PIXFMTS: cmd("list_pixfmts"); break;
    case CA_BUILDINFO: cmd("ffmpeg_buildinfo"); break;
    case CA_HW_CAPS: cmd("hw_caps"); break;
    case CA_LAYOUT_SAVE: saveLayout(); break;
    case CA_LAYOUT_LOAD: loadLayout(); break;
    case CA_LAYOUT_EXPORT: exportLayout(); break;
    case CA_LAYOUT_IMPORT: importLayout(); break;
    case CA_PROFILE_NEW: {
      std::wstring name = L"Profile";
      if (!uiPrompt(L"New profile", L"Profile name:", name) || name.empty()) return;
      std::vector<std::wstring> profs = listProfiles();
      if (std::find(profs.begin(), profs.end(), name) != profs.end()) {
        uiShowText(L"Profiles", L"A profile with this name already exists.");
        return;
      }
      saveProfile(name);
      loadProfile(name);
      save();
      refreshProfileCombo();
      buildPage();
      setStatus();
      uiToast(L"Profile created: " + name);
      break;
    }
    case CA_PROFILE_SAVE: {
      std::wstring name = currentProfile();
      if (saveProfile(name)) {
        save();
        uiToast(L"Profile saved: " + name);
      } else {
        uiShowText(L"Profiles", L"The profile could not be saved.");
      }
      break;
    }
    case CA_PROFILE_DELETE: {
      std::wstring name = currentProfile();
      if (name == L"Default") {
        uiShowText(L"Profiles", L"The Default profile cannot be deleted.");
        return;
      }
      if (!uiConfirm(L"VYKRON", L"Delete profile \"" + name + L"\"?", L"Delete"))
        return;
      deleteProfile(name);
      loadProfile(L"Default");
      if (gHost.applyAll) gHost.applyAll();
      save();
      refreshProfileCombo();
      buildPage();
      setStatus();
      uiToast(L"Profile deleted");
      break;
    }
    case CA_CONFIG_EXPORT: {
      std::wstring file = uiPickFile(true, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0",
                                     L"vykron-settings.json");
      if (file.empty()) return;
      std::wstring err;
      if (exportConfig(file, err)) uiToast(L"Configuration exported");
      else uiShowText(L"Export", err);
      break;
    }
    case CA_CONFIG_IMPORT: {
      std::wstring file = uiPickFile(false, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0", L"");
      if (file.empty()) return;
      std::wstring err;
      if (!importConfig(file, err, false)) {
        uiShowText(L"Import", err);
        return;
      }
      if (gHost.applyAll) gHost.applyAll();
      save();
      refreshProfileCombo();
      buildPage();
      setStatus();
      uiToast(L"Configuration imported");
      break;
    }
    case CA_BACKUP: {
      std::wstring file;
      if (backupConfig(file)) uiShowText(L"Backup", L"Backup created:\n" + file);
      else uiShowText(L"Backup", L"The backup could not be created.");
      break;
    }
    case CA_RESTORE: {
      std::wstring file = uiPickFile(false, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0",
                                     joinPath(appDataDir(), L"backups\\settings.json"));
      if (file.empty()) return;
      std::wstring err;
      if (!restoreConfig(file, err)) {
        uiShowText(L"Restore", err);
        return;
      }
      if (gHost.applyAll) gHost.applyAll();
      save();
      refreshProfileCombo();
      buildPage();
      setStatus();
      uiToast(L"Configuration restored");
      break;
    }
    case CA_COMPARE_DEFAULT: uiShowText(L"Modified settings", compareText(nullptr)); break;
    case CA_MODIFIED: uiShowText(L"Modified settings", compareText(nullptr)); break;
    case CA_COMPARE_FILE: {
      std::wstring file = uiPickFile(false, L"JSON (*.json)\0*.json\0All files (*.*)\0*.*\0", L"");
      if (file.empty()) return;
      std::string text;
      if (!readFile(file, text)) {
        uiShowText(L"Compare", L"The file could not be read.");
        return;
      }
      J root;
      std::string err;
      if (!parseJson(text, root, err) || root.t != J::Obj) {
        uiShowText(L"Compare", L"This file is not a valid configuration.");
        return;
      }
      const J* vals = root.get("values");
      uiShowText(L"Configuration comparison", compareText(vals ? vals : &root));
      break;
    }
    case CA_RESET_ALL:
      if (!uiConfirm(L"VYKRON", L"Reset every setting to its default value?", L"Reset"))
        return;
      resetAll();
      if (gHost.applyAll) gHost.applyAll();
      save();
      buildPage();
      setStatus();
      uiToast(L"All settings reset");
      break;
    case CA_OPEN_DATA:
      ShellExecuteW(hSet, L"open", appDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    case CA_OPEN_LOG: openLogFile(); break;
    case CA_KEYS_DEFAULT:
      applyKeyProfile("Default");
      if (gHost.applyAll) gHost.applyAll();
      save();
      buildPage();
      setStatus();
      uiToast(L"Default key bindings restored");
      break;
    case CA_KEYS_VLC:
      applyKeyProfile("VLC-like");
      if (gHost.applyAll) gHost.applyAll();
      save();
      buildPage();
      setStatus();
      uiToast(L"VLC-like key bindings loaded");
      break;
    case CA_KEYS_RESET:
      if (!uiConfirm(L"VYKRON", L"Remove every key binding?", L"Remove")) return;
      for (const auto& a : keyActions()) setBinding(a.first, "");
      save();
      buildPage();
      setStatus();
      uiToast(L"Key bindings cleared");
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
// Window layout and child controls
// ---------------------------------------------------------------------------
static int sidebarW() { return S(240); }
static int bottomH() { return S(64); }

static void refreshProfileCombo() {
  if (!hProfile) return;
  SendMessageW(hProfile, CB_RESETCONTENT, 0, 0);
  std::vector<std::wstring> profs = listProfiles();
  std::wstring cur = currentProfile();
  int sel = 0;
  for (size_t i = 0; i < profs.size(); ++i) {
    SendMessageW(hProfile, CB_ADDSTRING, 0, (LPARAM)profs[i].c_str());
    if (profs[i] == cur) sel = (int)i;
  }
  SendMessageW(hProfile, CB_SETCURSEL, sel, 0);
}

static void applyFonts() {
  if (!hSet) return;
  for (HWND c : {hSearch, hNav, hAdv, hProfile}) SendMessageW(c, WM_SETFONT, (WPARAM)fBody, TRUE);
  SendMessageW(hStatus, WM_SETFONT, (WPARAM)fSmall, TRUE);
  for (HWND b : {hBack, hReset, hApply, hSave, hClose}) SendMessageW(b, WM_SETFONT, (WPARAM)fBold, TRUE);
  SendMessageW(hNav, LB_SETITEMHEIGHT, 0, S(34));  // all 15 categories fit the default height
  ui::combo(hProfile, ui::PANEL, S(34));  // a new font resets the drop-down's height
}

static void layoutWindow() {
  if (!hSet) return;
  RECT r{};
  GetClientRect(hSet, &r);
  int W = r.right, H = r.bottom, side = sidebarW(), bottom = bottomH(), m = S(16);
  MoveWindow(hSearch, m, m, side - 2 * m, S(36), TRUE);
  int navTop = m + S(46), navBottom = H - S(136);
  MoveWindow(hNav, S(10), navTop, side - S(20), std::max(S(80), navBottom - navTop), TRUE);
  MoveWindow(hAdv, m, H - S(130), side - 2 * m, S(30), TRUE);
  MoveWindow(hStatus, m, H - S(80), side - 2 * m, S(18), TRUE);
  MoveWindow(hProfile, m, H - S(56), side - 2 * m, S(260), TRUE);
  MoveWindow(hPage, side, 0, std::max(S(200), W - side), std::max(S(200), H - bottom), TRUE);
  int bh = S(34), by = H - bottom + (bottom - bh) / 2;
  MoveWindow(hBack, side + S(20), by, S(88), bh, TRUE);
  MoveWindow(hReset, side + S(116), by, S(138), bh, TRUE);
  const std::pair<HWND, int> right[] = {{hApply, S(100)}, {hSave, S(88)}, {hClose, S(88)}};
  int x = W - S(30);
  for (const auto& [c, bw] : right) {
    x -= bw;
    MoveWindow(c, x, by, bw, bh, TRUE);
    x -= S(8);
  }
}

static void updateScroll() {
  if (!hPage) return;
  RECT r{};
  GetClientRect(hPage, &r);
  pageScroll = std::clamp(pageScroll, 0, std::max(0, pageContentH - (int)r.bottom));
  InvalidateRect(hPage, nullptr, FALSE);  // cards, rules and the thumb move with the controls
  if (pageItems.empty()) return;
  HDWP dwp = BeginDeferWindowPos((int)pageItems.size());
  if (!dwp) return;
  for (const auto& it : pageItems) {
    if (!IsWindow(it.hwnd)) continue;
    dwp = DeferWindowPos(dwp, it.hwnd, nullptr, it.x, it.y - pageScroll, it.w, it.h,
                         SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if (dwp) EndDeferWindowPos(dwp);
}

static void setStatus() {
  if (!hStatus) return;
  int n = modifiedCount();
  wchar_t buf[128];
  swprintf(buf, 128, L"Profile  \u00B7  %d setting%s modified", n, n == 1 ? L"" : L"s");
  SetWindowTextW(hStatus, buf);
  if (hBack) EnableWindow(hBack, !history.empty());
}

// Hover highlight for the category list, which has no hot state of its own.
static LRESULT CALLBACK navProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
  auto redraw = [h](int i) {
    RECT r;
    if (i >= 0 && SendMessageW(h, LB_GETITEMRECT, i, (LPARAM)&r) != LB_ERR) InvalidateRect(h, &r, FALSE);
  };
  if (m == WM_MOUSEMOVE) {
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    DWORD hit = (DWORD)SendMessageW(h, LB_ITEMFROMPOINT, 0, l);
    int i = HIWORD(hit) ? -1 : (int)LOWORD(hit);
    RECT ir;
    if (i >= 0 && (SendMessageW(h, LB_GETITEMRECT, i, (LPARAM)&ir) == LB_ERR || !PtInRect(&ir, p))) i = -1;
    if (i != navHot) {
      redraw(navHot);
      navHot = i;
      redraw(i);
      TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
      TrackMouseEvent(&t);
    }
  } else if (m == WM_MOUSELEAVE) {
    redraw(navHot);
    navHot = -1;
  }
  return DefSubclassProc(h, m, w, l);
}

static void createChildren() {
  HINSTANCE inst = gHost.inst;
  auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hSet, (HMENU)(INT_PTR)id, inst,
                           nullptr);
  };
  hSearch = child(L"EDIT", L"", ES_AUTOHSCROLL, ID_SEARCH);
  hNav = child(L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
               ID_NAV);
  hAdv = child(L"BUTTON", L"Show advanced settings", BS_OWNERDRAW, ID_ADV);
  hPage = child(L"VykSetPage", L"", WS_CLIPCHILDREN, 0);
  hStatus = child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, ID_STATUS);
  hProfile = child(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, ID_PROFILE);
  hBack = child(L"BUTTON", L"Back", BS_OWNERDRAW, ID_BACK);
  hReset = child(L"BUTTON", L"Reset category", BS_OWNERDRAW, ID_RESETCAT);
  hApply = child(L"BUTTON", L"Apply", BS_OWNERDRAW, ID_APPLY);
  hSave = child(L"BUTTON", L"Save", BS_OWNERDRAW, ID_SAVE);
  hClose = child(L"BUTTON", L"Close", BS_OWNERDRAW, ID_CLOSE);

  for (HWND c : {hNav, hProfile}) dark_control(c, gHost.dark);  // scrollbars of the list and the dropped list
  applyFonts();
  ui::field(hSearch, ui::PANEL, ui::G_SEARCH);
  SendMessageW(hSearch, EM_SETCUEBANNER, FALSE, (LPARAM)L"Search settings");
  for (HWND b : {hAdv, hBack, hReset, hApply, hSave, hClose}) ui::hover(b);
  SetWindowSubclass(hNav, navProc, 2, 0);
  SendMessageW(hNav, LB_RESETCONTENT, 0, 0);
  for (const auto& c : categories()) {
    std::wstring n = u2w(c.name);
    SendMessageW(hNav, LB_ADDSTRING, 0, (LPARAM)n.c_str());
  }
  SendMessageW(hNav, LB_SETCURSEL, currentCat, 0);
  setChecked(hAdv, advancedMode);
  refreshProfileCombo();
}

static LRESULT CALLBACK setproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SIZE:
      layoutWindow();
      updateScroll();
      // Controls are right-aligned to the page width, so a finished resize rebuilds the page.
      if (hPage) SetTimer(h, 7, 120, nullptr);
      return 0;
    case WM_TIMER:
      if (w == 7) {
        KillTimer(h, 7);
        RECT pr{};
        GetClientRect(hPage, &pr);
        if (pr.right != pageBuiltW) {
          int keep = pageScroll;
          buildPage();
          pageScroll = keep;
          updateScroll();
        }
        return 0;
      }
      break;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize.x = S(780);
      mm->ptMinTrackSize.y = S(520);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      RECT r{};
      GetClientRect(h, &r);
      int side = sidebarW(), bottom = bottomH();
      {
        ui::Canvas c(dc, r);
        RECT sideR{0, 0, side, r.bottom}, bar{side, r.bottom - bottom, r.right, r.bottom};
        FillRect(c.dc, &sideR, brPanelSet);
        FillRect(c.dc, &bar, brBgSet);
        HBRUSH line = CreateSolidBrush(cLine(cPanel()));
        RECT edge{side - 1, 0, side, r.bottom}, div{S(16), r.bottom - S(92), side - S(16), r.bottom - S(91)},
            seam{side, r.bottom - bottom, r.right, r.bottom - bottom + 1};
        FillRect(c.dc, &edge, line);
        FillRect(c.dc, &div, line);
        FillRect(c.dc, &seam, line);
        DeleteObject(line);
      }
      EndPaint(h, &ps);
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(w);
      int code = HIWORD(w);
      if (id == ID_NAV && code == LBN_SELCHANGE) {
        int sel = (int)SendMessageW(hNav, LB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel != currentCat) {
          history.push_back(currentCat);
          currentCat = sel;
          searchText.clear();
          SetWindowTextW(hSearch, L"");
          buildPage();
          setStatus();
        }
        return 0;
      }
      if (id == ID_SEARCH && code == EN_CHANGE) {
        wchar_t buf[512]{};
        GetWindowTextW(hSearch, buf, 512);
        std::string nt = w2u(buf);
        if (nt != searchText) {
          searchText = nt;
          pageScroll = 0;
          buildPage();
        }
        return 0;
      }
      if (id == ID_ADV && code == BN_CLICKED) {
        setChecked(hAdv, !isChecked(hAdv));
        advancedMode = isChecked(hAdv);
        buildPage();
        setStatus();
        return 0;
      }
      if (id == ID_BACK && code == BN_CLICKED) {
        if (!history.empty()) {
          currentCat = history.back();
          history.pop_back();
          searchText.clear();
          SetWindowTextW(hSearch, L"");
          SendMessageW(hNav, LB_SETCURSEL, currentCat, 0);
          buildPage();
          setStatus();
        }
        return 0;
      }
      if (id == ID_RESETCAT && code == BN_CLICKED) {
        std::string catId = categories()[currentCat].id;
        std::wstring nm = catNameW(catId);
        if (!uiConfirm(L"VYKRON", L"Reset \"" + nm + L"\" to its defaults?", L"Reset"))
          return 0;
        resetCategory(catId);
        if (gHost.applyAll) gHost.applyAll();
        save();
        buildPage();
        setStatus();
        uiToast(L"Category reset");
        return 0;
      }
      if (id == ID_APPLY && code == BN_CLICKED) {
        if (gHost.applyAll) gHost.applyAll();
        save();
        setStatus();
        uiToast(L"Settings applied");
        return 0;
      }
      if (id == ID_SAVE && code == BN_CLICKED) {
        save();
        setStatus();
        uiToast(L"Configuration saved");
        return 0;
      }
      if (id == ID_CLOSE && code == BN_CLICKED) {
        save();
        DestroyWindow(hSet);
        return 0;
      }
      if (id == ID_PROFILE && code == CBN_SELCHANGE) {
        wchar_t buf[256]{};
        GetWindowTextW(hProfile, buf, 256);
        if (loadProfile(buf)) {
          if (gHost.applyAll) gHost.applyAll();
          save();
          buildPage();
          setStatus();
          uiToast(std::wstring(L"Profile: ") + buf);
        }
        return 0;
      }
      if (id >= ID_ACTION_BASE && id < ID_ACTION_BASE + (int)pageActionCodes.size()) {
        doAction(pageActionCodes[id - ID_ACTION_BASE]);
        return 0;
      }
      if (id >= ID_AUX_BASE && id < ID_AUX_BASE + (int)defs().size()) {
        int idx = id - ID_AUX_BASE;
        const SDef& d = defs()[idx];
        if (d.type == SType::FilePath || d.type == SType::DirPath) {
          std::wstring cur = numText(d);
          std::wstring f = d.type == SType::DirPath
                               ? uiPickFolder(cur)
                               : uiPickFile(false, L"All files (*.*)\0*.*\0", cur);
          if (!f.empty() && ctrlOf[idx]) {
            SetWindowTextW(ctrlOf[idx], f.c_str());
            commitDef(idx);
          }
        }
        return 0;
      }
      if (id >= ID_AUX2_BASE && id < ID_AUX2_BASE + (int)defs().size()) {
        int idx = id - ID_AUX2_BASE;
        std::wstring v = numText(defs()[idx]);
        if (uiPrompt(L"Key binding", L"Binding (Ctrl+Alt+K, 2x Space, Ctrl+K Ctrl+C):", v)) {
          if (ctrlOf[idx]) SetWindowTextW(ctrlOf[idx], v.c_str());
          commitDef(idx);
        }
        return 0;
      }
      if (id >= ID_SET_BASE && id < ID_SET_BASE + (int)defs().size()) {
        int idx = id - ID_SET_BASE;
        const SDef& d = defs()[idx];
        if (d.type == SType::Bool && code == BN_CLICKED) {
          HWND c = ctrlOf[idx];
          setChecked(c, !isChecked(c));
          commitDef(idx);
          return 0;
        }
        if (d.type == SType::Color && code == BN_CLICKED) {
          pickColorFor(idx);
          return 0;
        }
        if (d.type == SType::Keybind && code == BN_CLICKED) {
          startCapture(idx);
          return 0;
        }
        if (code == CBN_SELCHANGE || code == EN_KILLFOCUS || code == BN_CLICKED) {
          commitDef(idx);
          return 0;
        }
        return 0;
      }
      break;
    }
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      int id = (int)di->CtlID;
      if (id == ID_NAV) {
        drawNav(di);
      } else if (id == ID_ADV) {
        drawSCheck(di);
      } else if (id >= ID_SET_BASE && id < ID_SET_BASE + (int)defs().size()) {
        const SDef& d = defs()[id - ID_SET_BASE];
        if (d.type == SType::Bool) drawSCheck(di);
        else if (d.type == SType::Color) drawSColor(di);
        else ui::button(di, ui::CARD, ui::FIELD);  // key binding
      } else {
        drawSButton(di);
      }
      return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = (HDC)w;
      HWND control = (HWND)l;
      bool onPage = control && GetParent(control) == hPage, onBg = onPage && GetPropW(control, L"vykOnBg");
      SetTextColor(dc, GetPropW(control, L"vykMutedLabel") || control == hStatus ? cMuted() : cText());
      SetBkColor(dc, onBg ? cBg() : onPage ? cCard() : cPanel());
      SetBkMode(dc, OPAQUE);
      return (LRESULT)(onBg ? brBgSet : onPage ? brCardSet : brPanelSet);
    }
    case WM_CTLCOLOREDIT: return ui::ctl_field((HDC)w);
    case WM_CTLCOLORLISTBOX: {
      HDC dc = (HDC)w;
      SetTextColor(dc, cText());
      SetBkColor(dc, cPanel());
      return (LRESULT)brPanelSet;
    }
    case WM_CTLCOLORBTN: return (LRESULT)brBgSet;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
      if (handleCaptureKey(w)) return 0;
      break;
    case WM_APP + 10: updateScroll(); return 0;
    case WM_APP + 11: buildPage(); return 0;
    case WM_APP + 12: setStatus(); return 0;
    case WM_CLOSE:
      save();
      DestroyWindow(hSet);
      return 0;
    case WM_DESTROY: {
      KillTimer(h, 7);
      hSet = nullptr;
      hPage = nullptr;
      navHot = dragFrom = -1;
      pageCtrls.clear();
      pageItems.clear();
      pageCards.clear();
      pageRules.clear();
      pageActionCodes.clear();
      if (gHost.owner) {
        EnableWindow(gHost.owner, TRUE);
        SetForegroundWindow(gHost.owner);
      }
      return 0;
    }
  }
  return DefWindowProcW(h, m, w, l);
}

// ---------------------------------------------------------------------------
// Public UI entry points
// ---------------------------------------------------------------------------
void uiInit(HINSTANCE inst) {
  static bool registered = false;
  if (registered) return;
  WNDCLASSW wc{};
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
  wc.lpfnWndProc = setproc;
  wc.lpszClassName = L"VykSettings";
  RegisterClassW(&wc);
  wc.lpfnWndProc = pageproc;
  wc.lpszClassName = L"VykSetPage";
  RegisterClassW(&wc);
  registered = true;
  makeBrushes();
  makeFonts();
}

void uiOpen() {
  if (hSet) {
    ShowWindow(hSet, SW_SHOW);
    SetForegroundWindow(hSet);
    return;
  }
  if (!gHost.inst) return;
  makeBrushes();
  makeFonts();
  hSet = ui::create(L"VykSettings", L"VYKRON Settings", S(1020), S(720), gHost.owner, nullptr, gHost.scale,
                    WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
  if (!hSet) return;
  if (gHost.windowIcon) gHost.windowIcon(hSet);
  if (gHost.owner) EnableWindow(gHost.owner, FALSE);
  currentCat = 0;
  history.clear();
  pageScroll = 0;
  createChildren();
  layoutWindow();
  buildPage();
  setStatus();
  ShowWindow(hSet, SW_SHOW);
  SetForegroundWindow(hSet);
}

void uiClose() {
  if (hSet) DestroyWindow(hSet);
}

void uiThemeChanged() {
  makeBrushes();
  makeFonts();
  // The macro editor and the job queue paint from the same palette.
  for (const wchar_t* cls : {L"VykMacroEditor", L"VykQueue"})
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, cls, nullptr)) != nullptr;)
      if (GetWindowThreadProcessId(w, nullptr) == GetCurrentThreadId())
        RedrawWindow(w, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  if (!hSet) return;
  for (HWND c : {hNav, hProfile}) dark_control(c, gHost.dark);
  applyFonts();
  PostMessageW(hSet, WM_APP + 11, 0, 0);
  RedrawWindow(hSet, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void uiRebuild() {
  if (hSet) PostMessageW(hSet, WM_APP + 11, 0, 0);
}

void uiRefreshStatus() {
  if (hSet) PostMessageW(hSet, WM_APP + 12, 0, 0);
}

void uiProfileChanged() {
  if (!hSet) return;
  refreshProfileCombo();
  PostMessageW(hSet, WM_APP + 11, 0, 0);
  PostMessageW(hSet, WM_APP + 12, 0, 0);
}

}  // namespace internal
}  // namespace vyk
