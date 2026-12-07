#include "app.h"
// ================= photo editor =================
// A still image gets a modeless editor. Geometry (rotate/flip/crop) is applied to a BGRA copy of the
// decoded picture; brightness/contrast/saturation stay non-destructive and are baked only on save.
// The preview is a downscaled cache, so dragging a slider never touches the full-resolution image.

enum { PH_ROT_L, PH_ROT_R, PH_FLIP_H, PH_FLIP_V, PH_CROP, PH_UNDO, PH_RESET, PH_ACTION_COUNT };
enum { PH_ASPECTS = 6, PH_SLIDERS = 3 };
static const wchar_t* kPhotoAspectNames[PH_ASPECTS] = {L"Free", L"1:1", L"4:3", L"3:2", L"16:9", L"9:16"};
static const double kPhotoAspectVals[PH_ASPECTS] = {0, 1.0, 4.0 / 3, 3.0 / 2, 16.0 / 9, 9.0 / 16};
static DIB photoCanvas, photoPreviewDib;
static std::vector<uint8_t> photoPreview;  // downscaled copy of photo.px
static int photoPreviewW, photoPreviewH;
static bool photoGeoDirty = true, photoColorDirty = true;

struct PhotoLayout {
  RECT preview, panel;
  RECT action[PH_ACTION_COUNT];
  RECT chips[PH_ASPECTS];
  RECT label[PH_SLIDERS], track[PH_SLIDERS], value[PH_SLIDERS];
  RECT save, close, hint;
  int panelTop;
};

static PhotoLayout photo_layout(int W, int H) {
  PhotoLayout L{};
  L.panelTop = std::max(px(120), H - px(240));
  L.preview = {0, 0, W, L.panelTop};
  L.panel = {0, L.panelTop, W, H};
  static const int widths[PH_ACTION_COUNT] = {104, 112, 66, 66, 62, 62, 62};
  int x = px(16), y = L.panelTop + px(12), h = px(30);
  for (int i = 0; i < PH_ACTION_COUNT; ++i) {
    L.action[i] = {x, y, x + px(widths[i]), y + h};
    x += px(widths[i]) + px(6);
  }
  x = px(16); y = L.panelTop + px(52);
  for (int i = 0; i < PH_ASPECTS; ++i) {
    L.chips[i] = {x, y, x + px(56), y + px(26)};
    x += px(56) + px(6);
  }
  for (int i = 0; i < PH_SLIDERS; ++i) {
    int ry = L.panelTop + px(90) + i * px(30);
    L.label[i] = {px(16), ry, px(104), ry + px(22)};
    L.track[i] = {px(112), ry, W - px(84), ry + px(22)};
    L.value[i] = {W - px(72), ry, W - px(16), ry + px(22)};
  }
  int by = H - px(16) - px(34);
  L.save = {W - px(16) - px(128), by, W - px(16), by + px(34)};
  L.close = {L.save.left - px(8) - px(96), by, L.save.left - px(8), by + px(34)};
  L.hint = {px(16), by, L.close.left - px(16), by + px(34)};
  return L;
}

static RECT photo_image_rect(const PhotoLayout& L) {
  int pw = std::max(1, (int)(L.preview.right - L.preview.left) - px(36));
  int ph = std::max(1, (int)(L.preview.bottom - L.preview.top) - px(36));
  double s = std::min(pw / (double)std::max(1, photo.w), ph / (double)std::max(1, photo.h));
  int w = std::max(1, (int)std::lround(photo.w * s)), h = std::max(1, (int)std::lround(photo.h * s));
  int x = (L.preview.right - L.preview.left - w) / 2;
  int y = L.preview.top + (L.preview.bottom - L.preview.top - h) / 2;
  return {x, y, x + w, y + h};
}

