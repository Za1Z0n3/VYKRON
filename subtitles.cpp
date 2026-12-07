#include "app.h"
static RECT lastSubVideoRect{};

// ================= subtitles =================
// External SRT/VTT/ASS/SSA files are parsed on the UI thread; embedded text subtitles are decoded
// through a second, private demuxer so the playback demuxer is never disturbed.
std::wstring trim_w(const std::wstring& s) {
  size_t a = 0, b = s.size();
  while (a < b && iswspace(s[a])) a++;
  while (b > a && iswspace(s[b - 1])) b--;
  return s.substr(a, b - a);
}

std::wstring replace_all(std::wstring s, const std::wstring& from, const std::wstring& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::wstring::npos) { s.replace(pos, from.size(), to); pos += to.size(); }
  return s;
}

static std::wstring strip_sub_markup(std::wstring t) {
  std::wstring out;
  bool brace = false, tag = false;
  for (size_t i = 0; i < t.size(); ++i) {
    wchar_t c = t[i];
    if (!brace && c == L'\\' && i + 1 < t.size()) {
      wchar_t n = t[i + 1];
      if (n == L'N' || n == L'n') { out.push_back(L'\n'); ++i; continue; }
      if (n == L'h') { out.push_back(L' '); ++i; continue; }
    }
    if (c == L'{') { brace = true; continue; }
    if (c == L'}' && brace) { brace = false; continue; }
    if (brace) continue;
    if (c == L'<') { tag = true; continue; }
    if (c == L'>' && tag) { tag = false; continue; }
    if (tag) continue;
    out.push_back(c);
  }
  out = replace_all(out, L"&amp;", L"&");
  out = replace_all(out, L"&lt;", L"<");
  out = replace_all(out, L"&gt;", L">");
  out = replace_all(out, L"&quot;", L"\"");
  out = replace_all(out, L"&#39;", L"'");
  out = replace_all(out, L"&nbsp;", L" ");
  out = replace_all(out, L"\r", L"");
  return trim_w(out);
}

static std::wstring from_utf16_bytes(const std::vector<uint8_t>& b, bool bigEndian) {
  std::wstring s(b.size() / 2, L'\0');
  for (size_t i = 0; i < s.size(); ++i) {
    uint16_t v = bigEndian ? (uint16_t)((b[i * 2] << 8) | b[i * 2 + 1])
                           : (uint16_t)((b[i * 2 + 1] << 8) | b[i * 2]);
    s[i] = (wchar_t)v;
  }
  return s;
}

static std::wstring codepage_to_wide(const std::vector<uint8_t>& b, UINT cp, DWORD flags = 0) {
  if (b.empty()) return {};
  int n = MultiByteToWideChar(cp, flags, (const char*)b.data(), (int)b.size(), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(n, L'\0');
  MultiByteToWideChar(cp, flags, (const char*)b.data(), (int)b.size(), w.data(), n);
  return w;
}

static std::wstring decode_subtitle_bytes(const std::vector<uint8_t>& b) {
  if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
    std::string s((const char*)b.data() + 3, b.size() - 3);
    return from_utf8(s);
  }
  if (b.size() >= 2 && b[0] == 0xFF && b[1] == 0xFE) return from_utf16_bytes(std::vector<uint8_t>(b.begin() + 2, b.end()), false);
  if (b.size() >= 2 && b[0] == 0xFE && b[1] == 0xFF) return from_utf16_bytes(std::vector<uint8_t>(b.begin() + 2, b.end()), true);
  switch (subEncoding) {
    case 1: return codepage_to_wide(b, CP_UTF8);
    case 2: return from_utf16_bytes(b, false);
    case 3: return from_utf16_bytes(b, true);
    case 4: return codepage_to_wide(b, 1251);
    case 5: return codepage_to_wide(b, 1252);
    default: break;
  }
  std::wstring u = codepage_to_wide(b, CP_UTF8, MB_ERR_INVALID_CHARS);
  if (!u.empty()) return u;
  return codepage_to_wide(b, CP_ACP);
}

