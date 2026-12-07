#include "app.h"
constexpr int kChunk = kBps / 20;               // 50 ms per waveOut buffer
constexpr int kNBuf = 6;

// ================= audio =================
// Make the audio start exactly at the first video frame (mtx held): cut samples before it, or pad silence.
static void align_audio(double t0) {
  double gap = abase - t0;
  double bytesPerSecond = kBps / std::max(0.01, playSpeed);  // resampled PCM is time-compressed/stretched
  size_t bytes = (size_t)(std::fabs(gap) * bytesPerSecond + 0.5) & ~(size_t)3;
  if (gap < 0) {
    bytes = std::min(bytes, aring.size());
    aring.erase(aring.begin(), aring.begin() + bytes);
    abase += bytes / bytesPerSecond;
  } else if (gap > 0 && gap < 10) {
    aring.insert(aring.begin(), bytes, (uint8_t)0);
    abase = t0;
  }
}

// Three-band equaliser and a gentle automatic gain stage.  It runs only on the final S16 stereo stream,
// so it works for every codec and does not interfere with the decoder's zero-copy path.
struct EqChannelState { float low = 0, highPrevIn = 0, highPrevOut = 0; };
static EqChannelState eqState[2];
static float eqGainLow = 1, eqGainMid = 1, eqGainHigh = 1;
static int eqAppliedVersion = -1;
static float normGain = 1;

static void reset_audio_dsp() {
  eqState[0] = EqChannelState{};
  eqState[1] = EqChannelState{};
  normGain = 1;
}

static void update_audio_eq() {
  int version = eqVersion.load();
  if (version == eqAppliedVersion) return;
  eqAppliedVersion = version;
  eqGainLow = powf(10.f, eqLowDb.load() / 20.f);
  eqGainMid = powf(10.f, eqMidDb.load() / 20.f);
  eqGainHigh = powf(10.f, eqHighDb.load() / 20.f);
}

static void mon_push(const int16_t* s, size_t frames);

static void process_audio_block(char* data, size_t bytes) {
  update_audio_eq();
  auto* s = (int16_t*)data;
  size_t frames = bytes / 4;
  const float aLow = 1.f - expf(-2.f * 3.14159265f * 250.f / kRate);
  const float rcHigh = 1.f / (2.f * 3.14159265f * 4000.f);
  const float aHigh = rcHigh / (rcHigh + 1.f / kRate);
  bool mono = audioChannelMode.load() == 2;
  float peak = 0;
  for (size_t i = 0; i < frames; i++) {
    float v[2] = {s[i * 2] / 32768.f, s[i * 2 + 1] / 32768.f};
    for (int ch = 0; ch < 2; ch++) {
      EqChannelState& st = eqState[ch];
      st.low += aLow * (v[ch] - st.low);
      float high = aHigh * (st.highPrevOut + v[ch] - st.highPrevIn);
      st.highPrevIn = v[ch]; st.highPrevOut = high;
      float mid = v[ch] - st.low - high;
      v[ch] = st.low * eqGainLow + mid * eqGainMid + high * eqGainHigh;
    }
    if (mono) { float m = (v[0] + v[1]) * .5f; v[0] = v[1] = m; }
    for (int ch = 0; ch < 2; ch++) {
      v[ch] = std::clamp(v[ch], -1.f, 1.f);
      s[i * 2 + ch] = (int16_t)std::lround(v[ch] * 32767.f);
      peak = std::max(peak, std::fabs(v[ch]));
    }
  }
  if (normalizeVolume.load()) {
    float target = peak > 0.0005f ? std::clamp(0.85f / peak, 0.25f, 4.0f) : 1.f;
    normGain += (target - normGain) * 0.12f;
  } else {
    normGain += (1.f - normGain) * 0.12f;
  }
  int master = gainq.load();
  float totalGain = normGain * master / 32768.f;
  if (std::fabs(totalGain - 1.f) > 0.001f) {
    for (size_t i = 0; i < frames * 2; i++)
      s[i] = (int16_t)std::clamp((int)std::lround(s[i] * totalGain), -32768, 32767);
  }
  visLevel = std::min(1.f, peak * normGain);
  mon_push(s, frames);
}

// ---- real-time analysis for the visualizer / monitor ----
// The audio thread only copies each finished block into this ring; all FFT work runs on the UI
// thread, so the playback path gains one memcpy and no extra math.
constexpr int kMonFrames = 8192;  // ~170 ms at 48 kHz
static std::mutex monMtx;
static float monRing[kMonFrames][2];
static int monPos;
static uint64_t monTotal;
static uint64_t monStamp;  // GetTickCount64() of the last block, used to detect a paused stream

static void mon_push(const int16_t* s, size_t frames) {
  std::lock_guard<std::mutex> l(monMtx);
  for (size_t i = 0; i < frames; ++i) {
    monRing[monPos][0] = s[i * 2] * (1.f / 32768.f);
    monRing[monPos][1] = s[i * 2 + 1] * (1.f / 32768.f);
    monPos = (monPos + 1) % kMonFrames;
  }
  monTotal += frames;
  monStamp = GetTickCount64();
}

