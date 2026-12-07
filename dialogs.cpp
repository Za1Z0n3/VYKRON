#include "app.h"
// ================= menu helpers / information =================
std::wstring shorten_w(const std::wstring& s, size_t maxLen) {
  if (s.size() <= maxLen) return s;
  if (maxLen < 4) return s.substr(0, maxLen);
  return s.substr(0, maxLen - 3) + L"...";
}

std::wstring menu_escape(const std::wstring& s) {
  std::wstring out;
  out.reserve(s.size() + 8);
  for (wchar_t c : s) {
    if (c == L'&') out += L"&&";
    else if (c == L'\t' || c == L'\r' || c == L'\n') out += L' ';
    else out.push_back(c);
  }
  return out;
}

std::wstring format_speed(double v) {
  wchar_t b[32];
  swprintf(b, 32, L"%.2fx", v);
  std::wstring s = b;
  while (s.size() > 3 && s[s.size() - 2] == L'0') s.erase(s.size() - 2, 1);
  return s;
}

std::wstring format_delay(double v) {
  wchar_t b[32];
  swprintf(b, 32, L"%+.2f s", v);
  return b;
}

bool parse_double_text(const std::wstring& text, double& out) {
  std::wstring t = trim_w(text);
  if (t.empty()) return false;
  wchar_t* end = nullptr;
  double v = wcstod(t.c_str(), &end);
  while (end && *end && iswspace(*end)) end++;
  if (end == t.c_str() || (end && *end)) return false;
  out = v;
  return true;
}

bool parse_clock_text(const std::wstring& text, double& out) {
  std::wstring t = trim_w(text);
  if (t.empty()) return false;
  double parts[3] = {0, 0, 0};
  int n = 0;
  size_t pos = 0;
  while (n < 3) {
    size_t c = t.find(L':', pos);
    std::wstring p = trim_w(t.substr(pos, c == std::wstring::npos ? std::wstring::npos : c - pos));
    if (p.empty()) return false;
    wchar_t* end = nullptr;
    parts[n++] = wcstod(p.c_str(), &end);
    if (end == p.c_str()) return false;
    if (c == std::wstring::npos) break;
    pos = c + 1;
  }
  if (!n) return false;
  double total = 0;
  for (int i = 0; i < n; ++i) total = total * 60 + parts[i];
  out = total;
  return true;
}

std::wstring metadata_value(AVDictionary* d, const char* key) {
  AVDictionaryEntry* e = av_dict_get(d, key, nullptr, 0);
  return e && e->value ? from_utf8(e->value) : std::wstring();
}

static std::wstring stream_details(AVFormatContext* f, unsigned index) {
  AVStream* st = f->streams[index];
  AVCodecParameters* cp = st->codecpar;
  const char* cn = avcodec_get_name(cp->codec_id);
  std::wstring type = cp->codec_type == AVMEDIA_TYPE_VIDEO ? L"Video" :
                      cp->codec_type == AVMEDIA_TYPE_AUDIO ? L"Audio" :
                      cp->codec_type == AVMEDIA_TYPE_SUBTITLE ? L"Subtitle" : L"Data";
  std::wstring s = L"  #" + std::to_wstring(index) + L"  " + type + L": " + from_utf8(cn ? cn : "unknown");
  std::wstring lang = metadata_value(st->metadata, "language");
  std::wstring title = metadata_value(st->metadata, "title");
  if (!lang.empty()) s += L"  [" + lang + L"]";
  if (!title.empty()) s += L"  " + title;
  if (cp->codec_type == AVMEDIA_TYPE_VIDEO) {
    AVRational fr = av_guess_frame_rate(f, st, nullptr);
    s += L"\n        " + std::to_wstring(cp->width) + L"x" + std::to_wstring(cp->height);
    if (fr.num > 0 && fr.den > 0) {
      wchar_t b[32];
      swprintf(b, 32, L" @ %.3f fps", av_q2d(fr));
      s += b;
    }
    const char* pf = av_get_pix_fmt_name((AVPixelFormat)cp->format);
    if (pf) s += L", " + from_utf8(pf);
    if (cp->bit_rate > 0) s += L", " + std::to_wstring(cp->bit_rate / 1000) + L" kb/s";
  } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
    s += L"\n        " + std::to_wstring(cp->sample_rate) + L" Hz, " +
         std::to_wstring(cp->ch_layout.nb_channels) + L" ch";
    const char* sf = av_get_sample_fmt_name((AVSampleFormat)cp->format);
    if (sf) s += L", " + from_utf8(sf);
    if (cp->bit_rate > 0) s += L", " + std::to_wstring(cp->bit_rate / 1000) + L" kb/s";
  }
  return s;
}

std::wstring build_media_info(bool codecOnly) {
  if (!fmt) return L"No media is loaded.";
  std::wstring s;
  if (!codecOnly) {
    s += L"File: " + curPath + L"\n";
    std::wstring title = metadata_value(fmt->metadata, "title");
    if (!title.empty()) s += L"Title: " + title + L"\n";
    const char* fn = fmt->iformat && fmt->iformat->long_name ? fmt->iformat->long_name : "unknown";
    s += L"Format: " + from_utf8(fn) + L"\n";
    double d = fmt->duration > 0 ? fmt->duration / (double)AV_TIME_BASE : dur;
    s += L"Duration: " + ftime(d) + L"\n";
    if (fmt->bit_rate > 0) s += L"Bit rate: " + std::to_wstring(fmt->bit_rate / 1000) + L" kb/s\n";
    s += L"Start time: " + num(tstart, L" s") + L"\n";
  }
  s += L"Streams: " + std::to_wstring(fmt->nb_streams);
  for (unsigned i = 0; i < fmt->nb_streams; ++i) s += L"\n" + stream_details(fmt, i);
  return s;
}

