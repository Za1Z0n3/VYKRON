#include "app.h"
static AVBufferRef* vkdev;          // Vulkan device context (GPU compute decoders)

// ================= decode =================
// Prefer D3D11 hardware surfaces; if the GPU/codec/profile can't do it, fall back to software.
static AVPixelFormat get_fmt(AVCodecContext* c, const AVPixelFormat* f) {
  for (const AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) {
    if (*p != AV_PIX_FMT_D3D11) continue;
    AVBufferRef* fr = nullptr;
    if (avcodec_get_hw_frames_parameters(c, c->hw_device_ctx, AV_PIX_FMT_D3D11, &fr) < 0) break;
    auto* fc = (AVHWFramesContext*)fr->data;
    ((AVD3D11VAFramesContext*)fc->hwctx)->BindFlags |= D3D11_BIND_SHADER_RESOURCE;  // we sample them
    fc->initial_pool_size += (int)kMaxVideoQ + 4 + kHist;  // surfaces held by our queue, history and screen
    if (av_hwframe_ctx_init(fr) < 0) { av_buffer_unref(&fr); break; }
    av_buffer_unref(&c->hw_frames_ctx);
    c->hw_frames_ctx = fr;
    return AV_PIX_FMT_D3D11;
  }
  for (const AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) {  // no usable D3D11: decode on the CPU
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
    if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
  }
  return avcodec_default_get_format(c, f);
}

static double aspect_value(int mode, double fallback) {
  switch (mode) {
    case 1: return 16.0 / 9.0;
    case 2: return 16.0 / 10.0;
    case 3: return 4.0 / 3.0;
    case 4: return 1.0;
    case 5: return std::clamp(customAspect, 0.1, 10.0);
    default: return fallback;
  }
}

ViewGeometry view_geometry(double sourceDar, double windowAspect) {
  ViewGeometry g;
  double cw = 1, ch = 1;
  if (cropMode) {
    double target;
    if (cropMode == 1) target = 16.0 / 9.0;
    else if (cropMode == 2) target = 4.0 / 3.0;
    else target = std::clamp(customCrop, 0.1, 10.0);
    if (sourceDar > target) cw = target / sourceDar;
    else ch = sourceDar / target;
  }
  double croppedDar = sourceDar * cw / ch;
  double dispDar = aspectMode ? aspect_value(aspectMode, croppedDar) : croppedDar;
  if (zoomMode == 4 && windowAspect > 0.01) {  // fill: crop the source to the window shape
    if (croppedDar > windowAspect) cw *= windowAspect / croppedDar;
    else ch *= croppedDar / windowAspect;
    croppedDar = windowAspect;
    dispDar = windowAspect;
  } else if (zoomFactor > 1.0) {  // zoom in: crop the source instead of overflowing the window
    cw /= zoomFactor; ch /= zoomFactor;
  } else {
    g.targetScale = zoomFactor;
  }
  g.cropW = cw; g.cropH = ch;
  g.cropX = (1 - cw) * 0.5; g.cropY = (1 - ch) * 0.5;
  g.displayDar = std::max(0.05, dispDar);
  return g;
}

// ---- Vulkan: decode (FFmpeg compute shaders) and render (libplacebo) on one device, no trip through RAM ----
#ifdef VYK_VK
static pl_log vlog;
static pl_vulkan pvk;
static pl_swapchain pswap;
static pl_renderer prend;
static pl_tex vtex[4];
static VkSurfaceKHR vsurf;

// libplacebo and FFmpeg share the device's queues: both must take the same locks
static void vk_lock(void* ctx, uint32_t qf, uint32_t qi) {
  auto* d = (AVHWDeviceContext*)ctx;
  ((AVVulkanDeviceContext*)d->hwctx)->lock_queue(d, qf, qi);
}
static void vk_unlock(void* ctx, uint32_t qf, uint32_t qi) {
  auto* d = (AVHWDeviceContext*)ctx;
  ((AVVulkanDeviceContext*)d->hwctx)->unlock_queue(d, qf, qi);
}