static bool read_subtitle_file(const std::wstring& path, std::vector<uint8_t>& out) {
  std::ifstream f(std::filesystem::path(path), std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  std::streamoff n = f.tellg();
  if (n < 0 || n > (std::streamoff)(64u << 20)) return false;
  f.seekg(0, std::ios::beg);
  out.resize((size_t)n);
  if (n) f.read((char*)out.data(), n);
  return (bool)f || f.eof();
}

static bool parse_sub_time(const std::wstring& raw, double& out) {
  std::wstring s = trim_w(raw);
  size_t sp = s.find_first_of(L" \t");
  if (sp != std::wstring::npos) s.erase(sp);
  for (auto& c : s) if (c == L',') c = L'.';
  double parts[3] = {0, 0, 0};
  int n = 0;
  size_t pos = 0;
  while (n < 3) {
    size_t c = s.find(L':', pos);
    std::wstring p = s.substr(pos, c == std::wstring::npos ? std::wstring::npos : c - pos);
    p = trim_w(p);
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

static void parse_timed_subtitles(const std::wstring& text, double offset, std::vector<SubCue>& cues) {
  std::vector<std::wstring> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(L'\n', start);
    if (end == std::wstring::npos) end = text.size();
    lines.push_back(text.substr(start, end - start));
    if (end == text.size()) break;
    start = end + 1;
  }
  for (size_t i = 0; i < lines.size(); ++i) {
    std::wstring line = trim_w(lines[i]);
    size_t arrow = line.find(L"-->");
    if (arrow == std::wstring::npos) continue;
    double a = 0, b = 0;
    if (!parse_sub_time(line.substr(0, arrow), a) || !parse_sub_time(line.substr(arrow + 3), b)) continue;
    std::wstring body;
    for (++i; i < lines.size(); ++i) {
      if (trim_w(lines[i]).empty()) break;
      if (lines[i].find(L"-->") != std::wstring::npos) { --i; break; }
      if (!body.empty()) body += L"\n";
      body += lines[i];
    }
    body = strip_sub_markup(body);
    if (!body.empty() && b > a) cues.push_back({a + offset, b + offset, body});
  }
}

static std::wstring ass_rect_text(const std::string& ass) {
  std::wstring line = from_utf8(ass);
  size_t colon = line.find(L':');
  if (colon != std::wstring::npos) line = line.substr(colon + 1);
  // ReadOrder, Layer, Style, Name, MarginL, MarginR, MarginV, Effect, Text
  for (int i = 0; i < 8; ++i) {
    size_t comma = line.find(L',');
    if (comma == std::wstring::npos) return {};
    line = line.substr(comma + 1);
  }
  return strip_sub_markup(line);
}

static void parse_ass_subtitles(const std::wstring& text, double offset, std::vector<SubCue>& cues) {
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(L'\n', start);
    if (end == std::wstring::npos) end = text.size();
    std::wstring line = trim_w(text.substr(start, end - start));
    if (line.size() > 9 && _wcsnicmp(line.c_str(), L"Dialogue:", 9) == 0) {
      std::wstring rest = trim_w(line.substr(9));
      std::wstring fields[9];
      size_t pos = 0;
      bool ok = true;
      for (int i = 0; i < 9; ++i) {  // Layer, Start, End, Style, Name, Margins, Effect, then Text
        size_t comma = rest.find(L',', pos);
        if (comma == std::wstring::npos) { ok = false; break; }
        fields[i] = rest.substr(pos, comma - pos);
        pos = comma + 1;
      }
      if (ok) {
        double a, b;
        if (parse_sub_time(fields[1], a) && parse_sub_time(fields[2], b)) {
          std::wstring body = strip_sub_markup(rest.substr(pos));
          if (!body.empty() && b > a) cues.push_back({a + offset, b + offset, body});
        }
      }
    }
    if (end == text.size()) break;
    start = end + 1;
  }
}

static void parse_microdvd(const std::wstring& text, double offset, std::vector<SubCue>& cues) {
  constexpr double fps = 23.976;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(L'\n', start);
    if (end == std::wstring::npos) end = text.size();
    std::wstring line = trim_w(text.substr(start, end - start));
    if (line.size() > 4 && line[0] == L'{') {
      size_t close = line.find(L'}');
      if (close != std::wstring::npos && close + 1 < line.size() && line[close + 1] == L'{') {
        size_t close2 = line.find(L'}', close + 2);
        if (close2 != std::wstring::npos) {
          int f1 = _wtoi(line.substr(1, close - 1).c_str());
          int f2 = _wtoi(line.substr(close + 2, close2 - close - 2).c_str());
          std::wstring body = line.substr(close2 + 1);
          body = replace_all(body, L"|", L"\n");
          body = strip_sub_markup(body);
          if (!body.empty() && f2 > f1) cues.push_back({f1 / fps + offset, f2 / fps + offset, body});
        }
      }
    }
    if (end == text.size()) break;
    start = end + 1;
  }
}