static bool photo_load_image(const std::wstring& path, int& w, int& h, std::vector<uint8_t>& px) {
  AVFormatContext* f = nullptr;
  std::string u8 = to_utf8(path);
  if (avformat_open_input(&f, u8.c_str(), nullptr, nullptr) < 0) return false;
  bool ok = avformat_find_stream_info(f, nullptr) >= 0;
  int vi = ok ? av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
  AVCodecContext* c = nullptr;
  if (vi < 0) ok = false;
  if (ok) {
    AVStream* st = f->streams[vi];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec || !(c = avcodec_alloc_context3(codec)) ||
        avcodec_parameters_to_context(c, st->codecpar) < 0 || avcodec_open2(c, codec, nullptr) < 0)
      ok = false;
  }
  AVFrame* fr = av_frame_alloc();
  AVPacket* pk = av_packet_alloc();
  bool got = false;
  while (ok && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == vi && avcodec_send_packet(c, pk) >= 0 && avcodec_receive_frame(c, fr) >= 0) got = true;
    av_packet_unref(pk);
    if (got) break;
  }
  ok = ok && got && fr->width > 0 && fr->height > 0 && (size_t)fr->width * fr->height <= (size_t)100000000;
  if (ok) {
    w = fr->width; h = fr->height;
    px.assign((size_t)w * h * 4, 0);
    SwsContext* s = sws_getContext(w, h, (AVPixelFormat)fr->format, w, h, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                   nullptr, nullptr, nullptr);
    if (!s) {
      ok = false;
    } else {
      hd709(s, fr);
      uint8_t* dst[4] = {px.data(), nullptr, nullptr, nullptr};
      int dls[4] = {w * 4, 0, 0, 0};
      sws_scale(s, fr->data, fr->linesize, 0, h, dst, dls);
      sws_freeContext(s);
      const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)fr->format);
      if (!d || !(d->flags & AV_PIX_FMT_FLAG_ALPHA))
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    }
  }
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&c);
  avformat_close_input(&f);
  return ok;
}

static void photo_build_preview() {
  int side = px(1400);
  double s = std::min(1.0, side / (double)std::max(photo.w, photo.h));
  photoPreviewW = std::max(1, (int)std::lround(photo.w * s));
  photoPreviewH = std::max(1, (int)std::lround(photo.h * s));
  photoPreview.assign((size_t)photoPreviewW * photoPreviewH * 4, 0);
  if (photoPreviewW == photo.w && photoPreviewH == photo.h) {
    memcpy(photoPreview.data(), photo.px.data(), photoPreview.size());
  } else {
    SwsContext* sctx = sws_getContext(photo.w, photo.h, AV_PIX_FMT_BGRA, photoPreviewW, photoPreviewH,
                                      AV_PIX_FMT_BGRA, SWS_AREA, nullptr, nullptr, nullptr);
    if (sctx) {
      const uint8_t* src[1] = {photo.px.data()};
      int sls[1] = {photo.w * 4};
      uint8_t* dst[1] = {photoPreview.data()};
      int dls[1] = {photoPreviewW * 4};
      sws_scale(sctx, src, sls, 0, photo.h, dst, dls);
      sws_freeContext(sctx);
    }
  }
  photoGeoDirty = false;
}

// Brightness/contrast are one LUT; saturation is the usual luma-preserving mix. BGRA in, BGRA out.
static void photo_adjust(uint8_t* dst, const uint8_t* src, int w, int h) {
  uint8_t lut[256];
  float k = 1.f + photo.contrast;
  for (int i = 0; i < 256; ++i)
    lut[i] = (uint8_t)std::clamp((int)std::lround((i - 128) * k + 128 + photo.bright * 128.f), 0, 255);
  float sat = 1.f + photo.sat;
  auto c8 = [](float v) { return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5f)); };
  size_t n = (size_t)w * h;
  for (size_t i = 0; i < n; ++i) {
    uint8_t b = lut[src[i * 4]], g = lut[src[i * 4 + 1]], r = lut[src[i * 4 + 2]];
    float y = 0.114f * b + 0.587f * g + 0.299f * r;
    dst[i * 4] = c8(y + (b - y) * sat);
    dst[i * 4 + 1] = c8(y + (g - y) * sat);
    dst[i * 4 + 2] = c8(y + (r - y) * sat);
    dst[i * 4 + 3] = src[i * 4 + 3];
  }
}

static void photo_push_undo() {
  size_t total = photo.px.size();
  for (auto& u : photo.undo) total += u.px.size();
  while (!photo.undo.empty() && (total > (400u << 20) || photo.undo.size() >= 12)) {
    total -= photo.undo.front().px.size();
    photo.undo.erase(photo.undo.begin());
  }
  photo.undo.push_back({photo.px, photo.w, photo.h});
}

static void photo_undo() {
  if (photo.undo.empty()) return;
  photo.w = photo.undo.back().w;
  photo.h = photo.undo.back().h;
  photo.px.swap(photo.undo.back().px);
  photo.undo.pop_back();
  photoGeoDirty = true;
}