// FFmpeg creates the device (so its decoders get every feature they need), libplacebo imports it and renders
// into a surface of the hvk window on the SAME device.
static bool vk_init() {
  AVDictionary* o = nullptr;
  av_dict_set(&o, "instance_extensions", "VK_KHR_surface+VK_KHR_win32_surface", 0);
  std::string ext = "VK_KHR_swapchain";
  for (int i = 0; i < pl_vulkan_num_recommended_extensions; i++) { ext += '+'; ext += pl_vulkan_recommended_extensions[i]; }
  av_dict_set(&o, "device_extensions", ext.c_str(), 0);
  int r = av_hwdevice_ctx_create(&vkdev, AV_HWDEVICE_TYPE_VULKAN, nullptr, o, 0);
  av_dict_free(&o);
  if (r < 0) return false;
  auto* dc = (AVHWDeviceContext*)vkdev->data;
  auto* hc = (AVVulkanDeviceContext*)dc->hwctx;

  struct pl_log_params lp{};
  vlog = pl_log_create(PL_API_VER, &lp);
  struct pl_vulkan_import_params ip{};
  ip.instance = hc->inst; ip.get_proc_addr = hc->get_proc_addr;
  ip.phys_device = hc->phys_dev; ip.device = hc->act_dev;
  ip.extensions = hc->enabled_dev_extensions; ip.num_extensions = hc->nb_enabled_dev_extensions;
  ip.features = &hc->device_features;
  ip.lock_queue = vk_lock; ip.unlock_queue = vk_unlock; ip.queue_ctx = dc;
  ip.max_api_version = VK_API_VERSION_1_3;
  for (int i = 0; i < hc->nb_qf; i++) {
    const AVVulkanDeviceQueueFamily* q = &hc->qf[i];
    if (q->flags & VK_QUEUE_GRAPHICS_BIT) { ip.queue_graphics.index = q->idx; ip.queue_graphics.count = q->num; }
    if (q->flags & VK_QUEUE_COMPUTE_BIT) { ip.queue_compute.index = q->idx; ip.queue_compute.count = q->num; }
    if (q->flags & VK_QUEUE_TRANSFER_BIT) { ip.queue_transfer.index = q->idx; ip.queue_transfer.count = q->num; }
  }
  pvk = pl_vulkan_import(vlog, &ip);
  if (!pvk) return false;

  VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
  si.hinstance = GetModuleHandleW(0); si.hwnd = hvk;
  auto create = (PFN_vkCreateWin32SurfaceKHR)hc->get_proc_addr(hc->inst, "vkCreateWin32SurfaceKHR");
  if (!create || create(hc->inst, &si, nullptr, &vsurf) != VK_SUCCESS) return false;
  struct pl_vulkan_swapchain_params sp{};
  sp.surface = vsurf;
  // Prefer MAILBOX: it replaces stale queued presents instead of displaying them late.
  // Keep only one frame in flight to minimize presentation latency.
  sp.present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
  sp.swapchain_depth = 1;
  pswap = pl_vulkan_create_swapchain(pvk, &sp);
  if (!pswap) {
    // FIFO is mandatory in Vulkan; fall back on drivers that do not support MAILBOX.
    sp.present_mode = VK_PRESENT_MODE_FIFO_KHR;
    pswap = pl_vulkan_create_swapchain(pvk, &sp);
  }
  if (!pswap) return false;
  prend = pl_renderer_create(vlog, pvk->gpu);
  return prend != nullptr;
}

void vk_resize() {
  if (!pswap) return;
  RECT r; GetClientRect(hvk, &r);
  int w = std::max<int>(r.right, 1), h = std::max<int>(r.bottom, 1);
  pl_swapchain_resize(pswap, &w, &h);
}