void show_media_information(bool codecOnly) {
  if (!fmt) { show_info(L"VYKRON", L"No media is loaded."); return; }
  std::wstring s = build_media_info(codecOnly);
  show_info(codecOnly ? L"Codec Information" : L"Media Information", s);
}

void show_video_stats() {
  if (!fmt || vi < 0) { show_info(L"Video Statistics", L"No video stream is loaded."); return; }
  std::wstring s = build_media_info(true);
  s += L"\n\nPlayback:\n";
  s += L"Decoder: " + std::wstring(vc ? from_utf8(avcodec_get_name(vc->codec_id)) : L"n/a");
  if (vc) s += L" (" + std::to_wstring(vc->thread_count) + L" threads)";
  s += L"\nDisplay aspect: ";
  wchar_t b[64];
  swprintf(b, 64, L"%.3f:1", dar);
  s += b;
  s += L"\nFrame duration: ";
  swprintf(b, 64, L"%.2f ms", fd * 1000);
  s += b;
  s += L"\nDropped frames: " + std::to_wstring(dropped.load()) +
       L" (decode-late " + std::to_wstring(dropDecodeLate.load()) +
       L", queue-late " + std::to_wstring(dropQueueLate.load()) + L")";
  show_info(L"Video Statistics", s);
}

// ================= small dialogs =================
// Every utility window is built from the ui kit: the player's title strip, flat fields, the same buttons.
static BOOL CALLBACK set_font_child(HWND c, LPARAM) {
  wchar_t cls[32]{};
  GetClassNameW(c, cls, (int)std::size(cls));
  bool button = !_wcsicmp(cls, L"Button");
  SendMessageW(c, WM_SETFONT, (WPARAM)ui::font(button ? 14 : 15, button), TRUE);
  // Keeps the scroll bars of lists and long text dark.
  if (!_wcsicmp(cls, L"Edit") || !_wcsicmp(cls, L"ComboBox") || !_wcsicmp(cls, L"ListBox"))
    SetWindowTheme(c, darkTheme ? L"DarkMode_Explorer" : L"", nullptr);
  return TRUE;
}
// The class icon of a dialog is only refreshed while one of its windows exists, so a dialog opened after a
// theme switch has to take the current icon itself.
void init_dialog(HWND h) {
  EnumChildWindows(h, set_font_child, 0);
  ui::skin(h, ui::PANEL);
  apply_app_icon(h);
}