static void photo_rotate(bool clockwise) {
  photo_push_undo();
  int w = photo.w, h = photo.h, dw = h, dh = w;
  std::vector<uint8_t> out((size_t)dw * dh * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int dx = clockwise ? h - 1 - y : y;
      int dy = clockwise ? x : w - 1 - x;
      memcpy(&out[((size_t)dy * dw + dx) * 4], &photo.px[((size_t)y * w + x) * 4], 4);
    }
  photo.px.swap(out);
  photo.w = dw; photo.h = dh;
  photoGeoDirty = true;
}

static void photo_flip(bool horizontal) {
  photo_push_undo();
  int w = photo.w, h = photo.h;
  std::vector<uint8_t> out((size_t)w * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int sx = horizontal ? w - 1 - x : x;
      int sy = horizontal ? y : h - 1 - y;
      memcpy(&out[((size_t)y * w + x) * 4], &photo.px[((size_t)sy * w + sx) * 4], 4);
    }
  photo.px.swap(out);
  photoGeoDirty = true;
}

static RECT photo_rect_aspect(POINT a, POINT p) {
  int sx = p.x >= a.x ? 1 : -1, sy = p.y >= a.y ? 1 : -1;
  int dx = std::abs(p.x - a.x), dy = std::abs(p.y - a.y);
  double asp = kPhotoAspectVals[photo.aspect];
  if (asp > 0) {
    if (dx < 1 || dy < 1) {
      if (dx >= dy) dy = std::max(1, (int)std::lround(dx / asp));
      else dx = std::max(1, (int)std::lround(dy * asp));
    } else if (dx / (double)dy > asp) {
      dy = std::max(1, (int)std::lround(dx / asp));
    } else {
      dx = std::max(1, (int)std::lround(dy * asp));
    }
  }
  int x2 = std::clamp((int)a.x + sx * dx, 0, photo.w);
  int y2 = std::clamp((int)a.y + sy * dy, 0, photo.h);
  RECT r{std::min((int)a.x, x2), std::min((int)a.y, y2), std::max((int)a.x, x2), std::max((int)a.y, y2)};
  if (r.right - r.left < 2) r.right = std::min(photo.w, (int)r.left + 2);
  if (r.bottom - r.top < 2) r.bottom = std::min(photo.h, (int)r.top + 2);
  return r;
}

static void photo_apply_crop() {
  RECT c{std::clamp((int)photo.crop.left, 0, photo.w), std::clamp((int)photo.crop.top, 0, photo.h),
         std::clamp((int)photo.crop.right, 0, photo.w), std::clamp((int)photo.crop.bottom, 0, photo.h)};
  if (c.right - c.left < 2 || c.bottom - c.top < 2) { photo.cropMode = false; return; }
  photo_push_undo();
  int nw = c.right - c.left, nh = c.bottom - c.top;
  std::vector<uint8_t> out((size_t)nw * nh * 4);
  for (int y = 0; y < nh; ++y)
    memcpy(&out[(size_t)y * nw * 4], &photo.px[((size_t)(c.top + y) * photo.w + c.left) * 4], (size_t)nw * 4);
  photo.px.swap(out);
  photo.w = nw; photo.h = nh;
  photo.cropMode = false;
  photo.crop = {};
  photoGeoDirty = true;
}

static void photo_set_aspect(int i) {
  photo.aspect = std::clamp(i, 0, PH_ASPECTS - 1);
  double a = kPhotoAspectVals[photo.aspect];
  if (a <= 0) {
    if (rect_empty(photo.crop)) photo.crop = {0, 0, photo.w, photo.h};
    return;
  }
  int cw = photo.w, ch = (int)std::lround(photo.w / a);
  if (ch > photo.h) { ch = photo.h; cw = (int)std::lround(photo.h * a); }
  int x = (photo.w - cw) / 2, y = (photo.h - ch) / 2;
  photo.crop = {x, y, x + cw, y + ch};
}

static void photo_reload() {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  if (!photo_load_image(photo.path, w, h, px)) return;
  photo_push_undo();
  photo.px.swap(px);
  photo.w = w; photo.h = h;
  photo.bright = photo.contrast = photo.sat = 0;
  photo.aspect = 0;
  photo.cropMode = false;
  photo.crop = {};
  photoGeoDirty = photoColorDirty = true;
}