// Draw lastf (a Vulkan image owned by the decoder) into the window: no copy, the shader converts YUV on the GPU.
void vk_draw() {
  if (!prend || !lastf || lastf->format != AV_PIX_FMT_VULKAN) return;
  struct pl_frame img{}, target{};
  struct pl_swapchain_frame sf{};
  struct pl_avframe_params ap{};
  ap.frame = lastf; ap.tex = vtex;
  if (!pl_map_avframe_ex(pvk->gpu, &img, &ap)) return;
  bool ok = pl_swapchain_start_frame(pswap, &sf);
  if (!ok) { vk_resize(); ok = pl_swapchain_start_frame(pswap, &sf); }  // window was resized
  if (ok) {
    pl_frame_from_swapchain(&target, &sf);
    float W = target.crop.x1, H = target.crop.y1;
    ViewGeometry g = view_geometry(dar, W / std::max(1.f, H));
    float ix0 = img.crop.x0, iy0 = img.crop.y0, iw = img.crop.x1 - ix0, ih = img.crop.y1 - iy0;
    img.crop = {ix0 + iw * (float)g.cropX, iy0 + ih * (float)g.cropY,
                ix0 + iw * (float)(g.cropX + g.cropW), iy0 + ih * (float)(g.cropY + g.cropH)};
    float dw = (float)g.displayDar, s = std::min(W / dw, H), w = dw * s, h = s;
    w *= (float)g.targetScale; h *= (float)g.targetScale;
    target.crop = {(W - w) / 2, (H - h) / 2, (W + w) / 2, (H + h) / 2};
    struct pl_color_adjustment ca = pl_color_adjustment_neutral;
    ca.brightness = brightness; ca.contrast = contrast; ca.saturation = saturation; ca.gamma = gamma;
    struct pl_render_params rp = pl_render_fast_params;
    rp.color_adjustment = &ca;
    pl_render_image(prend, &img, &target, &rp);  // bilinear: a 4096x4096 frame must be cheap to draw
    pl_swapchain_submit_frame(pswap);
    pl_swapchain_swap_buffers(pswap);
  }
  pl_unmap_avframe(pvk->gpu, &img);
}

void vk_shutdown() {  // call after every decoder and frame is gone
  if (pvk) for (auto& t : vtex) pl_tex_destroy(pvk->gpu, &t);
  pl_renderer_destroy(&prend);
  pl_swapchain_destroy(&pswap);
  pl_vulkan_destroy(&pvk);
  if (vsurf && vkdev) {
    auto* hc = (AVVulkanDeviceContext*)((AVHWDeviceContext*)vkdev->data)->hwctx;
    auto destroy = (PFN_vkDestroySurfaceKHR)hc->get_proc_addr(hc->inst, "vkDestroySurfaceKHR");
    if (destroy) destroy(hc->inst, vsurf, nullptr);
  }
  pl_log_destroy(&vlog);
  av_buffer_unref(&vkdev);
}
#else
static bool vk_init() { return false; }
void vk_resize() {}
void vk_draw() {}
void vk_shutdown() { av_buffer_unref(&vkdev); }
#endif

// Vulkan video decoding is used only when libplacebo can also present the frames. A device without a
// renderer would copy every frame back to RAM just to draw it through D3D11; software or D3D11 decoding
// is simpler and avoids that hidden fallback.
static bool vk_dev() {  // the Vulkan device + renderer are created once, on first use
  if (vkdev) return vkRender;  // vk_init() already ran; never retry a failed renderer
  vkRender = vk_init();
  return vkRender;
}

// Exactly one of the two video windows is visible: hvideo (Direct3D 11) or hvk (Vulkan).
void select_surface(bool vk) {
  static int cur = -1;
  if (cur == (int)vk) return;
  cur = vk;
  ShowWindow(hvideo, vk ? SW_HIDE : SW_SHOW);
  ShowWindow(hvk, vk ? SW_SHOW : SW_HIDE);
  if (vk) vk_resize();
}