static HWND dlg_label(HWND h, const wchar_t* text, int x, int y, int w, int hgt, int id = 0, bool muted = false,
                      DWORD style = 0) {
  HWND c = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | style, x, y, w, hgt, h,
                         (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
  if (c && muted) SetPropW(c, L"uiMuted", (HANDLE)1);
  return c;
}

static HWND dlg_button(HWND h, const wchar_t* text, int x, int y, int w, int id, int hgt = 32) {
  return CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x, y, w, hgt, h,
                       (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
}

static HWND dlg_slider(HWND h, int x, int y, int w, int id, int lo, int hi) {
  HWND tb = CreateWindowW(L"msctls_trackbar32", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_NOTICKS | TBS_HORZ,
                          x, y, w, 32, h, (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
  SendMessageW(tb, TBM_SETRANGE, TRUE, MAKELPARAM(lo, hi));
  return tb;
}

// The affirmative action stands out in every utility window; navigation and destructive ones stay neutral.
void paint_dialog_button(const DRAWITEMSTRUCT* di) {
  wchar_t text[64]{};
  GetWindowTextW(di->hwndItem, text, (int)std::size(text));
  bool primary = !wcscmp(text, L"Apply") || !wcscmp(text, L"OK") || !wcscmp(text, L"Save") || !wcscmp(text, L"Play");
  ui::button(di, ui::PANEL, primary ? ui::PRIMARY : ui::SECONDARY);
}

// Playlist rows sit in a recessed well: the playing entry carries the accent play mark, the others their number.
static void paint_playlist_item(const DRAWITEMSTRUCT* di) {
  if (di->itemID == (UINT)-1) return;
  HDC dc = di->hDC;
  RECT r = di->rcItem;
  bool sel = (di->itemState & ODS_SELECTED) != 0, playing = (int)di->itemID == playlistIndex;
  HBRUSH bg = CreateSolidBrush(C_BG);
  FillRect(dc, &r, bg);
  DeleteObject(bg);
  {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    if (sel) {
      Gdiplus::RectF rf((Gdiplus::REAL)r.left + 2, (Gdiplus::REAL)r.top + 2, (Gdiplus::REAL)(r.right - r.left) - 4,
                        (Gdiplus::REAL)(r.bottom - r.top) - 4);
      fill_round(g, rf, 6, gp(blend_color(C_BG, C_ACCENT, darkTheme ? 0.22 : 0.12)));
      fill_round(g, Gdiplus::RectF(rf.X + 1, rf.Y + rf.Height * 0.25f, 3, rf.Height * 0.5f), 1.5f, gp(C_ACCENT));
    }
    if (playing) {
      float s = 12, y = (r.top + r.bottom - s) * 0.5f;
      ui::glyph(g, ui::G_PLAY, Gdiplus::RectF((Gdiplus::REAL)r.left + 14, y, s, s), gp(C_ACCENT), 1.2f);
    }
  }
  SetBkMode(dc, TRANSPARENT);
  if (!playing) {
    wchar_t num[16];
    swprintf(num, 16, L"%u", di->itemID + 1);
    RECT nr{r.left + 6, r.top, r.left + 36, r.bottom};
    SetTextColor(dc, C_MUTED);
    HGDIOBJ of = SelectObject(dc, ui::font(13));
    DrawTextW(dc, num, -1, &nr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, of);
  }
  wchar_t text[512] = L"";
  SendMessageW(di->hwndItem, LB_GETTEXT, di->itemID, (LPARAM)text);
  RECT tr{r.left + 44, r.top, r.right - 10, r.bottom};
  SetTextColor(dc, playing ? (darkTheme ? RGB(0xFF, 0xFF, 0xFF) : C_ACCENT) : C_TEXT);
  HGDIOBJ of = SelectObject(dc, ui::font(15, playing));
  DrawTextW(dc, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, of);
}

// Media text, errors and confirmations used to land in native message boxes: a white window in the middle of a
// dark player.  One window class serves both the modeless info panels and the modal Yes/No questions.
struct MsgState {
  std::wstring title, body, yesLabel;
  int bodyH = 0;
  bool modal = false, yes = false, answered = false;
};

static std::wstring to_crlf(const std::wstring& s) {  // a multi-line EDIT only breaks on CRLF
  std::wstring t;
  t.reserve(s.size() + 32);
  for (size_t k = 0; k < s.size(); ++k) {
    if (s[k] == L'\n' && (k == 0 || s[k - 1] != L'\r')) t += L'\r';
    t += s[k];
  }
  return t;
}

// The text column is sized from the edit's own line count: DrawText's calculated height is a few pixels short
// of what a multi-line EDIT renders, which clipped the last line.
static void layout_msg(HWND h, MsgState* st) {
  HWND e = GetDlgItem(h, 4600);
  if (!e || !st) return;
  HDC dc = GetDC(e);
  HGDIOBJ of = SelectObject(dc, (HFONT)SendMessageW(e, WM_GETFONT, 0, 0));
  TEXTMETRICW tm{};
  GetTextMetricsW(dc, &tm);
  SelectObject(dc, of);
  ReleaseDC(e, dc);
  int lh = tm.tmHeight + tm.tmExternalLeading;
  const int W = 620, maxH = 300, x = st->modal ? 22 : 30, top = st->modal ? 22 : 30, w = W - 2 * x;
  int bar = GetSystemMetrics(SM_CXVSCROLL), hgt = 0;
  for (int pass = 0; pass < 2; ++pass) {
    ShowScrollBar(e, SB_VERT, FALSE);
    SetWindowPos(e, nullptr, x, top, pass ? w - bar : w, maxH, SWP_NOZORDER | SWP_NOACTIVATE);
    int lines = std::max<int>(1, (int)SendMessageW(e, EM_GETLINECOUNT, 0, 0));
    hgt = lines * lh + 8;
    if (hgt <= maxH) break;
    ShowScrollBar(e, SB_VERT, TRUE);
  }
  if (hgt > maxH) {
    hgt = maxH;
    ShowScrollBar(e, SB_VERT, TRUE);
  }
  SetWindowPos(e, nullptr, x, top, w, hgt, SWP_NOZORDER | SWP_NOACTIVATE);
  st->bodyH = hgt;
  int y = top + hgt + (st->modal ? 20 : 30), bx = W - 20 - 100;
  if (st->modal) {
    SetWindowPos(GetDlgItem(h, 4602), nullptr, bx, y, 100, 32, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(GetDlgItem(h, 4603), nullptr, bx - 108, y, 100, 32, SWP_NOZORDER | SWP_NOACTIVATE);
  } else {
    SetWindowPos(GetDlgItem(h, 4601), nullptr, bx, y, 100, 32, SWP_NOZORDER | SWP_NOACTIVATE);
    SetPropW(h, L"uiFooter", (HANDLE)(INT_PTR)(y - 16));
  }
  ui::set_client(h, W, y + 32 + 16);
}

static HWND msg_create(HWND owner, MsgState* st) {
  st->body = to_crlf(st->body);
  HWND h = ui::create(L"VykInfo", st->title.c_str(), 620, 240, owner, st);
  if (!h) return nullptr;
  layout_msg(h, st);
  ui::center(h, owner);
  ShowWindow(h, SW_SHOW);
  return h;
}

LRESULT CALLBACK infoproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  auto* st = (MsgState*)GetWindowLongPtrW(h, GWLP_USERDATA);
  switch (m) {
    case WM_CREATE: {
      auto* cs = (CREATESTRUCTW*)l;
      st = (MsgState*)cs->lpCreateParams;
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
      HWND e = CreateWindowExW(0, L"EDIT", st ? st->body.c_str() : L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                               30, 30, 560, 60, h, (HMENU)4600, GetModuleHandleW(0), 0);
      if (st && !st->modal) SetPropW(e, L"uiWell", (HANDLE)1);
      if (st && st->modal) {
        dlg_button(h, L"No", 0, 0, 100, 4603);
        dlg_button(h, st->yesLabel.c_str(), 0, 0, 100, 4602);
      } else {
        dlg_button(h, L"Close", 0, 0, 100, 4601);
      }
      init_dialog(h);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
      bool well = !(st && st->modal);
      SetTextColor((HDC)w, C_TEXT);
      SetBkColor((HDC)w, well ? C_BG : C_PANEL);
      return (LRESULT)(well ? brBg : brPanel);
    }
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      if (di->CtlID == 4602) ui::button(di, ui::PANEL, ui::PRIMARY);
      else paint_dialog_button(di);
      return TRUE;
    }
    case WM_COMMAND: {
      int cmd = LOWORD(w);
      if (cmd == 4601) DestroyWindow(h);
      else if (cmd == 4602 && st) { st->yes = true; st->answered = true; DestroyWindow(h); }
      else if (cmd == 4603 && st) { st->yes = false; st->answered = true; DestroyWindow(h); }
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      if (hMsg == h) hMsg = nullptr;
      if (st && !st->modal) delete st;  // the modal caller still reads the answer
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_info(const std::wstring& title, const std::wstring& body, HWND owner) {
  if (hMsg) DestroyWindow(hMsg);
  auto* st = new MsgState{};
  st->title = title;
  st->body = body;
  hMsg = msg_create(owner ? owner : hwnd, st);
  if (!hMsg) {
    delete st;
    return;
  }
  SetForegroundWindow(hMsg);
}

// Modal question with the player's palette.  Enter confirms, Escape cancels.
bool ask(HWND owner, const std::wstring& title, const std::wstring& body,
                const std::wstring& yesLabel) {
  auto* st = new MsgState{};
  st->title = title;
  st->body = body;
  st->yesLabel = yesLabel;
  st->modal = true;
  if (owner) EnableWindow(owner, FALSE);
  HWND h = msg_create(owner, st);
  if (!h) {
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    delete st;
    return false;
  }
  UpdateWindow(h);
  MSG msg{};
  while (IsWindow(h) && GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { SendMessageW(h, WM_COMMAND, 4602, 0); continue; }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { SendMessageW(h, WM_COMMAND, 4603, 0); continue; }
    if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  }
  bool yes = st->answered && st->yes;
  delete st;
  if (!IsWindow(h) && msg.message == WM_QUIT) PostQuitMessage((int)msg.wParam);
  if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
  return yes;
}

struct PromptState { std::wstring label, value; bool ok = false; };

LRESULT CALLBACK promptproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  auto* st = (PromptState*)GetWindowLongPtrW(h, GWLP_USERDATA);
  switch (m) {
    case WM_CREATE: {
      auto* cs = (CREATESTRUCTW*)l;
      st = (PromptState*)cs->lpCreateParams;
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)st);
      dlg_label(h, st ? st->label.c_str() : L"", 20, 18, 448, 20);
      CreateWindowExW(0, L"EDIT", st ? st->value.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                      20, 46, 448, 34, h, (HMENU)4300, GetModuleHandleW(0), 0);
      dlg_button(h, L"OK", 260, 100, 100, 4301);
      dlg_button(h, L"Cancel", 368, 100, 100, 4302);
      init_dialog(h);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(w) == 4301 && st) {
        HWND e = GetDlgItem(h, 4300);
        int n = GetWindowTextLengthW(e);
        std::wstring v(n + 1, L'\0');
        GetWindowTextW(e, v.data(), n + 1);
        v.resize(wcslen(v.c_str()));
        st->value = v; st->ok = true;
        DestroyWindow(h);
      } else if (LOWORD(w) == 4302) DestroyWindow(h);
      return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_CTLCOLOREDIT: return ui::ctl_field((HDC)w);
    case WM_DRAWITEM: paint_dialog_button((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

bool prompt_text(const wchar_t* title, const wchar_t* label, std::wstring& value, HWND owner) {
  PromptState st;
  st.label = label;
  st.value = value;
  HWND own = owner ? owner : hwnd;
  EnableWindow(own, FALSE);
  HWND h = ui::create(L"VykPrompt", title, 488, 152, own, &st);
  if (!h) { EnableWindow(own, TRUE); return false; }
  ShowWindow(h, SW_SHOW);
  UpdateWindow(h);
  HWND edit = GetDlgItem(h, 4300);
  if (edit) { SetFocus(edit); SendMessageW(edit, EM_SETSEL, 0, -1); }
  MSG msg{};
  while (IsWindow(h) && GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { SendMessageW(h, WM_COMMAND, 4301, 0); continue; }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { SendMessageW(h, WM_COMMAND, 4302, 0); continue; }
    if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  }
  if (!IsWindow(h) && msg.message == WM_QUIT) PostQuitMessage((int)msg.wParam);
  EnableWindow(own, TRUE);
  SetForegroundWindow(own);
  if (st.ok) value = st.value;
  return st.ok;
}

// Name, slider and value in one row; the value label (id) is updated by the caller.
static void slider_row(HWND h, int y, const wchar_t* name, int nameW, int slider, int lo, int hi, int value) {
  dlg_label(h, name, 22, y + 6, nameW, 20);
  dlg_slider(h, 22 + nameW, y, 440 - 22 - nameW - 58, slider, lo, hi);
  HWND v = dlg_label(h, L"", 440 - 56, y + 6, 56, 20, value, true, SS_RIGHT);
  SendMessageW(v, WM_SETFONT, (WPARAM)ui::font(14, true), FALSE);
}

// ---- color adjustments ----
static void update_color_labels(HWND h) {
  wchar_t b[32];
  swprintf(b, 32, L"%+.0f", brightness * 100); SetWindowTextW(GetDlgItem(h, 4020), b);
  swprintf(b, 32, L"%.2f", contrast); SetWindowTextW(GetDlgItem(h, 4021), b);
  swprintf(b, 32, L"%.2f", saturation); SetWindowTextW(GetDlgItem(h, 4022), b);
  swprintf(b, 32, L"%.2f", gamma); SetWindowTextW(GetDlgItem(h, 4023), b);
}

static void set_color_positions(HWND h) {
  SendMessageW(GetDlgItem(h, 4001), TBM_SETPOS, TRUE, std::clamp((int)std::lround(100 + brightness * 100), 0, 200));
  SendMessageW(GetDlgItem(h, 4002), TBM_SETPOS, TRUE, std::clamp((int)std::lround(contrast * 100), 0, 200));
  SendMessageW(GetDlgItem(h, 4003), TBM_SETPOS, TRUE, std::clamp((int)std::lround(saturation * 100), 0, 200));
  SendMessageW(GetDlgItem(h, 4004), TBM_SETPOS, TRUE, std::clamp((int)std::lround(gamma * 100), 10, 300));
  update_color_labels(h);
}

static void read_color_positions(HWND h) {
  brightness = (float)((int)SendMessageW(GetDlgItem(h, 4001), TBM_GETPOS, 0, 0) - 100) / 100.f;
  contrast = (float)(int)SendMessageW(GetDlgItem(h, 4002), TBM_GETPOS, 0, 0) / 100.f;
  saturation = (float)(int)SendMessageW(GetDlgItem(h, 4003), TBM_GETPOS, 0, 0) / 100.f;
  gamma = (float)(int)SendMessageW(GetDlgItem(h, 4004), TBM_GETPOS, 0, 0) / 100.f;
  update_color_labels(h);
  if (lastf) draw();
}

LRESULT CALLBACK colorproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE: {
      const wchar_t* names[] = {L"Brightness", L"Contrast", L"Saturation", L"Gamma"};
      for (int i = 0; i < 4; ++i)
        slider_row(h, 22 + i * 44, names[i], 100, 4001 + i, i == 3 ? 10 : 0, i == 3 ? 300 : 200, 4020 + i);
      dlg_button(h, L"Reset", 20, 222, 100, 4010);
      dlg_button(h, L"Close", 340, 222, 100, 4011);
      SetPropW(h, L"uiFooter", (HANDLE)(INT_PTR)206);
      init_dialog(h);
      set_color_positions(h);
      return 0;
    }
    case WM_HSCROLL:
      read_color_positions(h);
      if (l) InvalidateRect((HWND)l, nullptr, FALSE);  // the round knob is wider than the native thumb
      return 0;
    case WM_NOTIFY: {
      auto* nh = (NMHDR*)l;
      if (nh && nh->code == NM_CUSTOMDRAW) return ui::slider((NMCUSTOMDRAW*)nh, ui::PANEL);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(w) == 4010) {
        brightness = 0; contrast = saturation = gamma = 1;
        set_color_positions(h);
        if (lastf) draw();
      } else if (LOWORD(w) == 4011) DestroyWindow(h);
      return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_DRAWITEM: paint_dialog_button((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: hColorDlg = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_color_adjustments() {
  if (hColorDlg) { ShowWindow(hColorDlg, SW_SHOWNORMAL); SetForegroundWindow(hColorDlg); return; }
  hColorDlg = ui::create(L"VykColor", L"Color Adjustments", 460, 274, hwnd);
  if (hColorDlg) ShowWindow(hColorDlg, SW_SHOW);
}

// ---- equalizer ----
static const float kEqPresets[4][3] = {{0, 0, 0}, {8, 1, -2}, {-3, 5, 2}, {-2, 0, 8}};  // flat, bass, vocal, treble

static void update_eq_labels(HWND h) {
  wchar_t b[32];
  swprintf(b, 32, L"%+.1f dB", eqLowDb.load()); SetWindowTextW(GetDlgItem(h, 4120), b);
  swprintf(b, 32, L"%+.1f dB", eqMidDb.load()); SetWindowTextW(GetDlgItem(h, 4121), b);
  swprintf(b, 32, L"%+.1f dB", eqHighDb.load()); SetWindowTextW(GetDlgItem(h, 4122), b);
  for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(h, 4110 + i), nullptr, FALSE);  // the active preset chip
}

static void set_eq_positions(HWND h) {
  SendMessageW(GetDlgItem(h, 4101), TBM_SETPOS, TRUE, std::clamp((int)std::lround(eqLowDb.load()) + 12, 0, 24));
  SendMessageW(GetDlgItem(h, 4102), TBM_SETPOS, TRUE, std::clamp((int)std::lround(eqMidDb.load()) + 12, 0, 24));
  SendMessageW(GetDlgItem(h, 4103), TBM_SETPOS, TRUE, std::clamp((int)std::lround(eqHighDb.load()) + 12, 0, 24));
  update_eq_labels(h);
}

static void read_eq_positions(HWND h) {
  eqLowDb = (float)((int)SendMessageW(GetDlgItem(h, 4101), TBM_GETPOS, 0, 0) - 12);
  eqMidDb = (float)((int)SendMessageW(GetDlgItem(h, 4102), TBM_GETPOS, 0, 0) - 12);
  eqHighDb = (float)((int)SendMessageW(GetDlgItem(h, 4103), TBM_GETPOS, 0, 0) - 12);
  eqVersion++;
  update_eq_labels(h);
}

static void set_eq_preset(HWND h, float low, float mid, float high) {
  eqLowDb = low; eqMidDb = mid; eqHighDb = high; eqVersion++;
  set_eq_positions(h);
}

static bool eq_preset_active(int i) {
  return eqLowDb.load() == kEqPresets[i][0] && eqMidDb.load() == kEqPresets[i][1] && eqHighDb.load() == kEqPresets[i][2];
}

LRESULT CALLBACK eqproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE: {
      const wchar_t* names[] = {L"Low (250 Hz)", L"Mid", L"High (4 kHz)"};
      for (int i = 0; i < 3; ++i) slider_row(h, 22 + i * 44, names[i], 104, 4101 + i, 0, 24, 4120 + i);
      const wchar_t* presets[] = {L"Flat", L"Bass", L"Vocal", L"Treble"};
      dlg_label(h, L"Presets", 22, 162 + 6, 104, 20, 0, true);
      for (int i = 0; i < 4; ++i) dlg_button(h, presets[i], 126 + i * 78, 162, 70, 4110 + i, 30);
      dlg_button(h, L"Reset", 20, 226, 100, 4114);
      dlg_button(h, L"Close", 340, 226, 100, 4115);
      SetPropW(h, L"uiFooter", (HANDLE)(INT_PTR)210);
      init_dialog(h);
      set_eq_positions(h);
      return 0;
    }
    case WM_HSCROLL:
      read_eq_positions(h);
      if (l) InvalidateRect((HWND)l, nullptr, FALSE);
      return 0;
    case WM_NOTIFY: {
      auto* nh = (NMHDR*)l;
      if (nh && nh->code == NM_CUSTOMDRAW) return ui::slider((NMCUSTOMDRAW*)nh, ui::PANEL);
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(w);
      if (id >= 4110 && id <= 4113) set_eq_preset(h, kEqPresets[id - 4110][0], kEqPresets[id - 4110][1], kEqPresets[id - 4110][2]);
      else if (id == 4114) set_eq_preset(h, 0, 0, 0);
      else if (id == 4115) DestroyWindow(h);
      return 0;
    }
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      if (di->CtlID >= 4110 && di->CtlID <= 4113)
        ui::button(di, ui::PANEL, eq_preset_active(di->CtlID - 4110) ? ui::CHIP_ON : ui::CHIP);
      else paint_dialog_button(di);
      return TRUE;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: hEqDlg = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_equalizer() {
  if (hEqDlg) { ShowWindow(hEqDlg, SW_SHOWNORMAL); SetForegroundWindow(hEqDlg); return; }
  hEqDlg = ui::create(L"VykEq", L"Equalizer", 460, 278, hwnd);
  if (hEqDlg) ShowWindow(hEqDlg, SW_SHOW);
}

// ---- cache settings ----
static void apply_cache_dialog(HWND h) {
  BOOL ok = FALSE;
  int cacheMb = (int)GetDlgItemInt(h, 4201, &ok, FALSE); if (!ok) cacheMb = (int)(cacheCap >> 20);
  int hardMb = (int)GetDlgItemInt(h, 4202, &ok, FALSE); if (!ok) hardMb = (int)(hardCap >> 20);
  int qf = (int)GetDlgItemInt(h, 4203, &ok, FALSE); if (!ok) qf = prefQueueFrames;
  int hf = (int)GetDlgItemInt(h, 4204, &ok, FALSE); if (!ok) hf = prefHistFrames;
  cacheMb = std::clamp(cacheMb, 16, 4096);
  hardMb = std::clamp(hardMb, 64, 8192);
  if (hardMb < cacheMb) hardMb = cacheMb;
  qf = std::clamp(qf, 1, 64);
  hf = std::clamp(hf, 0, 16);
  {
    std::lock_guard<std::mutex> l(mtx);
    cacheCap = (size_t)cacheMb << 20;
    hardCap = (size_t)hardMb << 20;
    prefQueueFrames = qf;
    prefHistFrames = hf;
    qmax = std::clamp<size_t>((size_t)qf, 1, 64);
    hmax = std::clamp(hf, 0, 16);
    if (preRender) qmax = std::min<size_t>(64, qmax + 4);
  }
  cv.notify_all();
  wchar_t b[16];
  swprintf(b, 16, L"%d", cacheMb); SetDlgItemTextW(h, 4201, b);
  swprintf(b, 16, L"%d", hardMb); SetDlgItemTextW(h, 4202, b);
  swprintf(b, 16, L"%d", qf); SetDlgItemTextW(h, 4203, b);
  swprintf(b, 16, L"%d", hf); SetDlgItemTextW(h, 4204, b);
}

LRESULT CALLBACK cacheproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE: {
      const wchar_t* names[] = {L"Demux cache (MB)", L"Hard memory cap (MB)", L"Decoded queue (frames)", L"Frame history (frames)"};
      const int vals[] = {(int)(cacheCap >> 20), (int)(hardCap >> 20), prefQueueFrames, prefHistFrames};
      for (int i = 0; i < 4; ++i) {
        int y = 22 + i * 44;
        dlg_label(h, names[i], 22, y + 7, 250, 20);
        wchar_t b[16]; swprintf(b, 16, L"%d", vals[i]);
        CreateWindowExW(0, L"EDIT", b, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
                        300, y, 120, 34, h, (HMENU)(INT_PTR)(4201 + i), GetModuleHandleW(0), 0);
      }
      dlg_button(h, L"Defaults", 20, 222, 100, 4211);
      dlg_button(h, L"Close", 212, 222, 100, 4212);
      dlg_button(h, L"Apply", 320, 222, 100, 4210);
      SetPropW(h, L"uiFooter", (HANDLE)(INT_PTR)206);
      init_dialog(h);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(w) == 4210) apply_cache_dialog(h);
      else if (LOWORD(w) == 4211) {
        SetDlgItemInt(h, 4201, 64, FALSE);
        SetDlgItemInt(h, 4202, 512, FALSE);
        SetDlgItemInt(h, 4203, kMaxVideoQ, FALSE);
        SetDlgItemInt(h, 4204, kHist, FALSE);
        apply_cache_dialog(h);
      } else if (LOWORD(w) == 4212) DestroyWindow(h);
      return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_CTLCOLOREDIT: return ui::ctl_field((HDC)w);
    case WM_DRAWITEM: paint_dialog_button((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: hCacheDlg = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_cache_settings() {
  if (hCacheDlg) { ShowWindow(hCacheDlg, SW_SHOWNORMAL); SetForegroundWindow(hCacheDlg); return; }
  hCacheDlg = ui::create(L"VykCache", L"Cache Settings", 440, 274, hwnd);
  if (hCacheDlg) ShowWindow(hCacheDlg, SW_SHOW);
}

// ---- performance monitor ----
// One labelled row per figure instead of "|"-joined lines; ids 4401.. are the values.
static const wchar_t* const kPerfRows[] = {L"CPU", L"Memory", L"GPU", L"Queues", L"Audio",
                                           L"Dropped frames", L"Playback", L"Cache", L"Media"};

static void update_perf_window(HWND h) {
  wchar_t b[160];
  auto put = [&](int row) { SetWindowTextW(GetDlgItem(h, 4401 + row), b); };
  PROCESS_MEMORY_COUNTERS pmc{};
  GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
  swprintf(b, 160, L"%.1f %%", (double)sCpu.load()); put(0);
  swprintf(b, 160, L"%.1f MB working set", pmc.WorkingSetSize / 1048576.0); put(1);
  swprintf(b, 160, L"decode %.1f %%   \u00B7   3D %.1f %%   \u00B7   compute %.1f %%", (double)sDec.load(),
           (double)s3d.load(), (double)sCompute.load()); put(2);
  size_t q = 0, pq = 0, ab = 0;
  double clk = 0;
  {
    std::lock_guard<std::mutex> l(mtx);
    q = vq.size();
    pq = vpq.size();
    ab = aring.size();
    if (fmt) clk = clock_s();
  }
  swprintf(b, 160, L"%zu decoded frames   \u00B7   %zu packets", q, pq); put(3);
  swprintf(b, 160, L"%.0f ms buffered   \u00B7   clock %.2f s", ab * 1000.0 / kBps, clk); put(4);
  swprintf(b, 160, L"%d   (decode %d, queue %d)", dropped.load(), dropDecodeLate.load(), dropQueueLate.load()); put(5);
  swprintf(b, 160, L"%.2fx   \u00B7   volume %d %%   \u00B7   delay %+.2f s", playSpeed, vol, audioDelay); put(6);
  swprintf(b, 160, L"%zu MB   \u00B7   hard cap %zu MB   \u00B7   UI scale %d %%", cacheCap >> 20, hardCap >> 20,
           (int)std::lround(uiScale * 100)); put(7);
  SetWindowTextW(GetDlgItem(h, 4401 + 8), fmt ? display_name(curPath).c_str() : L"no media");
}

LRESULT CALLBACK perfproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      for (int i = 0; i < 9; ++i) {
        int y = 20 + i * 30;
        dlg_label(h, kPerfRows[i], 22, y, 130, 22, 0, true);
        dlg_label(h, L"", 156, y, 304, 22, 4401 + i, false, SS_ENDELLIPSIS);
      }
      init_dialog(h);
      SetTimer(h, 1, 500, nullptr);
      update_perf_window(h);
      return 0;
    case WM_TIMER: update_perf_window(h); return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: KillTimer(h, 1); hPerfDlg = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_performance_monitor() {
  if (hPerfDlg) { ShowWindow(hPerfDlg, SW_SHOWNORMAL); SetForegroundWindow(hPerfDlg); return; }
  hPerfDlg = ui::create(L"VykPerf", L"Performance Monitor", 480, 296, hwnd);
  if (hPerfDlg) ShowWindow(hPerfDlg, SW_SHOW);
}

// ---- playlist window ----
void refresh_playlist_window() {
  if (!hPlaylist) return;
  HWND lb = GetDlgItem(hPlaylist, 3001);
  if (!lb) return;
  SendMessageW(lb, LB_RESETCONTENT, 0, 0);
  for (size_t i = 0; i < playlist.size(); ++i) {
    std::wstring name = display_name(playlist[i]);
    int at = (int)SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)name.c_str());
    if (at >= 0) SendMessageW(lb, LB_SETITEMDATA, at, (LPARAM)i);
  }
  if (playlistIndex >= 0 && playlistIndex < (int)playlist.size()) {
    SendMessageW(lb, LB_SETCURSEL, playlistIndex, 0);
    SendMessageW(lb, LB_SETTOPINDEX, std::max(0, playlistIndex - 5), 0);
  }
  std::wstring status;
  if (playlist.empty()) status = L"Playlist is empty.";
  else {
    wchar_t b[128];
    swprintf(b, 128, L"%zu item%s", playlist.size(), playlist.size() == 1 ? L"" : L"s");
    status = b;
    if (playlistIndex >= 0 && playlistIndex < (int)playlist.size())
      status += L"  \u2014  playing #" + std::to_wstring(playlistIndex + 1) + L": " + display_name(playlist[playlistIndex]);
  }
  SetWindowTextW(GetDlgItem(hPlaylist, 3020), status.c_str());
  SetWindowTextW(hPlaylist, (L"VYKRON Playlist (" + std::to_wstring(playlist.size()) + L")").c_str());
}

static int playlist_selected() {
  if (!hPlaylist) return -1;
  return (int)SendMessageW(GetDlgItem(hPlaylist, 3001), LB_GETCURSEL, 0, 0);
}

LRESULT CALLBACK playlistproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE: {
      HWND lb = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY |
                                LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                                24, 24, 492, 284, h, (HMENU)3001, GetModuleHandleW(0), 0);
      if (lb) {
        SendMessageW(lb, LB_SETITEMHEIGHT, 0, px(32));
        SetPropW(lb, L"uiWell", (HANDLE)1);
      }
      dlg_button(h, L"Play", 16, 332, 80, 3010);
      dlg_button(h, L"Remove", 104, 332, 88, 3011);
      dlg_button(h, L"Up", 200, 332, 56, 3012);
      dlg_button(h, L"Down", 264, 332, 68, 3013);
      dlg_button(h, L"Clear", 340, 332, 68, 3014);
      dlg_button(h, L"Close", 424, 332, 100, 3015);
      dlg_label(h, L"", 18, 378, 506, 20, 3020, true, SS_ENDELLIPSIS);
      init_dialog(h);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(w) == 3001 && HIWORD(w) == LBN_DBLCLK) {
        int sel = playlist_selected();
        if (sel >= 0 && sel < (int)playlist.size()) play_index(sel);
        return 0;
      }
      switch (LOWORD(w)) {
        case 3010: {
          int sel = playlist_selected();
          if (sel >= 0 && sel < (int)playlist.size()) play_index(sel);
          break;
        }
        case 3011: {
          int sel = playlist_selected();
          if (sel >= 0 && sel < (int)playlist.size()) {
            playlist.erase(playlist.begin() + sel);
            if (playlist.empty()) playlistIndex = -1;
            else if (playlistIndex == sel) playlistIndex = std::min(sel, (int)playlist.size() - 1);
            else if (playlistIndex > sel) playlistIndex--;
            refresh_playlist_window();
          }
          break;
        }
        case 3012:
        case 3013: {
          int sel = playlist_selected();
          int to = LOWORD(w) == 3012 ? sel - 1 : sel + 1;
          if (sel >= 0 && to >= 0 && to < (int)playlist.size()) {
            std::swap(playlist[sel], playlist[to]);
            if (playlistIndex == sel) playlistIndex = to;
            else if (playlistIndex == to) playlistIndex = sel;
            refresh_playlist_window();
            SendMessageW(GetDlgItem(h, 3001), LB_SETCURSEL, to, 0);
          }
          break;
        }
        case 3014:
          playlist.clear();
          playlistIndex = -1;
          refresh_playlist_window();
          break;
        case 3015:
          DestroyWindow(h);
          break;
      }
      return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_CTLCOLORLISTBOX:
      SetTextColor((HDC)w, C_TEXT); SetBkColor((HDC)w, C_BG); return (LRESULT)brBg;
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      if (di->CtlType == ODT_LISTBOX) paint_playlist_item(di);
      else paint_dialog_button(di);
      return TRUE;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: hPlaylist = nullptr; return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_playlist() {
  if (hPlaylist) { ShowWindow(hPlaylist, SW_SHOWNORMAL); SetForegroundWindow(hPlaylist); return; }
  hPlaylist = ui::create(L"VykPlaylist", L"VYKRON Playlist", 540, 410, hwnd);
  if (!hPlaylist) return;
  refresh_playlist_window();
  ShowWindow(hPlaylist, SW_SHOW);
}