static void photo_save_as() {
  if (photo.cropMode && !rect_empty(photo.crop)) photo_apply_crop();
  if (photo.w <= 0 || photo.h <= 0) return;
  std::vector<uint8_t> full((size_t)photo.w * photo.h * 4);
  photo_adjust(full.data(), photo.px.data(), photo.w, photo.h);
  AVFrame* f = av_frame_alloc();
  f->format = AV_PIX_FMT_BGRA; f->width = photo.w; f->height = photo.h;
  f->data[0] = full.data(); f->linesize[0] = photo.w * 4;
  std::wstring safe = std::filesystem::path(photo.path).stem().wstring();
  if (safe.empty()) safe = L"photo";
  for (auto& ch : safe) if (wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
  std::wstring path = screenshots_dir() + L"\\" + safe + L"_edit.png";
  wchar_t file[32768];
  wcsncpy_s(file, path.c_str(), _TRUNCATE);
  OPENFILENAMEW o{sizeof o};
  o.hwndOwner = hPhoto;
  o.lpstrFile = file; o.nMaxFile = 32768;
  o.lpstrFilter = L"PNG image\0*.png\0JPEG image\0*.jpg\0Bitmap image\0*.bmp\0All files\0*.*\0";
  o.nFilterIndex = 1;
  o.lpstrDefExt = L"png";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
  bool ok = false, picked = false;
  if (GetSaveFileNameW(&o)) {
    picked = true;
    path = file;
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    for (auto& ch : ext) ch = (wchar_t)std::towlower(ch);
    AVCodecID codec = ext == L".jpg" || ext == L".jpeg" ? AV_CODEC_ID_MJPEG
                      : ext == L".bmp" ? AV_CODEC_ID_BMP
                                       : AV_CODEC_ID_PNG;
    AVPixelFormat pix = codec == AV_CODEC_ID_MJPEG ? AV_PIX_FMT_YUVJ420P
                        : codec == AV_CODEC_ID_BMP ? AV_PIX_FMT_BGR24
                                                   : AV_PIX_FMT_RGBA;
    ok = encode_image_file(f, photo.w, photo.h, pix, codec, path);
  }
  av_frame_free(&f);
  if (!picked) return;
  if (ok) show_info(L"Photo Editor", L"Saved:\n" + path, hPhoto);
  else show_info(L"Photo Editor", L"Could not save the image.", hPhoto);
}

static int photo_hit(const PhotoLayout& L, POINT p) {
  for (int i = 0; i < PH_ACTION_COUNT; ++i)
    if (PtInRect(&L.action[i], p)) return i;
  for (int i = 0; i < PH_ASPECTS; ++i)
    if (PtInRect(&L.chips[i], p)) return 100 + i;
  for (int i = 0; i < PH_SLIDERS; ++i)
    if (PtInRect(&L.track[i], p)) return 200 + i;
  if (PtInRect(&L.save, p)) return 300;
  if (PtInRect(&L.close, p)) return 301;
  if (PtInRect(&L.preview, p)) return 400;
  return -1;
}

static POINT photo_to_image(const RECT& img, POINT p) {
  double sx = photo.w / (double)std::max(1, (int)(img.right - img.left));
  double sy = photo.h / (double)std::max(1, (int)(img.bottom - img.top));
  return {std::clamp((int)std::lround((p.x - img.left) * sx), 0, photo.w),
          std::clamp((int)std::lround((p.y - img.top) * sy), 0, photo.h)};
}

static RECT photo_crop_screen(const RECT& img, const RECT& crop) {
  double sx = (img.right - img.left) / (double)std::max(1, photo.w);
  double sy = (img.bottom - img.top) / (double)std::max(1, photo.h);
  return {img.left + (int)std::lround(crop.left * sx), img.top + (int)std::lround(crop.top * sy),
          img.left + (int)std::lround(crop.right * sx), img.top + (int)std::lround(crop.bottom * sy)};
}

void photo_pill(Gdiplus::Graphics& g, const RECT& r, const std::wstring& s, bool on, int state) {
  const ChromeFonts& f = chrome_fonts();
  Gdiplus::Color fill = on ? gp(C_ACCENT) : gp(C_TRACK);
  Gdiplus::Color text = on ? gp(RGB(0xFF, 0xFF, 0xFF)) : gp(C_TEXT);
  if (state == 1) fill = on ? gp(blend_color(C_ACCENT, C_TEXT, 0.12)) : gp(C_BUFFER);
  if (state == 2) fill = on ? gp(blend_color(C_ACCENT, C_NAVY, 0.35)) : gp(blend_color(C_TRACK, C_TEXT, 0.14));
  fill_round(g, rectf(r), px(7), fill);
  if (!on) stroke_round(g, Gdiplus::RectF(r.left + .5f, r.top + .5f, r.right - r.left - 1.f,
                                         r.bottom - r.top - 1.f), px(7), gp(C_BORDER), 1);
  draw_text(g, s, f.sm, rectf(r), text, Gdiplus::StringAlignmentCenter);
}

static void photo_slider(Gdiplus::Graphics& g, const RECT& r, float v, bool hot) {
  float cy = (r.top + r.bottom) * 0.5f;
  float th = px(hot ? 5 : 4);
  Gdiplus::RectF track((Gdiplus::REAL)r.left, cy - th / 2, (Gdiplus::REAL)(r.right - r.left), th);
  fill_round(g, track, th / 2, gp(C_TRACK));
  float t = std::clamp((v + 1.f) * 0.5f, 0.f, 1.f);
  if (t > 0.001f) {
    Gdiplus::RectF pr(track.X, track.Y, track.Width * t, track.Height);
    Gdiplus::LinearGradientBrush lg(pr, gp(C_GRAD), gp(C_CYAN),
                                    Gdiplus::LinearGradientModeHorizontal);
    Gdiplus::GraphicsPath path;
    round_path(path, pr, th / 2);
    g.FillPath(&lg, &path);
  }
  float tx = track.X + track.Width * t, ts = px(12);
  Gdiplus::SolidBrush glow(Gdiplus::Color(70, GetRValue(C_CYAN), GetGValue(C_CYAN), GetBValue(C_CYAN)));
  g.FillEllipse(&glow, tx - ts / 2 - px(3), cy - ts / 2 - px(3), ts + px(6), ts + px(6));
  Gdiplus::SolidBrush knob(gp(RGB(255, 255, 255)));
  g.FillEllipse(&knob, tx - ts / 2, cy - ts / 2, ts, ts);
}

static void photo_paint(HWND h) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(h, &ps);
  RECT rc;
  GetClientRect(h, &rc);
  int W = rc.right, H = rc.bottom;
  if (W <= 0 || H <= 0 || !dib_ready(photoCanvas, dc, W, H)) { EndPaint(h, &ps); return; }
  PhotoLayout L = photo_layout(W, H);
  if (photoGeoDirty) { photo_build_preview(); photoColorDirty = true; }
  if (photoColorDirty && dib_ready(photoPreviewDib, dc, photoPreviewW, photoPreviewH)) {
    photo_adjust((uint8_t*)photoPreviewDib.bits, photoPreview.data(), photoPreviewW, photoPreviewH);
    photoColorDirty = false;
  }
  const ChromeFonts& f = chrome_fonts();
  RECT img = photo_image_rect(L);
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)photoCanvas.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(gp(C_BG));
    Gdiplus::RectF panel(0, (Gdiplus::REAL)L.panelTop, (Gdiplus::REAL)W, (Gdiplus::REAL)(H - L.panelTop));
    Gdiplus::LinearGradientBrush lg(panel, gp(C_PANEL), gp(C_BG), Gdiplus::LinearGradientModeVertical);
    g.FillRectangle(&lg, panel);
    Gdiplus::Pen sep(gp(C_BORDER, 170), 1);
    g.DrawLine(&sep, 0.f, (float)L.panelTop + .5f, (float)W, (float)L.panelTop + .5f);

    static const wchar_t* actions[PH_ACTION_COUNT] = {L"Rotate left", L"Rotate right", L"Flip H", L"Flip V",
                                                     L"Crop", L"Undo", L"Reset"};
    for (int i = 0; i < PH_ACTION_COUNT; ++i) {
      bool on = i == PH_CROP && photo.cropMode;
      int st = photo.active == i ? 2 : photo.hot == i ? 1 : 0;
      photo_pill(g, L.action[i], actions[i], on, st);
    }
    for (int i = 0; i < PH_ASPECTS; ++i) {
      int st = photo.active == 100 + i ? 2 : photo.hot == 100 + i ? 1 : 0;
      photo_pill(g, L.chips[i], kPhotoAspectNames[i], photo.aspect == i, st);
    }
    static const wchar_t* labels[PH_SLIDERS] = {L"Brightness", L"Contrast", L"Saturation"};
    float vals[PH_SLIDERS] = {photo.bright, photo.contrast, photo.sat};
    for (int i = 0; i < PH_SLIDERS; ++i) {
      draw_text(g, labels[i], f.text, rectf(L.label[i]), gp(C_MUTED), Gdiplus::StringAlignmentNear);
      photo_slider(g, L.track[i], vals[i], photo.hot == 200 + i || (photo.sliderDrag && photo.slider == i));
      wchar_t b[16];
      swprintf(b, 16, L"%+d", (int)std::lround(vals[i] * 100));
      draw_text(g, b, f.monoText, rectf(L.value[i]), gp(C_TEXT), Gdiplus::StringAlignmentFar);
    }
    photo_pill(g, L.save, L"Save As...", true, photo.active == 300 ? 2 : photo.hot == 300 ? 1 : 0);
    photo_pill(g, L.close, L"Close", false, photo.active == 301 ? 2 : photo.hot == 301 ? 1 : 0);
    std::wstring hint;
    if (photo.cropMode) {
      int cw = std::max(0, (int)(photo.crop.right - photo.crop.left));
      int ch = std::max(0, (int)(photo.crop.bottom - photo.crop.top));
      hint = std::to_wstring(cw) + L" x " + std::to_wstring(ch) + L"   drag to adjust - Enter applies - Esc cancels";
    } else {
      hint = std::to_wstring(photo.w) + L" x " + std::to_wstring(photo.h) + L"   Ctrl+Z undo - Ctrl+S save";
    }
    draw_text(g, hint, f.monoSmall, rectf(L.hint), gp(C_MUTED), Gdiplus::StringAlignmentNear);
  }
  if (photoPreviewDib.bmp && !rect_empty(img)) {
    SetStretchBltMode(photoCanvas.dc, HALFTONE);
    SetBrushOrgEx(photoCanvas.dc, 0, 0, nullptr);
    StretchBlt(photoCanvas.dc, img.left, img.top, img.right - img.left, img.bottom - img.top,
               photoPreviewDib.dc, 0, 0, photoPreviewW, photoPreviewH, SRCCOPY);
  }
  {
    Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)photoCanvas.bits);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen border(gp(C_BORDER), 1);
    g.DrawRectangle(&border, img.left, img.top, img.right - img.left - 1, img.bottom - img.top - 1);
    if (photo.cropMode && !rect_empty(photo.crop)) {
      RECT cr = photo_crop_screen(img, photo.crop);
      cr.left = std::clamp((int)cr.left, (int)img.left, (int)img.right);
      cr.right = std::clamp((int)cr.right, (int)img.left, (int)img.right);
      cr.top = std::clamp((int)cr.top, (int)img.top, (int)img.bottom);
      cr.bottom = std::clamp((int)cr.bottom, (int)img.top, (int)img.bottom);
      Gdiplus::SolidBrush dim(Gdiplus::Color(150, 0, 0, 0));
      if (cr.top > img.top) g.FillRectangle(&dim, img.left, img.top, img.right - img.left, cr.top - img.top);
      if (cr.bottom < img.bottom) g.FillRectangle(&dim, img.left, cr.bottom, img.right - img.left, img.bottom - cr.bottom);
      if (cr.left > img.left) g.FillRectangle(&dim, img.left, cr.top, cr.left - img.left, cr.bottom - cr.top);
      if (cr.right < img.right) g.FillRectangle(&dim, cr.right, cr.top, img.right - cr.right, cr.bottom - cr.top);
      Gdiplus::Pen third(Gdiplus::Color(70, 255, 255, 255), 1);
      float tw = (float)(cr.right - cr.left), th = (float)(cr.bottom - cr.top);
      g.DrawLine(&third, cr.left + tw / 3, (float)cr.top, cr.left + tw / 3, (float)cr.bottom);
      g.DrawLine(&third, cr.left + tw * 2 / 3, (float)cr.top, cr.left + tw * 2 / 3, (float)cr.bottom);
      g.DrawLine(&third, (float)cr.left, cr.top + th / 3, (float)cr.right, cr.top + th / 3);
      g.DrawLine(&third, (float)cr.left, cr.top + th * 2 / 3, (float)cr.right, cr.top + th * 2 / 3);
      Gdiplus::Pen edge(gp(C_GRAD), std::max(1.f, (float)px(1.5f)));
      g.DrawRectangle(&edge, cr.left, cr.top, cr.right - cr.left, cr.bottom - cr.top);
      Gdiplus::SolidBrush knob(gp(RGB(255, 255, 255)));
      float s = (float)px(7);
      float xs[3] = {(float)cr.left, (cr.left + cr.right) / 2.f, (float)cr.right};
      float ys[3] = {(float)cr.top, (cr.top + cr.bottom) / 2.f, (float)cr.bottom};
      for (int iy = 0; iy < 3; iy += 2)
        for (int ix = 0; ix < 3; ix += 2)
          g.FillRectangle(&knob, xs[ix] - s / 2, ys[iy] - s / 2, s, s);
    }
  }
  BitBlt(dc, 0, 0, W, H, photoCanvas.dc, 0, 0, SRCCOPY);
  EndPaint(h, &ps);
}