static bool has_hw(const AVCodec* cdc, AVHWDeviceType t) {  // does this FFmpeg build offer hardware decoding of cdc on t?
  for (int i = 0; cdc; i++) {
    const AVCodecHWConfig* h = avcodec_get_hw_config(cdc, i);
    if (!h) break;
    if (h->device_type == t && (h->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) return true;
  }
  return false;
}

static AVPixelFormat get_fmt_vk(AVCodecContext* c, const AVPixelFormat* f) {
  for (const AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_VULKAN) return *p;
  vkWhy = L"decoder did not offer Vulkan (build, driver or stream profile)";
  return avcodec_default_get_format(c, f);  // this GPU/driver can't do it: software
}

AVCodecContext* open_dec(AVStream* s) {
  const AVCodec* cdc = avcodec_find_decoder(s->codecpar->codec_id);
  if (!cdc) return nullptr;
  AVCodecContext* c = avcodec_alloc_context3(cdc);
  if (!c) return nullptr;
  avcodec_parameters_to_context(c, s->codecpar);
  c->thread_count = 0;  // auto: frame + slice threads (software path)
  if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
    const AVCodecDescriptor* cd = avcodec_descriptor_get(s->codecpar->codec_id);
    vintra = cd && (cd->props & AV_CODEC_PROP_INTRA_ONLY);
    // Codecs the GPU's decode block can't do (ProRes...) may still run as compute shaders on Vulkan (new FFmpeg builds).
    bool vk = false;
    if (decoderBackend == 1) vkWhy = L"software decoder selected";
    else if (!useVk) vkWhy = L"off (H key)";
    else if (!has_hw(cdc, AV_HWDEVICE_TYPE_VULKAN)) vkWhy = L"this FFmpeg build has no Vulkan decoder for this codec";
    else if (has_hw(cdc, AV_HWDEVICE_TYPE_D3D11VA)) vkWhy = L"";  // the GPU's decode block handles it
    else if (!vk_dev())
      vkWhy = vkdev ? L"Vulkan device created, but the renderer could not start"
                    : L"Vulkan device could not be created";
    else vk = true;
    if (decoderBackend == 1) {  // Tools > Decoder Backend > Software
      c->hw_device_ctx = nullptr;
    } else if (vk) {
      c->hw_device_ctx = av_buffer_ref(vkdev); c->get_format = get_fmt_vk;
      c->extra_hw_frames = (int)kMaxVideoQ + kHist + 4;  // GPU images held by our queue, history and screen
    } else if (hwdev) { c->hw_device_ctx = av_buffer_ref(hwdev); c->get_format = get_fmt; }
    if (vintra && !vk) {  // intra-only in software: every core works on slices of ONE frame: low latency, little memory
      c->thread_type = FF_THREAD_SLICE;
      c->thread_count = std::max(2, (int)std::thread::hardware_concurrency());
    }
  }
  return avcodec_open2(c, c->codec, nullptr) < 0 ? (avcodec_free_context(&c), nullptr) : c;
}

static int swr_rate() {
  return std::clamp((int)std::lround(kRate / std::max(0.01, playSpeed)), 8000, 192000);
}

bool make_swr() {  // also used after a seek to drop the resampler's internal buffer
  swr_free(&swr);
  AVChannelLayout out;
  av_channel_layout_default(&out, 2);
  return swr_alloc_set_opts2(&swr, &out, AV_SAMPLE_FMT_S16, swr_rate(), &ac->ch_layout, ac->sample_fmt, ac->sample_rate, 0, 0) >= 0 &&
         swr_init(swr) >= 0;
}

// Take a reference to the decoded frame; a Vulkan frame is first read back into system memory.
static AVFrame* grab(AVFrame* f) {
  if (f->format != AV_PIX_FMT_VULKAN) return av_frame_clone(f);
  vkActive = true;
  if (vkRender) return av_frame_clone(f);  // stays a Vulkan image: libplacebo draws it, nothing is copied
  AVFrame* sw = av_frame_alloc();
  if (av_hwframe_transfer_data(sw, f, 0) < 0) { av_frame_free(&sw); return nullptr; }
  av_frame_copy_props(sw, f);
  return sw;
}

