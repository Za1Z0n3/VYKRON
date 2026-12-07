#include "app.h"
// ================= timeline thumbnails =================
// Own demuxer + software decoder, keyframes only. Coarse pass first (every 8th slot), then fill the gaps.
void thumb_loop(std::string path, double t0, double d) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  AVFormatContext* f = nullptr;
  AVCodecContext* c = nullptr;
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  SwsContext* s = nullptr;
  if (avformat_open_input(&f, path.c_str(), 0, 0) >= 0 && avformat_find_stream_info(f, 0) >= 0) {
    int v = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, 0, 0);
    AVStream* st = v >= 0 ? f->streams[v] : nullptr;
    if (st && st->codecpar->width > 0 && st->codecpar->height > 0) {
      c = avcodec_alloc_context3(avcodec_find_decoder(st->codecpar->codec_id));
      avcodec_parameters_to_context(c, st->codecpar);
      c->skip_frame = AVDISCARD_NONKEY;                        // keyframes only: the cheapest way to get a picture
      c->thread_type = FF_THREAD_SLICE; c->thread_count = 2;   // slice threads: no frame delay
      if (avcodec_open2(c, c->codec, nullptr) >= 0) {
        AVRational sar = av_guess_sample_aspect_ratio(f, st, nullptr);
        double asp = (double)st->codecpar->width / st->codecpar->height * (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0);
        int H = std::max(2, (int)(kThumbW / asp + 0.5) & ~1);
        int N = std::clamp((int)(d / 10), 16, 64);
        {
          std::lock_guard<std::mutex> l(tmtx);
          thumbH = H; thumbN = N; thumbs.assign(N, std::vector<uint8_t>());
        }
        for (int stride : {8, 4, 2, 1})
          for (int i = 0; i < N && !thumbQuit; i += stride) {
            { std::lock_guard<std::mutex> l(tmtx); if (!thumbs[i].empty()) continue; }
            double t = t0 + (i + 0.5) / N * d;
            if (av_seek_frame(f, -1, (int64_t)(t * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) < 0) continue;
            avcodec_flush_buffers(c);
            bool got = false;
            for (int n = 0; n < 400 && !thumbQuit && av_read_frame(f, pk) >= 0; n++) {
              bool vid = pk->stream_index == v, key = vid && (pk->flags & AV_PKT_FLAG_KEY);
              if (vid) avcodec_send_packet(c, pk);
              av_packet_unref(pk);
              if (key) {  // first keyframe after the seek: drain so the picture comes out now
                avcodec_send_packet(c, nullptr);
                got = avcodec_receive_frame(c, fr) >= 0;
                break;
              }
            }
            if (!got) continue;
            s = sws_getCachedContext(s, fr->width, fr->height, (AVPixelFormat)fr->format, kThumbW, H,
                                     AV_PIX_FMT_BGRA, SWS_FAST_BILINEAR, 0, 0, 0);
            std::vector<uint8_t> px((size_t)kThumbW * H * 4);
            uint8_t* dst[1] = {px.data()};
            int ls[1] = {kThumbW * 4};
            sws_scale(s, fr->data, fr->linesize, 0, fr->height, dst, ls);
            av_frame_unref(fr);
            std::lock_guard<std::mutex> l(tmtx);
            thumbs[i] = std::move(px);
          }
      }
    }
  }
  sws_freeContext(s);
  av_frame_free(&fr);
  av_packet_free(&pk);
  avcodec_free_context(&c);
  avformat_close_input(&f);
}

void preview_show(int v) {  // v: 0..10000 position on the timeline
  if (!fmt || dur <= 0 || fs) return;
  pvbuf.clear();
  {
    std::lock_guard<std::mutex> l(tmtx);
    if (thumbN > 0) {
      int i = std::clamp((int)(v / 10000.0 * thumbN), 0, thumbN - 1);
      for (int k = 0; k < thumbN; k++) {  // nearest thumbnail that is already decoded
        int a = i - k, b = i + k;
        if (a >= 0 && !thumbs[a].empty()) { pvbuf = thumbs[a]; break; }
        if (b < thumbN && !thumbs[b].empty()) { pvbuf = thumbs[b]; break; }
      }
      pvH = thumbH;
    }
  }
  wcsncpy_s(pvText, ftime(v / 10000.0 * dur).c_str(), _TRUNCATE);
  int pw = kThumbW + 4, ph = 24 + (pvbuf.empty() ? 0 : pvH + 4);
  RECT r = tlScreenRect;
  if (IsRectEmpty(&r)) return;
  POINT p; GetCursorPos(&p);
  int x = std::clamp((int)p.x - pw / 2, 0, std::max(0, GetSystemMetrics(SM_CXSCREEN) - pw));
  SetWindowPos(hprev, HWND_TOPMOST, x, r.top - ph - 4, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(hprev, 0, FALSE);
}