static void photo_set_slider(int i, int x, const PhotoLayout& L) {
  const RECT& tr = L.track[i];
  float t = std::clamp((x - tr.left) / (float)std::max(1, (int)(tr.right - tr.left)), 0.f, 1.f);
  float v = t * 2 - 1;
  if (i == 0) photo.bright = v;
  else if (i == 1) photo.contrast = v;
  else photo.sat = v;
  photoColorDirty = true;
}

static void photo_drag_to(const PhotoLayout& L, POINT p) {
  RECT img = photo_image_rect(L);
  POINT ip = photo_to_image(img, p);
  if (photo.dragMode == 2) {
    int dx = ip.x - photo.dragPt.x, dy = ip.y - photo.dragPt.y;
    dx = std::clamp(dx, -(int)photo.dragCrop.left, photo.w - (int)photo.dragCrop.right);
    dy = std::clamp(dy, -(int)photo.dragCrop.top, photo.h - (int)photo.dragCrop.bottom);
    photo.crop = {photo.dragCrop.left + dx, photo.dragCrop.top + dy,
                  photo.dragCrop.right + dx, photo.dragCrop.bottom + dy};
  } else {
    photo.crop = photo_rect_aspect(photo.dragPt, ip);
  }
}

static void photo_start_crop_drag(const PhotoLayout& L, POINT p) {
  RECT img = photo_image_rect(L);
  POINT ip = photo_to_image(img, p);
  double sx = photo.w / (double)std::max(1, (int)(img.right - img.left));
  int tol = std::max(3, (int)std::lround(px(9) * sx));
  RECT c = photo.crop;
  auto closeTo = [&](int x, int y) { return std::abs(ip.x - x) <= tol && std::abs(ip.y - y) <= tol; };
  photo.dragMode = 0;
  bool fullFrame = c.left <= 0 && c.top <= 0 && c.right >= photo.w && c.bottom >= photo.h;
  if (!rect_empty(c) && c.right - c.left > 2 * tol && c.bottom - c.top > 2 * tol) {
    if (closeTo(c.left, c.top)) { photo.dragMode = 3; photo.dragPt = {c.right, c.bottom}; }
    else if (closeTo(c.right, c.top)) { photo.dragMode = 4; photo.dragPt = {c.left, c.bottom}; }
    else if (closeTo(c.left, c.bottom)) { photo.dragMode = 5; photo.dragPt = {c.right, c.top}; }
    else if (closeTo(c.right, c.bottom)) { photo.dragMode = 6; photo.dragPt = {c.left, c.top}; }
    else if (!fullFrame && PtInRect(&c, ip)) { photo.dragMode = 2; photo.dragPt = ip; photo.dragCrop = c; }
  }
  if (!photo.dragMode) {
    photo.dragMode = 1;
    photo.dragPt = ip;
    photo.crop = photo_rect_aspect(ip, ip);
  }
}