static void enqueue_video(AVFrame* f) {
  static double last = -0.033;
  double t = f->best_effort_timestamp == AV_NOPTS_VALUE ? last + fd : f->best_effort_timestamp * av_q2d(vtb);
  last = t;
  {
    std::lock_guard<std::mutex> l(mtx);
    if (vser != gser || t < dropBefore) return;  // stale (pre-seek) frame, or before the seek target
  }
  AVFrame* keep = grab(f);
  if (!keep) return;
  std::unique_lock<std::mutex> l(mtx);
  cv.wait(l, [] { return vq.size() < qmax || quit || vser != gser; });
  if (quit || vser != gser) { av_frame_free(&keep); return; }
  vq.push_back({keep, t});
  if (!vfirstSet) { vfirstSet = true; vfirst = t; }  // video is ready: this is where audio must start
  cv.notify_all();
}

// Optional FFmpeg filter chain: deinterlace, sharpening and noise reduction.  It is only built when the
// user enables one of these options, so normal playback keeps the zero-copy path.
static AVFilterGraph* vfg;
static AVFilterContext *vfsrc, *vfsink;
static int vfgVersion = -1, vfgSer = -2, vfgFmt = -1, vfgW, vfgH;

void destroy_video_filters() {
  if (vfg) avfilter_graph_free(&vfg);
  vfsrc = vfsink = nullptr;
  vfgVersion = vfgSer = -2; vfgFmt = -1;
}

static bool build_video_filters(const AVFrame* f, int version, int ser) {
  destroy_video_filters();
  std::string chain;
  if (deintMode) {
    chain = "format=yuv420p,yadif=mode=send_frame:deint=";
    chain += deintMode == 2 ? "all" : "interlaced";
  }
  if (videoSharpen) chain += (chain.empty() ? "" : ",") + std::string("unsharp=5:5:0.8:5:5:0.0");
  if (videoDenoise) chain += (chain.empty() ? "" : ",") + std::string("hqdn3d=1.5:1.5:3.0:3.0");
  if (chain.empty()) return false;

  AVFilterGraph* g = avfilter_graph_alloc();
  if (!g) return false;
  char args[256];
  AVRational sar = f->sample_aspect_ratio.num > 0 ? f->sample_aspect_ratio : AVRational{1, 1};
  snprintf(args, sizeof args, "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d",
           f->width, f->height, f->format, vtb.num, vtb.den, sar.num, sar.den);
  if (avfilter_graph_create_filter(&vfsrc, avfilter_get_by_name("buffer"), "in", args, nullptr, g) < 0 ||
      avfilter_graph_create_filter(&vfsink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, g) < 0) {
    avfilter_graph_free(&g); return false;
  }
  AVFilterInOut* outputs = avfilter_inout_alloc();
  AVFilterInOut* inputs = avfilter_inout_alloc();
  if (!outputs || !inputs) {
    avfilter_inout_free(&outputs); avfilter_inout_free(&inputs); avfilter_graph_free(&g); return false;
  }
  outputs->name = av_strdup("in"); outputs->filter_ctx = vfsrc; outputs->pad_idx = 0;
  inputs->name = av_strdup("out"); inputs->filter_ctx = vfsink; inputs->pad_idx = 0;
  int r = avfilter_graph_parse_ptr(g, chain.c_str(), &inputs, &outputs, nullptr);
  avfilter_inout_free(&inputs); avfilter_inout_free(&outputs);
  if (r < 0 || avfilter_graph_config(g, nullptr) < 0) {
    avfilter_graph_free(&g); return false;
  }
  vfg = g; vfgVersion = version; vfgSer = ser; vfgFmt = f->format; vfgW = f->width; vfgH = f->height;
  return true;
}

static void flush_video_filters(int newSer) {
  if (!vfg) return;
  av_buffersrc_add_frame_flags(vfsrc, nullptr, 0);
  AVFrame* out = av_frame_alloc();
  while (out && av_buffersink_get_frame(vfsink, out) >= 0) av_frame_unref(out);  // frames before the seek are stale
  av_frame_free(&out);
  vfgSer = newSer;
}