// Copies the newest frames, oldest first. live=false once the device has been silent for a while.
MonSnap mon_snapshot(float (*dst)[2], int want) {
  std::lock_guard<std::mutex> l(monMtx);
  int have = (int)std::min<uint64_t>(monTotal, (uint64_t)kMonFrames);
  int take = std::min(want, have);
  int start = (monPos - take + kMonFrames) % kMonFrames;
  for (int i = 0; i < take; ++i) {
    dst[i][0] = monRing[(start + i) % kMonFrames][0];
    dst[i][1] = monRing[(start + i) % kMonFrames][1];
  }
  return {take, monStamp != 0 && GetTickCount64() - monStamp < 150};
}

// In-place radix-2 FFT. UI thread only; the shared scratch keeps the hot audio path allocation-free.
static void mon_fft(float* re, float* im, int n) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
  }
  for (int len = 2; len <= n; len <<= 1) {
    float ang = -2.f * 3.14159265f / len, wr = cosf(ang), wi = sinf(ang);
    for (int i = 0; i < n; i += len) {
      float cr = 1, ci = 0;
      for (int k = 0; k < len / 2; ++k) {
        int a = i + k, b = a + len / 2;
        float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr; im[a] += xi;
        float nr = cr * wr - ci * wi;
        ci = cr * wi + ci * wr; cr = nr;
      }
    }
  }
}

// Log-spaced band levels in dBFS. At most kMonFrames samples; Hann-windowed.
void mon_bands(const float (*src)[2], int n, float* dbOut, int bands) {
  static float re[2048], im[2048];
  n = std::min(n, 2048);
  if (n < 64 || bands <= 0) return;
  float sum = 0;
  for (int i = 0; i < n; ++i) {
    float w = 0.5f - 0.5f * cosf(2.f * 3.14159265f * i / (n - 1));
    re[i] = (src[i][0] + src[i][1]) * 0.5f * w;
    im[i] = 0;
    sum += w;
  }
  mon_fft(re, im, n);
  const double f0 = 40.0, f1 = std::min(16000.0, kRate * 0.5);
  for (int b = 0; b < bands; ++b) {
    double lo = f0 * pow(f1 / f0, b / (double)bands);
    double hi = f0 * pow(f1 / f0, (b + 1) / (double)bands);
    int k0 = std::max(1, (int)std::floor(lo * n / kRate));
    int k1 = std::max(k0, std::min(n / 2 - 1, (int)std::ceil(hi * n / kRate)));
    float amp = 0;
    for (int k = k0; k <= k1; ++k) {
      float mag = sqrtf(re[k] * re[k] + im[k] * im[k]);
      amp = std::max(amp, 2.f * mag / sum);  // Hann: |X| = A * sum(w) / 2
    }
    dbOut[b] = std::clamp(20.f * log10f(std::max(amp, 1e-6f)), -80.f, 0.f);
  }
}

void audio_loop() {
  static char buf[kNBuf][kChunk];
  WAVEHDR h[kNBuf]{};
  for (int i = 0; i < kNBuf; i++) {
    h[i].lpData = buf[i]; h[i].dwBufferLength = kChunk;
    waveOutPrepareHeader(wo, &h[i], sizeof h[i]);
    h[i].dwFlags |= WHDR_DONE;  // "free" slot
  }
  bool started = false;
  while (!quit) {
    {
      std::unique_lock<std::mutex> l(mtx);
      if (aflush) {  // seek happened: drop what is queued in the device
        aflush = false;
        l.unlock();
        waveOutReset(wo);
        if (paused) waveOutPause(wo);  // reset may clear the paused state
        reset_audio_dsp();
        l.lock();
        started = false;
      }
      if (!started) {  // wait for audio data AND for the first video frame, then line them up
        cv.wait(l, [] {
          return quit || aflush || ((aring.size() >= 2 * (size_t)kChunk || eof) && (vi < 0 || vfirstSet || vdone));
        });
        if (quit) break;
        if (aflush) continue;
        if (abset && vi >= 0 && vfirstSet) align_audio(vfirst);
        started = true;
      }
    }
    bool idle = true;
    for (auto& w : h) if (w.dwFlags & WHDR_DONE) {
      size_t n;
      {
        std::lock_guard<std::mutex> l(mtx);
        n = std::min<size_t>(aring.size(), kChunk);
        std::copy_n(aring.begin(), n, (uint8_t*)w.lpData);
        aring.erase(aring.begin(), aring.begin() + n);
      }
      std::fill((uint8_t*)w.lpData + n, (uint8_t*)w.lpData + kChunk, 0);  // underrun -> silence
      if (n) process_audio_block((char*)w.lpData, n);
      cv.notify_all();
      waveOutWrite(wo, &w, sizeof w);
      idle = false;
    }
    if (idle) Sleep(5);
  }
  waveOutReset(wo);
  for (auto& w : h) waveOutUnprepareHeader(wo, &w, sizeof w);
}

// master clock (s): audio samples actually played; wall clock if no audio. Call under mtx.
double clock_s() {
  if (ai >= 0) {
    if (aflush) return -1e9;  // audio is restarting after a seek: show nothing yet
    MMTIME t{}; t.wType = TIME_BYTES;
    waveOutGetPosition(wo, &t, sizeof t);
    double p = t.wType == TIME_BYTES ? t.u.cb / (double)kBps
             : t.wType == TIME_SAMPLES ? t.u.sample / (double)kRate : t.u.ms / 1000.0;  // driver may change wType
    return (abset ? abase : 0) + p * playSpeed + audioDelay;
  }
  return now() - wall0;
}