static void parse_subtitle_text(const std::wstring& text, double offset, std::vector<SubCue>& cues) {
  if (text.find(L"Dialogue:") != std::wstring::npos || text.find(L"[Script Info]") != std::wstring::npos)
    parse_ass_subtitles(text, offset, cues);
  if (cues.empty()) parse_timed_subtitles(text, offset, cues);
  if (cues.empty()) parse_microdvd(text, offset, cues);
  std::sort(cues.begin(), cues.end(), [](const SubCue& a, const SubCue& b) { return a.start < b.start; });
}

static bool load_embedded_subtitles(const std::wstring& path, int streamIndex, std::vector<SubCue>& cues, std::wstring& error) {
  AVFormatContext* f = nullptr;
  std::string u8 = to_utf8(path);
  if (avformat_open_input(&f, u8.c_str(), nullptr, nullptr) < 0) { error = L"The media file could not be reopened for subtitle decoding."; return false; }
  if (avformat_find_stream_info(f, nullptr) < 0) { avformat_close_input(&f); error = L"The subtitle stream could not be read."; return false; }
  if (streamIndex < 0 || streamIndex >= (int)f->nb_streams ||
      f->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) {
    int best = av_find_best_stream(f, AVMEDIA_TYPE_SUBTITLE, -1, -1, nullptr, 0);
    if (best < 0) { avformat_close_input(&f); error = L"No subtitle stream was found."; return false; }
    streamIndex = best;
  }
  AVStream* st = f->streams[streamIndex];
  const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
  AVCodecContext* c = dec ? avcodec_alloc_context3(dec) : nullptr;
  if (c) c->pkt_timebase = st->time_base;  // subtitle PTS must be converted to AV_TIME_BASE
  if (!c || avcodec_parameters_to_context(c, st->codecpar) < 0 || avcodec_open2(c, dec, nullptr) < 0) {
    avcodec_free_context(&c); avformat_close_input(&f);
    error = L"This subtitle codec is not supported by the installed FFmpeg build.";
    return false;
  }
  AVPacket* pk = av_packet_alloc();
  AVSubtitle sub{};
  while (pk && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == streamIndex) {
      int got = 0;
      avcodec_decode_subtitle2(c, &sub, &got, pk);
      if (got) {
        std::wstring text;
        for (unsigned i = 0; i < sub.num_rects; ++i) {
          AVSubtitleRect* r = sub.rects[i];
          std::wstring part;
          if (r->text && r->text[0]) part = from_utf8(r->text);
          else if (r->ass && r->ass[0]) part = ass_rect_text(r->ass);
          part = strip_sub_markup(part);
          if (!part.empty()) {
            if (!text.empty()) text += L"\n";
            text += part;
          }
        }
        if (!text.empty() && sub.pts != AV_NOPTS_VALUE) {
          double a = sub.pts / (double)AV_TIME_BASE + sub.start_display_time / 1000.0;
          double b = sub.pts / (double)AV_TIME_BASE + sub.end_display_time / 1000.0;
          if (b > a) cues.push_back({a, b, text});
        }
        avsubtitle_free(&sub);
      }
    }
    av_packet_unref(pk);
  }
  av_packet_free(&pk);
  avcodec_free_context(&c);
  avformat_close_input(&f);
  std::sort(cues.begin(), cues.end(), [](const SubCue& a, const SubCue& b) { return a.start < b.start; });
  if (cues.empty()) {
    error = L"No text subtitle cues were found (bitmap subtitle tracks cannot be drawn as text).";
    return false;
  }
  return true;
}