static void on_video(AVFrame* f) {
  bool otherFilters = videoSharpen || videoDenoise;
  bool needDeint = deintMode == 2 || (deintMode == 1 && (f->flags & AV_FRAME_FLAG_INTERLACED));
  if (!needDeint && !otherFilters) { enqueue_video(f); return; }

  AVFrame* sw = f;
  AVFrame* tmp = nullptr;
  if (f->format == AV_PIX_FMT_D3D11 || f->format == AV_PIX_FMT_VULKAN) {
    tmp = av_frame_alloc();
    if (!tmp || av_hwframe_transfer_data(tmp, f, 0) < 0) { av_frame_free(&tmp); enqueue_video(f); return; }
    av_frame_copy_props(tmp, f);
    sw = tmp;
  }
  int64_t pts = sw->best_effort_timestamp != AV_NOPTS_VALUE ? sw->best_effort_timestamp : sw->pts;
  if (pts == AV_NOPTS_VALUE) {  // filters need timestamps to keep A/V sync
    av_frame_free(&tmp);
    enqueue_video(f);
    return;
  }
  sw->pts = pts;
  int ser;
  { std::lock_guard<std::mutex> l(mtx); ser = vser; }
  int version = videoFilterVersion.load();
  if (vfg && (version != vfgVersion || ser != vfgSer)) {
    if (version != vfgVersion) destroy_video_filters();
    else flush_video_filters(ser);
  }
  if (!vfg || sw->format != vfgFmt || sw->width != vfgW || sw->height != vfgH) {
    if (!build_video_filters(sw, version, ser)) {
      av_frame_free(&tmp);
      enqueue_video(f);
      return;
    }
  }
  if (av_buffersrc_add_frame_flags(vfsrc, sw, AV_BUFFERSRC_FLAG_KEEP_REF) < 0) {
    av_frame_free(&tmp);
    enqueue_video(f);
    return;
  }
  AVFrame* out = av_frame_alloc();
  int r = AVERROR(EAGAIN);
  while (out && (r = av_buffersink_get_frame(vfsink, out)) >= 0) {
    enqueue_video(out);
    av_frame_unref(out);
  }
  if (r == AVERROR_EOF) flush_video_filters(ser);
  av_frame_free(&out);
  av_frame_free(&tmp);
}

static void on_audio(AVFrame* f) {
  if (!swr) return;
  bool has = f->best_effort_timestamp != AV_NOPTS_VALUE;
  double pt = has ? f->best_effort_timestamp * av_q2d(atb) : 0;
  {
    std::lock_guard<std::mutex> l(mtx);
    if (has && pt + f->nb_samples / (double)f->sample_rate < dropBefore) return;  // wholly before the seek target
  }
  std::vector<uint8_t> buf((size_t)swr_get_out_samples(swr, f->nb_samples) * 4);
  if (buf.empty()) return;
  uint8_t* o = buf.data();
  int n = swr_convert(swr, &o, (int)buf.size() / 4, (const uint8_t**)f->extended_data, f->nb_samples);
  if (n <= 0) return;
  std::unique_lock<std::mutex> l(mtx);
  if (!abset) {
    abset = true;
    abase = has ? pt : (fmt->start_time == AV_NOPTS_VALUE ? 0 : fmt->start_time / (double)AV_TIME_BASE);
  }
  cv.wait(l, [] { return aring.size() < (size_t)kBps * 10 || quit || seekReq; });
  if (!seekReq) {
    aring.insert(aring.end(), buf.begin(), buf.begin() + n * 4);
    cv.notify_all();  // the audio thread may be waiting for this data before it can start
  }
}

static void drain(AVCodecContext* c, AVFrame* f) {
  while (avcodec_receive_frame(c, f) >= 0) { (c == vc ? on_video : on_audio)(f); av_frame_unref(f); }
}