static void photo_action(int id) {
  switch (id) {
    case PH_ROT_L: photo_rotate(false); break;
    case PH_ROT_R: photo_rotate(true); break;
    case PH_FLIP_H: photo_flip(true); break;
    case PH_FLIP_V: photo_flip(false); break;
    case PH_CROP:
      if (photo.cropMode) photo_apply_crop();
      else { photo.cropMode = true; photo.aspect = 0; photo.crop = {0, 0, photo.w, photo.h}; }
      break;
    case PH_UNDO: photo_undo(); break;
    case PH_RESET: photo_reload(); break;
    default: break;
  }
  InvalidateRect(hPhoto, nullptr, FALSE);
}

static void photo_click(HWND h, int x, int y) {
  RECT rc;
  GetClientRect(h, &rc);
  PhotoLayout L = photo_layout(rc.right, rc.bottom);
  POINT p{x, y};
  int hit = photo_hit(L, p);
  photo.active = hit;
  if (hit >= 200 && hit < 200 + PH_SLIDERS) {
    photo.slider = hit - 200;
    photo.sliderDrag = true;
    photo_set_slider(photo.slider, x, L);
    SetCapture(h);
  } else if (hit >= 0 && hit < PH_ACTION_COUNT) {
    photo_action(hit);
    photo.active = -1;
  } else if (hit >= 100 && hit < 100 + PH_ASPECTS) {
    photo.cropMode = true;
    photo_set_aspect(hit - 100);
    InvalidateRect(h, nullptr, FALSE);
  } else if (hit == 300) {
    photo.active = -1;
    photo_save_as();
    InvalidateRect(h, nullptr, TRUE);
  } else if (hit == 301) {
    DestroyWindow(h);
  } else if (hit == 400 && photo.cropMode) {
    photo_start_crop_drag(L, p);
    if (photo.dragMode) SetCapture(h);
    InvalidateRect(h, nullptr, FALSE);
  } else {
    photo.active = -1;
  }
}