void load_subtitles(int streamIndex, const std::wstring& external, bool notify) {
  std::vector<SubCue> cues;
  std::wstring error;
  bool ok = false;
  if (!external.empty()) {
    std::vector<uint8_t> bytes;
    if (!read_subtitle_file(external, bytes)) error = L"The subtitle file could not be read.";
    else {
      std::wstring text = decode_subtitle_bytes(bytes);
      parse_subtitle_text(text, tstart, cues);
      ok = !cues.empty();
      if (!ok) error = L"No subtitle cues were found in this file.";
    }
  } else if (streamIndex >= 0 && !curPath.empty()) {
    ok = load_embedded_subtitles(curPath, streamIndex, cues, error);
  } else {
    error = L"No subtitle stream is selected.";
  }
  if (!ok) {
    if (notify) show_info(L"Subtitles", error);
    else { subCues.clear(); subsEnabled = false; hide_subtitle_overlay(); }
    return;
  }
  subCues = std::move(cues);
  subsEnabled = true;
  vyk::set("sub.enabled", "1");
  if (!external.empty()) { subExternalPath = external; subStream = -1; }
  else { subExternalPath.clear(); subStream = streamIndex; }
  lastSubText.clear();
  lastSubStyleKey = 0;
  subtitle_tick();
}

void hide_subtitle_overlay() {
  if (hSubOverlay && IsWindowVisible(hSubOverlay)) ShowWindow(hSubOverlay, SW_HIDE);
  lastSubText.clear();
  lastSubVideoRect = {};
  lastSubStyleKey = 0;
}

static double subtitle_size_multiplier() {
  switch (subSizeMode) {
    case 0: return 0.75;
    case 2: return 1.4;
    case 3: return std::clamp(subSizeCustom, 0.3, 4.0);
    default: return 1.0;
  }
}