// Demuxer thread. mtx must be held. Jumps to seekT and throws away everything decoded before it.
static void do_seek() {
  seekReq = false;
  double t0 = now();
  if (av_seek_frame(fmt, -1, (int64_t)(seekT * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) < 0) return;
  gser++;
  free_vf(vq);
  for (auto& v : vpq) if (v.p) av_packet_free(&v.p);
  vpq.clear(); vpbytes = 0;
  vpq.push_back({nullptr, gser});  // tells the video thread to flush its decoder
  aring.clear(); abset = false; aflush = true; vfirstSet = false;
  if (ac) { avcodec_flush_buffers(ac); make_swr(); }
  eof = false; vdone = false; wall0 = -1;
  dropBefore = seekT - seekTol;  // decode from the previous keyframe, show only from the target
  seekIoMs = (now() - t0) * 1000;
  cv.notify_all();
}

// Audio is decoded inline (cheap); video packets are only queued. Reading never waits for decoded-frame
// space, so audio can't get stuck behind video in the file. A newer seek request interrupts every wait.
void demux_loop() {
  AVPacket* pk = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  for (;;) {
    {
      std::unique_lock<std::mutex> l(mtx);
      cv.wait(l, [] { return quit || seekReq || !eof; });  // at EOF just wait for a seek
      if (quit) break;
      if (seekReq) do_seek();
    }
    if (av_read_frame(fmt, pk) < 0) {
      if (ac) { avcodec_send_packet(ac, nullptr); drain(ac, f); }
      { std::lock_guard<std::mutex> l(mtx); eof = true; }
      cv.notify_all();
      continue;
    }
    if (pk->stream_index == vi) {
      AVPacket* q = av_packet_alloc();
      av_packet_move_ref(q, pk);
      std::unique_lock<std::mutex> l(mtx);
      vpbytes += q->size; vpq.push_back({q, -1});
      cv.notify_all();
      // throttle only when audio is already buffered (>=1 s); hard cap guards memory
      auto blocked = [] { return vpbytes > hardCap || (vpbytes > cacheCap && (ai < 0 || aring.size() >= (size_t)kBps)); };
      cv.wait(l, [&] { return quit || seekReq || !blocked(); });
    } else {
      if (pk->stream_index == ai && avcodec_send_packet(ac, pk) >= 0) drain(ac, f);
      av_packet_unref(pk);
    }
  }
  av_packet_free(&pk);
  av_frame_free(&f);
}

void video_loop() {
  AVFrame* f = av_frame_alloc();
  for (;;) {
    VP vp{nullptr, -1};
    double db, clk = -1e9;
    {
      std::unique_lock<std::mutex> l(mtx);
      cv.wait(l, [] { return !vpq.empty() || quit || (eof && !vdone); });
      if (quit) break;
      db = dropBefore;
      if (!vpq.empty()) { vp = vpq.front(); vpq.pop_front(); if (vp.p) vpbytes -= vp.p->size; }
      if (vp.p) clk = ai >= 0 ? clock_s() : (wall0 >= 0 ? now() - wall0 : -1e9);
    }
    cv.notify_all();
    if (vp.p) {
      int64_t ts = vp.p->pts != AV_NOPTS_VALUE ? vp.p->pts : vp.p->dts;
      bool has = ts != AV_NOPTS_VALUE;
      double pt = has ? ts * av_q2d(vtb) : 0, late = has ? clk - pt : 0;
      // Already too late to be shown? An intra-only codec (ProRes...) simply doesn't decode that frame: the
      // picture drops to what the CPU/GPU can do, audio sync stays exact, and the decoder never falls behind.
      if (vintra && late > std::min(2 * fd, 0.05)) {
        dropped++; dropDecodeLate++;
        av_packet_free(&vp.p);
        continue;
      }
      // Otherwise skip frames nothing refers to: before a seek target (preroll), or when badly behind.
      vc->skip_frame = has && (pt < db || late > 0.3) ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
      if (avcodec_send_packet(vc, vp.p) >= 0) drain(vc, f);
      av_packet_free(&vp.p);
    } else if (vp.ser >= 0) {  // seek marker
      avcodec_flush_buffers(vc);
      vser = vp.ser;
    } else {                   // demuxer hit EOF and the queue is empty: drain the decoder once
      int s = vser;
      avcodec_send_packet(vc, nullptr);
      drain(vc, f);
      std::lock_guard<std::mutex> l(mtx);
      if (s == gser && eof && vpq.empty()) {
        vdone = true;
        cv.notify_all();  // the audio thread's startup gate may be waiting only for this
      }
    }
  }
  av_frame_free(&f);
}