LRESULT CALLBACK photoproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      init_dialog(h);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize = {px(760), px(600)};
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: photo_paint(h); return 0;
    case WM_SIZE:
      InvalidateRect(h, nullptr, TRUE);
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        RECT rc;
        GetClientRect(h, &rc);
        int hit = photo_hit(photo_layout(rc.right, rc.bottom), p);
        LPCWSTR cur = (LPCWSTR)IDC_ARROW;
        if (hit >= 0 && hit != 400) cur = (LPCWSTR)IDC_HAND;
        else if (hit == 400 && photo.cropMode) cur = (LPCWSTR)IDC_CROSS;
        SetCursor(LoadCursorW(nullptr, cur));
        return TRUE;
      }
      break;
    case WM_MOUSEMOVE: {
      RECT rc;
      GetClientRect(h, &rc);
      PhotoLayout L = photo_layout(rc.right, rc.bottom);
      if (photo.sliderDrag) {
        photo_set_slider(photo.slider, GET_X_LPARAM(l), L);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      if (photo.dragMode) {
        photo_drag_to(L, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      int hit = photo_hit(L, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
      if (hit != photo.hot) {
        photo.hot = hit;
        InvalidateRect(h, nullptr, FALSE);
      }
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(h);
      photo_click(h, GET_X_LPARAM(l), GET_Y_LPARAM(l));
      return 0;
    case WM_LBUTTONUP:
      if (photo.sliderDrag || photo.dragMode) ReleaseCapture();
      photo.sliderDrag = false;
      photo.dragMode = 0;
      photo.active = -1;
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_CAPTURECHANGED:
      photo.sliderDrag = false;
      photo.dragMode = 0;
      photo.active = -1;
      return 0;
    case WM_KEYDOWN:
      if (w == VK_ESCAPE) {
        if (photo.cropMode) {
          photo.cropMode = false;
          photo.dragMode = 0;
          InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
      }
      if (w == VK_RETURN) {
        if (photo.cropMode) { photo_apply_crop(); InvalidateRect(h, nullptr, TRUE); }
        return 0;
      }
      if (w == 'Z' && GetKeyState(VK_CONTROL) < 0) {
        photo_undo();
        InvalidateRect(h, nullptr, TRUE);
        return 0;
      }
      if (w == 'S' && GetKeyState(VK_CONTROL) < 0) {
        photo_save_as();
        InvalidateRect(h, nullptr, TRUE);
        return 0;
      }
      break;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      hPhoto = nullptr;
      photo = PhotoState{};
      photoPreview.clear();
      dib_free(photoCanvas);
      dib_free(photoPreviewDib);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void show_photo_editor() {
  if (hPhoto) {
    ShowWindow(hPhoto, SW_RESTORE);
    SetForegroundWindow(hPhoto);
    return;
  }
  if (mediaKind != MK_IMAGE || curPath.empty()) return;
  int w = 0, h = 0;
  std::vector<uint8_t> pixels;
  if (!photo_load_image(curPath, w, h, pixels)) {
    show_info(L"Photo Editor", L"This image could not be decoded for editing.");
    return;
  }
  photo = PhotoState{};
  photo.path = curPath;
  photo.w = w; photo.h = h;
  photo.px.swap(pixels);
  photoGeoDirty = photoColorDirty = true;
  RECT wa;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
  auto fit = [](int want, int minSize, int avail) {
    return std::min(want, std::max(minSize, avail - px(40)));
  };
  int cw = fit(px(1180), px(760), (int)(wa.right - wa.left));
  int ch = fit(px(820), px(600), (int)(wa.bottom - wa.top));
  hPhoto = ui::create(L"VykPhotoEditor", L"VYKRON Photo Editor", cw, ch, hwnd, nullptr, uiScale,
                      WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (hPhoto) { ShowWindow(hPhoto, SW_SHOW); SetForegroundWindow(hPhoto); }
}