void subtitle_tick() {
  if (!hSubOverlay || !gdiToken || !subsEnabled || !fmt || vi < 0 || subCues.empty()) {
    if (hSubOverlay && IsWindowVisible(hSubOverlay)) ShowWindow(hSubOverlay, SW_HIDE);
    lastSubText.clear();
    return;
  }
  if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
    if (IsWindowVisible(hSubOverlay)) ShowWindow(hSubOverlay, SW_HIDE);
    return;
  }
  double t = curT + subDelay;
  const SubCue* cue = nullptr;
  for (const auto& c : subCues) {
    if (t >= c.start && t < c.end) { cue = &c; break; }
    if (c.start > t) break;
  }
  if (!cue || cue->text.empty()) {
    if (IsWindowVisible(hSubOverlay)) ShowWindow(hSubOverlay, SW_HIDE);
    lastSubText.clear();
    return;
  }
  RECT cr; GetClientRect(hvideo, &cr);
  int W = cr.right, H = cr.bottom;
  if (W < 4 || H < 4) { hide_subtitle_overlay(); return; }
  RECT wr; GetWindowRect(hvideo, &wr);
  ViewGeometry g = view_geometry(dar, W / std::max(1, H));
  double dw = std::max(0.05, g.displayDar);
  double s = std::min(W / dw, (double)H);
  double iw = dw * s * g.targetScale, ih = s * g.targetScale;
  int ix = wr.left + (int)std::lround((W - iw) * 0.5);
  int iy = wr.top + (int)std::lround((H - ih) * 0.5);
  int iw2 = std::max(1, (int)std::lround(iw)), ih2 = std::max(1, (int)std::lround(ih));
  RECT vr{ix, iy, ix + iw2, iy + ih2};
  bool sameRect = EqualRect(&vr, &lastSubVideoRect) != FALSE;
  if (cue->text == lastSubText && subStyleVersion == (int)lastSubStyleKey && sameRect && IsWindowVisible(hSubOverlay)) return;

  double fontPx = std::clamp(ih2 * 0.04 * subtitle_size_multiplier(), 8.0, 220.0);
  int maxTextW = std::max(80, std::min(iw2 - (int)(32 * uiScale), W - (int)(32 * uiScale)));
  HDC screen = GetDC(nullptr);
  if (!screen) return;
  Gdiplus::Graphics measure(screen);
  Gdiplus::FontFamily family(subFontFace.c_str());
  Gdiplus::FontFamily fallback(L"Segoe UI");
  const Gdiplus::FontFamily* fam = family.IsAvailable() ? &family : &fallback;
  Gdiplus::StringFormat fmt;
  fmt.SetAlignment(Gdiplus::StringAlignmentNear);
  fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
  fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoClip);
  fmt.SetTrimming(Gdiplus::StringTrimmingNone);
  Gdiplus::RectF layoutRect(0, 0, (Gdiplus::REAL)maxTextW, 10000);
  Gdiplus::RectF bounds;
  Gdiplus::Font measureFont(fam, (Gdiplus::REAL)fontPx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  measure.MeasureString(cue->text.c_str(), (INT)cue->text.size(), &measureFont, layoutRect, &fmt, &bounds);
  int textW = std::max(1, (int)std::ceil(bounds.Width) + 2);
  int textH = std::max(1, (int)std::ceil(bounds.Height) + 2);
  int pad = std::max(2, (int)std::lround(7 * uiScale));
  int ow = std::min(W, textW + pad * 2);
  int oh = textH + pad * 2;
  if (ow < 4 || oh < 4 || oh > H) { ReleaseDC(nullptr, screen); hide_subtitle_overlay(); return; }
  int margin = (int)std::lround(ih2 * 0.06);
  int oy;
  if (subPosMode == 1) oy = iy + margin;
  else if (subPosMode == 2) oy = iy + ih2 - (int)std::lround(ih2 * std::clamp(subPosCustom, 0.0, 95.0) / 100.0) - oh;
  else oy = iy + ih2 - margin - oh;
  oy = std::clamp(oy, iy, std::max(iy, iy + ih2 - oh));
  int ox = ix + (iw2 - ow) / 2;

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
    if (subBackground) {
      Gdiplus::SolidBrush bg(Gdiplus::Color((BYTE)(145 * subOpacity / 100), 0, 0, 0));
      g.FillRectangle(&bg, 0, 0, ow, oh);
    }
    Gdiplus::GraphicsPath path;
    Gdiplus::RectF textRect((Gdiplus::REAL)pad, (Gdiplus::REAL)pad, (Gdiplus::REAL)textW, (Gdiplus::REAL)textH);
    path.AddString(cue->text.c_str(), (INT)cue->text.size(), fam, Gdiplus::FontStyleRegular,
                   (Gdiplus::REAL)fontPx, textRect, &fmt);
    if (subOutline) {
      Gdiplus::Pen pen(Gdiplus::Color(235, 0, 0, 0), (Gdiplus::REAL)std::max(1.0, 2.0 * uiScale));
      pen.SetLineJoin(Gdiplus::LineJoinRound);
      g.DrawPath(&pen, &path);
    }
    if (subShadow) {
      Gdiplus::GraphicsState st = g.Save();
      g.TranslateTransform((Gdiplus::REAL)(2 * uiScale), (Gdiplus::REAL)(2 * uiScale));
      Gdiplus::SolidBrush sh(Gdiplus::Color(170, 0, 0, 0));
      g.FillPath(&sh, &path);
      g.Restore(st);
    }
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(subColor), GetGValue(subColor), GetBValue(subColor)));
    g.FillPath(&brush, &path);
  }
  POINT dst{ox, oy}, src{0, 0};
  SIZE size{ow, oh};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  UpdateLayeredWindow(hSubOverlay, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
  ShowWindow(hSubOverlay, SW_SHOWNOACTIVATE);
  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  lastSubText = cue->text;
  lastSubStyleKey = (UINT)subStyleVersion;
  lastSubVideoRect = vr;
}
