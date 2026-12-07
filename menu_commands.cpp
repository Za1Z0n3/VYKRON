#include "app.h"
// ================= top-bar menus =================
static HMENU new_menu() { return CreatePopupMenu(); }

static void add_item(HMENU m, UINT id, const std::wstring& text, bool checked = false, bool enabled = true) {
  UINT flags = MF_STRING;
  if (checked) flags |= MF_CHECKED;
  if (!enabled) flags |= MF_GRAYED;
  AppendMenuW(m, flags, id, menu_escape(text).c_str());
}

static void add_sep(HMENU m) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); }

static void add_sub(HMENU m, HMENU sub, const std::wstring& text) {
  AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, menu_escape(text).c_str());
}

std::vector<int> media_streams(AVMediaType type) {
  std::vector<int> out;
  if (fmt) for (unsigned i = 0; i < fmt->nb_streams; ++i)
    if (fmt->streams[i]->codecpar->codec_type == type) out.push_back((int)i);
  return out;
}

static std::wstring track_label(int index) {
  if (!fmt || index < 0 || index >= (int)fmt->nb_streams) return L"";
  AVStream* st = fmt->streams[index];
  const char* cn = avcodec_get_name(st->codecpar->codec_id);
  std::wstring s = L"#" + std::to_wstring(index) + L"  " + from_utf8(cn ? cn : "unknown");
  std::wstring lang = metadata_value(st->metadata, "language");
  std::wstring title = metadata_value(st->metadata, "title");
  if (!lang.empty()) s += L"  [" + lang + L"]";
  if (!title.empty()) s += L"  " + title;
  return s;
}

static std::wstring audio_device_label(int index) {
  if (index == 0) return L"System default (WAVE_MAPPER)";
  WAVEOUTCAPSW caps{};
  if (waveOutGetDevCapsW((UINT)(index - 1), &caps, sizeof caps) == MMSYSERR_NOERROR)
    return L"#" + std::to_wstring(index - 1) + L"  " + caps.szPname;
  return L"Audio device " + std::to_wstring(index - 1);
}

static const int kVolumeSteps[] = {0, 20, 40, 60, 80, 100};
static const double kAudioDelays[] = {-2.0, -1.0, -0.5, -0.2, 0.0, 0.2, 0.5, 1.0, 2.0};
static const double kSubDelays[] = {-2.0, -1.0, -0.5, -0.2, 0.0, 0.2, 0.5, 1.0, 2.0};
static const double kUiScales[] = {0.75, 1.0, 1.25, 1.5, 2.0};

HMENU build_top_menu(int index) {
  HMENU m = new_menu();
  if (!m) return nullptr;
  bool hasMedia = fmt != nullptr;
  switch (index) {
    case 0: {  // File
      add_item(m, CMD_FILE_OPEN, L"Open File...");
      add_item(m, CMD_FILE_FOLDER, L"Open Folder...");
      add_item(m, CMD_FILE_MULTI, L"Open Multiple Files...");
      add_item(m, CMD_FILE_DISC, L"Open Disc / Device...");
      add_item(m, CMD_FILE_NETWORK, L"Open Network Stream...");
      HMENU recentMenu = new_menu();
      if (recent.empty()) add_item(recentMenu, 0, L"(no recent files)", false, false);
      else for (size_t i = 0; i < recent.size(); ++i)
        add_item(recentMenu, CMD_RECENT_BASE + (UINT)i, shorten_w(display_name(recent[i]), 72));
      add_sep(recentMenu);
      add_item(recentMenu, CMD_RECENT_BASE + CMD_RECENT_MAX, L"Clear Recent Files", false, !recent.empty());
      add_sub(m, recentMenu, L"Recent Files");
      add_sep(m);
      add_item(m, CMD_FILE_SAVE_AS, L"Save Frame As...", false, lastf != nullptr);
      add_item(m, CMD_FILE_SCREENSHOTS, L"Open Screenshots Folder");
      add_sep(m);
      add_item(m, CMD_FILE_PREFS, L"Preferences...");
      add_sep(m);
      add_item(m, CMD_FILE_EXIT, L"Exit");
      break;
    }
    case 1: {  // Playback
      add_item(m, CMD_PLAY_PAUSE, paused ? L"Play" : L"Pause", false, hasMedia);
      add_item(m, CMD_STOP, L"Stop", false, hasMedia);
      add_sep(m);
      add_item(m, CMD_PREV, L"Previous File", false, !playlist.empty());
      add_item(m, CMD_NEXT, L"Next File", false, !playlist.empty());
      add_sep(m);
      add_item(m, CMD_SEEK_BACK_5, L"Seek Back 5 s", false, hasMedia);
      add_item(m, CMD_SEEK_BACK_15, L"Seek Back 15 s", false, hasMedia);
      add_item(m, CMD_SEEK_BACK_30, L"Seek Back 30 s", false, hasMedia);
      add_item(m, CMD_SEEK_FORWARD_5, L"Seek Forward 5 s", false, hasMedia);
      add_item(m, CMD_SEEK_FORWARD_15, L"Seek Forward 15 s", false, hasMedia);
      add_item(m, CMD_SEEK_FORWARD_30, L"Seek Forward 30 s", false, hasMedia);
      add_sep(m);
      add_item(m, CMD_STEP_BACK, L"Step Back One Frame", false, hasMedia);
      add_item(m, CMD_STEP_FORWARD, L"Step Forward One Frame", false, hasMedia);
      add_sep(m);
      HMENU speed = new_menu();
      for (int i = 0; i < kSpeedCount; ++i)
        add_item(speed, CMD_SPEED_BASE + (UINT)i, format_speed(kSpeeds[i]), speed_index(playSpeed) == i);
      add_sep(speed);
      add_item(speed, CMD_SPEED_UP, L"Faster");
      add_item(speed, CMD_SPEED_DOWN, L"Slower");
      add_item(speed, CMD_SPEED_NORMAL, L"Normal Speed");
      add_sub(m, speed, L"Playback Speed");
      HMENU ab = new_menu();
      add_item(ab, CMD_AB_SET_A, abA >= 0 ? L"Set A (now " + ftime(abA - tstart) + L")" : L"Set A at Current Position");
      add_item(ab, CMD_AB_SET_B, abB >= 0 ? L"Set B (now " + ftime(abB - tstart) + L")" : L"Set B at Current Position");
      add_item(ab, CMD_AB_TOGGLE, L"Loop A-B", abLoopActive, abA >= 0 && abB > abA);
      add_item(ab, CMD_AB_CLEAR, L"Clear A-B", false, abA >= 0 || abB >= 0);
      add_sub(m, ab, L"A-B Loop");
      HMENU repeat = new_menu();
      add_item(repeat, CMD_REPEAT_OFF, L"Repeat Off", repeatMode == 0);
      add_item(repeat, CMD_REPEAT_ONE, L"Repeat Current File", repeatMode == 1);
      add_item(repeat, CMD_REPEAT_ALL, L"Repeat Playlist", repeatMode == 2);
      add_sep(repeat);
      add_item(repeat, CMD_SHUFFLE, L"Shuffle", shuffleMode);
      add_sub(m, repeat, L"Repeat / Shuffle");
      add_sep(m);
      add_item(m, CMD_JUMP_TIME, L"Jump to Time...", false, hasMedia);
      break;
    }
    case 2: {  // Video
      HMENU aspect = new_menu();
      const wchar_t* an[] = {L"Auto (source)", L"16:9", L"16:10", L"4:3", L"1:1"};
      for (int i = 0; i < 5; ++i) add_item(aspect, CMD_ASPECT_BASE + (UINT)i, an[i], aspectMode == i);
      add_sep(aspect);
      add_item(aspect, CMD_ASPECT_CUSTOM, L"Custom Aspect...", aspectMode == 5);
      add_sub(m, aspect, L"Aspect Ratio");
      HMENU crop = new_menu();
      const wchar_t* cn[] = {L"None", L"16:9", L"4:3"};
      for (int i = 0; i < 3; ++i) add_item(crop, CMD_CROP_BASE + (UINT)i, cn[i], cropMode == i);
      add_sep(crop);
      add_item(crop, CMD_CROP_CUSTOM, L"Custom Crop...", cropMode == 3);
      add_sub(m, crop, L"Crop");
      HMENU zoom = new_menu();
      const int zcmd[] = {0, 1, 3, 4};
      const wchar_t* zn[] = {L"Fit to Window", L"50%", L"200%", L"Fill Window (crop)"};
      for (int i = 0; i < 4; ++i) {
        int z = zcmd[i];
        bool on = z == 4 ? zoomMode == 4 : zoomMode != 4 && zoomFactor == (z == 1 ? 0.5 : z == 3 ? 2.0 : 1.0);
        add_item(zoom, CMD_ZOOM_BASE + (UINT)z, zn[i], on);
      }
      add_sub(m, zoom, L"Zoom");
      HMENU deint = new_menu();
      const wchar_t* dn[] = {L"Off", L"Auto (interlaced frames)", L"Force On"};
      for (int i = 0; i < 3; ++i) add_item(deint, CMD_DEINT_BASE + (UINT)i, dn[i], deintMode.load() == i);
      add_sub(m, deint, L"Deinterlace");
      add_sep(m);
      add_item(m, CMD_COLOR_ADJUST, L"Color Adjustments...");
      add_item(m, CMD_COLOR_INFO, L"Reset Color Adjustments");
      HMENU filters = new_menu();
      add_item(filters, CMD_VIDEO_FILTER_BASE, L"Sharpen", videoSharpen.load());
      add_item(filters, CMD_VIDEO_FILTER_BASE + 1, L"Denoise", videoDenoise.load());
      add_sub(m, filters, L"Video Filters");
      add_sep(m);
      add_item(m, CMD_TAKE_SCREENSHOT, L"Take Screenshot", false, lastf != nullptr);
      HMENU snap = new_menu();
      const wchar_t* sn[] = {L"PNG", L"JPEG", L"BMP"};
      for (int i = 0; i < 3; ++i) add_item(snap, CMD_SNAPSHOT_BASE + (UINT)i, sn[i], snapshotFormat == i);
      add_sub(m, snap, L"Screenshot Format");
      HMENU vt = new_menu();
      auto vstreams = media_streams(AVMEDIA_TYPE_VIDEO);
      if (vstreams.empty()) add_item(vt, 0, L"(no video tracks)", false, false);
      else for (size_t i = 0; i < vstreams.size(); ++i)
        add_item(vt, CMD_VIDEO_TRACK_BASE + (UINT)i, track_label(vstreams[i]), vi == vstreams[i]);
      add_sub(m, vt, L"Video Track");
      add_sep(m);
      add_item(m, CMD_VIDEO_STATS, L"Video Statistics...", false, hasMedia);
      break;
    }
    case 3: {  // Audio
      HMENU at = new_menu();
      auto astreams = media_streams(AVMEDIA_TYPE_AUDIO);
      if (astreams.empty()) add_item(at, 0, L"(no audio tracks)", false, false);
      else for (size_t i = 0; i < astreams.size(); ++i)
        add_item(at, CMD_AUDIO_TRACK_BASE + (UINT)i, track_label(astreams[i]), ai == astreams[i]);
      add_sub(m, at, L"Audio Track");
      HMENU devices = new_menu();
      int nd = (int)waveOutGetNumDevs();
      add_item(devices, CMD_AUDIO_DEVICE_BASE, audio_device_label(0), audioDevice < 0);
      for (int i = 1; i <= nd; ++i)
        add_item(devices, CMD_AUDIO_DEVICE_BASE + (UINT)i, audio_device_label(i), audioDevice == i - 1);
      if (nd == 0) add_item(devices, 0, L"(no waveOut devices)", false, false);
      add_sub(m, devices, L"Audio Device");
      add_sep(m);
      HMENU volume = new_menu();
      for (int i = 0; i < 6; ++i) add_item(volume, CMD_VOLUME_BASE + (UINT)i, std::to_wstring(kVolumeSteps[i]) + L"%", vol == kVolumeSteps[i]);
      add_sub(m, volume, L"Volume");
      add_item(m, CMD_MUTE, L"Mute", muted);
      HMENU delay = new_menu();
      for (int i = 0; i < 9; ++i)
        add_item(delay, CMD_AUDIO_DELAY_BASE + (UINT)i, format_delay(kAudioDelays[i]), std::fabs(audioDelay - kAudioDelays[i]) < 0.005);
      add_sep(delay);
      add_item(delay, CMD_AUDIO_DELAY_BASE + 9, L"Custom Delay...");
      add_sub(m, delay, L"Audio Delay");
      HMENU channels = new_menu();
      const wchar_t* chn[] = {L"Auto", L"Stereo", L"Mono", L"5.1 downmix to stereo"};
      for (int i = 0; i < 4; ++i) add_item(channels, CMD_CHANNELS_BASE + (UINT)i, chn[i], audioChannelMode.load() == i);
      add_sub(m, channels, L"Channels");
      add_sep(m);
      add_item(m, CMD_AUDIO_VIS, L"Audio Visualization", audioVisualization);
      add_item(m, CMD_AUDIO_MONITOR, L"Audio Monitor...", hMonitor != nullptr);
      add_item(m, CMD_EQUALIZER, L"Equalizer...");
      add_item(m, CMD_NORMALIZE, L"Normalize Volume", normalizeVolume.load());
      HMENU presets = new_menu();
      const wchar_t* pn[] = {L"Flat", L"Bass Boost", L"Vocal", L"Treble Boost", L"Loudness"};
      for (int i = 0; i < 5; ++i) add_item(presets, CMD_AUDIO_FILTER_BASE + (UINT)i, pn[i]);
      add_sub(m, presets, L"Audio Presets");
      break;
    }
    case 4: {  // Subtitles
      add_item(m, CMD_SUB_DISABLE, L"Disable Subtitles", !subsEnabled, subsEnabled);
      HMENU tracks = new_menu();
      auto sstreams = media_streams(AVMEDIA_TYPE_SUBTITLE);
      if (sstreams.empty()) add_item(tracks, 0, L"(no embedded subtitle tracks)", false, false);
      else for (size_t i = 0; i < sstreams.size(); ++i)
        add_item(tracks, CMD_SUBTITLE_TRACK_BASE + (UINT)i, track_label(sstreams[i]),
                 subsEnabled && subExternalPath.empty() && subStream == sstreams[i]);
      if (!subExternalPath.empty()) {
        add_sep(tracks);
        add_item(tracks, 0, L"External: " + shorten_w(display_name(subExternalPath), 56), true, false);
      }
      add_sub(m, tracks, L"Subtitle Track");
      add_item(m, CMD_SUB_LOAD, L"Load Subtitle File...");
      add_sep(m);
      HMENU delay = new_menu();
      for (int i = 0; i < 9; ++i)
        add_item(delay, CMD_SUB_DELAY_BASE + (UINT)i, format_delay(kSubDelays[i]), std::fabs(subDelay - kSubDelays[i]) < 0.005);
      add_sep(delay);
      add_item(delay, CMD_SUB_DELAY_BASE + 9, L"Custom Delay...");
      add_sub(m, delay, L"Subtitle Delay");
      HMENU size = new_menu();
      const wchar_t* szn[] = {L"Small", L"Medium", L"Large", L"Custom..."};
      for (int i = 0; i < 4; ++i) add_item(size, CMD_SUB_SIZE_BASE + (UINT)i, szn[i], subSizeMode == i);
      add_sub(m, size, L"Subtitle Size");
      HMENU pos = new_menu();
      const wchar_t* psn[] = {L"Bottom", L"Top", L"Custom..."};
      for (int i = 0; i < 3; ++i) add_item(pos, CMD_SUB_POS_BASE + (UINT)i, psn[i], subPosMode == i);
      add_sub(m, pos, L"Subtitle Position");
      add_item(m, CMD_SUB_COLOR, L"Subtitle Color...");
      HMENU enc = new_menu();
      const wchar_t* en[] = {L"Auto Detect", L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"Windows-1251", L"Windows-1252"};
      for (int i = 0; i < 6; ++i) add_item(enc, CMD_SUB_ENCODING_BASE + (UINT)i, en[i], subEncoding == i);
      add_sub(m, enc, L"Text Encoding");
      HMENU style = new_menu();
      add_item(style, CMD_SUB_STYLE, L"Outline", subOutline);
      add_item(style, CMD_SUB_STYLE + 1, L"Background", subBackground);
      add_sep(style);
      add_item(style, CMD_SUB_STYLE + 2, L"Font...");
      add_sub(m, style, L"Style");
      break;
    }
    case 5: {  // View
      add_item(m, CMD_VIEW_FULLSCREEN, L"Fullscreen", fs);
      add_item(m, CMD_VIEW_COMPACT, L"Compact Controls", compactMode);
      add_item(m, CMD_VIEW_ONTOP, L"Always on Top", alwaysOnTop);
      add_item(m, CMD_VIEW_PLAYLIST, L"Playlist...");
      add_item(m, CMD_VIEW_MEDIA_INFO, L"Media Information...", false, hasMedia);
      add_sep(m);
      add_item(m, CMD_VIEW_CONTROLS, L"Show Controls", showControls);
      add_item(m, CMD_VIEW_STATUS, L"Show Status Bar", showStatusBar);
      add_item(m, CMD_VIEW_STATS, L"Show Statistics", statsVisible);
      add_sep(m);
      HMENU scales = new_menu();
      const int pct[] = {75, 100, 125, 150, 200};
      for (int i = 0; i < 5; ++i) add_item(scales, CMD_UI_SCALE_BASE + (UINT)i, std::to_wstring(pct[i]) + L"%", std::fabs(uiScale - kUiScales[i]) < 0.001);
      add_sub(m, scales, L"Interface Scale");
      HMENU themes = new_menu();
      add_item(themes, CMD_THEME_BASE, L"Light", themeMode == 0);
      add_item(themes, CMD_THEME_BASE + 1, L"Dark", themeMode == 1);
      add_item(themes, CMD_THEME_BASE + 2, L"Follow Windows", themeMode == 2);
      add_sub(m, themes, L"Theme");
      add_item(m, CMD_RESET_LAYOUT, L"Reset Layout");
      break;
    }
    case 6: {  // Tools
      add_item(m, CMD_EDIT_PHOTO, L"Photo Editor...", false, mediaKind == MK_IMAGE && !curPath.empty());
      add_item(m, CMD_EDIT_AUDIO, L"Audio Editor...", false, mediaKind == MK_AUDIO && !curPath.empty());
      add_item(m, CMD_EDIT_VIDEO, L"Video Editor...", false, mediaKind == MK_VIDEO && !curPath.empty());
      add_sep(m);
      add_item(m, CMD_MEDIA_INFO, L"Media Information...", false, hasMedia);
      add_item(m, CMD_CODEC_INFO, L"Codec Information...", false, hasMedia);
      add_sep(m);
      add_item(m, CMD_PERF_MONITOR, L"Performance Monitor...");
      add_item(m, CMD_DROPPED, L"Dropped Frames...");
      add_sep(m);
      HMENU dec = new_menu();
      const wchar_t* dcn[] = {L"Auto (recommended)", L"Software", L"Hardware"};
      for (int i = 0; i < 3; ++i) add_item(dec, CMD_DECODER_BASE + (UINT)i, dcn[i], decoderBackend == i);
      add_sub(m, dec, L"Decoder Backend");
      add_item(m, CMD_CACHE_SETTINGS, L"Cache Settings...");
      add_item(m, CMD_PRERENDER, L"Pre-render Frames", preRender);
      add_sep(m);
      bool local = !curPath.empty() && curPath.find(L"://") == std::wstring::npos;
      add_item(m, CMD_CREATE_PROXY, L"Create Proxy...", false, local);
      add_item(m, CMD_TRANSCODE, L"Transcode...", false, local);
      add_item(m, CMD_CANCEL_FFMPEG, L"Cancel FFmpeg Job", false, ffmpegJobRunning.load());
      add_item(m, CMD_CLEAR_CACHE, L"Clear Cache");
      add_sep(m);
      add_item(m, CMD_EXPORT_LOG, L"Export Debug Log...");
      break;
    }
  }
  return m;
}

void handle_menu_command(UINT cmd) {
  // Dynamic ranges first: recent files, tracks, devices, speeds, presets and scales.
  if (cmd >= CMD_RECENT_BASE && cmd < CMD_RECENT_BASE + CMD_RECENT_MAX) {
    int i = (int)(cmd - CMD_RECENT_BASE);
    if (i >= 0 && i < (int)recent.size()) start_playlist({recent[i]}, 0);
    return;
  }
  if (cmd == CMD_RECENT_BASE + CMD_RECENT_MAX) { recent.clear(); save_recent(); return; }
  if (cmd >= CMD_SPEED_BASE && cmd < CMD_SPEED_BASE + kSpeedCount) { set_speed(kSpeeds[cmd - CMD_SPEED_BASE]); return; }
  if (cmd >= CMD_ASPECT_BASE && cmd < CMD_ASPECT_CUSTOM) {
    save_aspect((int)(cmd - CMD_ASPECT_BASE));
    if (lastf) draw();
    return;
  }
  if (cmd >= CMD_CROP_BASE && cmd < CMD_CROP_CUSTOM) {
    save_crop((int)(cmd - CMD_CROP_BASE));
    if (lastf) draw();
    return;
  }
  if (cmd >= CMD_ZOOM_BASE && cmd < CMD_ZOOM_BASE + 5) {
    int i = (int)(cmd - CMD_ZOOM_BASE);
    if (i == 4) {
      zoomMode = 4;
      vyk::set("video.scale", "Fill");
    } else {
      zoomMode = 0;
      zoomFactor = i == 1 ? 0.5 : i == 3 ? 2.0 : 1.0;
      vyk::set("video.scale", "Fit");
      vyk::set("video.zoom", std::to_string((int)std::lround(zoomFactor * 100.0)));
    }
    if (lastf) draw();
    return;
  }
  if (cmd >= CMD_DEINT_BASE && cmd < CMD_DEINT_BASE + 3) {
    static const char* names[] = {"Off", "Auto", "On"};
    deintMode = (int)(cmd - CMD_DEINT_BASE);
    vyk::set("video.deinterlace", names[deintMode.load()]);
    videoFilterVersion++;
    return;
  }
  if (cmd >= CMD_VIDEO_FILTER_BASE && cmd < CMD_VIDEO_FILTER_BASE + 2) {
    if (cmd == CMD_VIDEO_FILTER_BASE) videoSharpen = !videoSharpen; else videoDenoise = !videoDenoise;
    vyk::set("video.sharpen", videoSharpen ? "1" : "0");
    vyk::set("video.denoise", videoDenoise ? "1" : "0");
    videoFilterVersion++;
    return;
  }
  if (cmd >= CMD_SNAPSHOT_BASE && cmd < CMD_SNAPSHOT_BASE + 3) { snapshotFormat = (int)(cmd - CMD_SNAPSHOT_BASE); return; }
  if (cmd >= CMD_VIDEO_TRACK_BASE && cmd < CMD_VIDEO_TRACK_BASE + 64) {
    auto v = media_streams(AVMEDIA_TYPE_VIDEO);
    int i = (int)(cmd - CMD_VIDEO_TRACK_BASE);
    if (i >= 0 && i < (int)v.size()) { wantVideo = v[i]; reopen_current(true); }
    return;
  }
  if (cmd >= CMD_AUDIO_TRACK_BASE && cmd < CMD_VOLUME_BASE) {
    auto v = media_streams(AVMEDIA_TYPE_AUDIO);
    int i = (int)(cmd - CMD_AUDIO_TRACK_BASE);
    if (i >= 0 && i < (int)v.size()) { wantAudio = v[i]; reopen_current(true); }
    return;
  }
  if (cmd >= CMD_VOLUME_BASE && cmd < CMD_VOLUME_BASE + 6) { set_vol(kVolumeSteps[cmd - CMD_VOLUME_BASE]); return; }
  if (cmd >= CMD_AUDIO_DELAY_BASE && cmd <= CMD_AUDIO_DELAY_BASE + 9) {
    int i = (int)(cmd - CMD_AUDIO_DELAY_BASE);
    if (i < 9) audioDelay = kAudioDelays[i];
    else {
      std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%+.2f", audioDelay); v = b;
      if (prompt_text(L"Audio Delay", L"Delay in seconds (positive delays the audio):", v)) {
        double d;
        if (parse_double_text(v, d)) audioDelay = std::clamp(d, -10.0, 10.0);
      }
    }
    return;
  }
  if (cmd >= CMD_CHANNELS_BASE && cmd < CMD_CHANNELS_BASE + 4) { audioChannelMode = (int)(cmd - CMD_CHANNELS_BASE); return; }
  if (cmd >= CMD_AUDIO_FILTER_BASE && cmd < CMD_AUDIO_FILTER_BASE + 5) {
    switch (cmd - CMD_AUDIO_FILTER_BASE) {
      case 0: eqLowDb = 0; eqMidDb = 0; eqHighDb = 0; break;
      case 1: eqLowDb = 8; eqMidDb = 1; eqHighDb = -2; break;
      case 2: eqLowDb = -3; eqMidDb = 5; eqHighDb = 2; break;
      case 3: eqLowDb = -2; eqMidDb = 0; eqHighDb = 8; break;
      default: eqLowDb = 4; eqMidDb = 1; eqHighDb = 3; break;
    }
    eqVersion++;
    return;
  }
  if (cmd >= CMD_AUDIO_DEVICE_BASE && cmd < CMD_AUDIO_DEVICE_BASE + 128) {
    int i = (int)(cmd - CMD_AUDIO_DEVICE_BASE);
    int nd = (int)waveOutGetNumDevs();
    if (i == 0 || i <= nd) {
      audioDevice = i == 0 ? -1 : i - 1;
      if (fmt) reopen_current(true);
    }
    return;
  }
  if (cmd >= CMD_SUBTITLE_TRACK_BASE && cmd < CMD_SUBTITLE_TRACK_BASE + 64) {
    auto v = media_streams(AVMEDIA_TYPE_SUBTITLE);
    int i = (int)(cmd - CMD_SUBTITLE_TRACK_BASE);
    if (i >= 0 && i < (int)v.size()) load_subtitles(v[i], L"", true);
    return;
  }
  if (cmd >= CMD_SUB_DELAY_BASE && cmd <= CMD_SUB_DELAY_BASE + 9) {
    int i = (int)(cmd - CMD_SUB_DELAY_BASE);
    if (i < 9) subDelay = kSubDelays[i];
    else {
      std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%+.2f", subDelay); v = b;
      if (prompt_text(L"Subtitle Delay", L"Delay in seconds (positive shows subtitles later):", v)) {
        double d;
        if (parse_double_text(v, d)) subDelay = std::clamp(d, -60.0, 60.0);
      }
    }
    lastSubText.clear(); subtitle_tick();
    return;
  }
  if (cmd >= CMD_SUB_SIZE_BASE && cmd < CMD_SUB_SIZE_BASE + 4) {
    int i = (int)(cmd - CMD_SUB_SIZE_BASE);
    subSizeMode = i;
    if (i == 3) {
      std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%.2f", subSizeCustom); v = b;
      if (prompt_text(L"Subtitle Size", L"Size multiplier (0.3 to 4.0):", v)) {
        double d; if (parse_double_text(v, d)) subSizeCustom = std::clamp(d, 0.3, 4.0);
      }
    }
    subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
    return;
  }
  if (cmd >= CMD_SUB_POS_BASE && cmd < CMD_SUB_POS_BASE + 3) {
    int i = (int)(cmd - CMD_SUB_POS_BASE);
    subPosMode = i;
    if (i == 2) {
      std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%.1f", subPosCustom); v = b;
      if (prompt_text(L"Subtitle Position", L"Distance from the bottom, in percent (0 to 95):", v)) {
        double d; if (parse_double_text(v, d)) subPosCustom = std::clamp(d, 0.0, 95.0);
      }
    }
    subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
    return;
  }
  if (cmd >= CMD_SUB_ENCODING_BASE && cmd < CMD_SUB_ENCODING_BASE + 6) {
    subEncoding = (int)(cmd - CMD_SUB_ENCODING_BASE);
    if (!subExternalPath.empty()) load_subtitles(-1, subExternalPath, true);
    return;
  }
  if (cmd >= CMD_UI_SCALE_BASE && cmd < CMD_UI_SCALE_BASE + 5) {
    uiScale = kUiScales[cmd - CMD_UI_SCALE_BASE];
    apply_ui_fonts();
    layout();
    subtitle_tick();
    if (lastf) draw();
    return;
  }
  if (cmd >= CMD_THEME_BASE && cmd < CMD_THEME_BASE + 3) { apply_theme_mode((int)(cmd - CMD_THEME_BASE)); return; }
  if (cmd >= CMD_DECODER_BASE && cmd < CMD_DECODER_BASE + 3) {
    decoderBackend = (int)(cmd - CMD_DECODER_BASE);
    vyk::set("hw.enabled", "1");
    vyk::set("dec.forceSoftware", decoderBackend == 1 ? "1" : "0");
    vyk::set("dec.forceHardware", decoderBackend == 2 ? "1" : "0");
    if (fmt) reopen_current(true);
    return;
  }

  switch (cmd) {
    case CMD_FILE_OPEN: open_dialog(); break;
    case CMD_FILE_FOLDER: open_folder_dialog(); break;
    case CMD_FILE_MULTI: open_multiple_dialog(); break;
    case CMD_FILE_DISC: open_disc_dialog(); break;
    case CMD_FILE_NETWORK: open_network_dialog(); break;
    case CMD_FILE_SAVE_AS: save_frame(true); break;
    case CMD_FILE_SCREENSHOTS: {
      std::wstring dir = screenshots_dir();
      ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    }
    case CMD_FILE_PREFS: show_settings(); break;
    case CMD_FILE_EXIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;

    case CMD_PLAY_PAUSE: if (fmt) toggle_pause(); else open_dialog(); break;
    case CMD_STOP:
      if (fmt) { set_pause(true); seek_to(tstart, 0, true); finished = false; }
      break;
    case CMD_PREV: prev_track(); break;
    case CMD_NEXT: next_track(true); break;
    case CMD_SEEK_BACK_5: seek_to(curT - 5); break;
    case CMD_SEEK_BACK_15: seek_to(curT - 15); break;
    case CMD_SEEK_BACK_30: seek_to(curT - 30); break;
    case CMD_SEEK_FORWARD_5: seek_to(curT + 5); break;
    case CMD_SEEK_FORWARD_15: seek_to(curT + 15); break;
    case CMD_SEEK_FORWARD_30: seek_to(curT + 30); break;
    case CMD_STEP_FORWARD: step(1); break;
    case CMD_STEP_BACK: step(-1); break;
    case CMD_SPEED_UP: set_speed(kSpeeds[std::min(kSpeedCount - 1, speed_index(playSpeed) + 1)]); break;
    case CMD_SPEED_DOWN: set_speed(kSpeeds[std::max(0, speed_index(playSpeed) - 1)]); break;
    case CMD_SPEED_NORMAL: set_speed(1.0); break;
    case CMD_AB_SET_A:
      if (fmt) {
        abA = curT;
        if (abB >= 0 && abB <= abA) abB = -1;
        abLoopActive = false;
      }
      break;
    case CMD_AB_SET_B:
      if (fmt) {
        if (abA < 0) abA = tstart;
        abB = curT;
        if (abB <= abA) {
          show_info(L"A-B Loop", L"B must be later than A.");
          abB = -1;
        } else abLoopActive = true;
      }
      break;
    case CMD_AB_TOGGLE:
      if (abA >= 0 && abB > abA) abLoopActive = !abLoopActive;
      else show_info(L"A-B Loop", L"Set both A and B first.");
      break;
    case CMD_AB_CLEAR: abA = abB = -1; abLoopActive = false; break;
    case CMD_REPEAT_OFF: choose_repeat(0); break;
    case CMD_REPEAT_ONE: choose_repeat(1); break;
    case CMD_REPEAT_ALL: choose_repeat(2); break;
    case CMD_SHUFFLE:
      shuffleMode = !shuffleMode;
      vyk::set("play.shuffle", shuffleMode ? "1" : "0");
      break;
    case CMD_JUMP_TIME:
      if (fmt) {
        std::wstring v = L"0:00";
        if (prompt_text(L"Jump to Time", L"Enter a time (seconds, mm:ss or hh:mm:ss):", v)) {
          double t;
          if (parse_clock_text(v, t)) seek_to(tstart + std::max(0.0, t), 0, true);
        }
      }
      break;

    case CMD_ASPECT_CUSTOM:
      if (fmt) {
        std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%.3f", customAspect); v = b;
        if (prompt_text(L"Custom Aspect Ratio", L"Aspect ratio (for example 2.35):", v)) {
          double d;
          if (parse_double_text(v, d) && d >= 0.1 && d <= 10.0) {
            customAspect = d;
            save_aspect(5);
            if (lastf) draw();
          }
        }
      }
      break;
    case CMD_CROP_CUSTOM:
      if (fmt) {
        std::wstring v; wchar_t b[32]; swprintf(b, 32, L"%.3f", customCrop); v = b;
        if (prompt_text(L"Custom Crop", L"Crop aspect ratio (for example 2.35):", v)) {
          double d;
          if (parse_double_text(v, d) && d >= 0.1 && d <= 10.0) {
            customCrop = d;
            save_crop(3);
            if (lastf) draw();
          }
        }
      }
      break;
    case CMD_COLOR_ADJUST: show_color_adjustments(); break;
    case CMD_COLOR_INFO:
      brightness = 0; contrast = saturation = gamma = 1;
      vyk::set("video.brightness", "0");
      vyk::set("video.contrast", "1");
      vyk::set("video.saturation", "1");
      vyk::set("video.gamma", "1");
      if (lastf) draw();
      break;
    case CMD_VIDEO_STATS: show_video_stats(); break;
    case CMD_TAKE_SCREENSHOT: save_frame(false); break;

    case CMD_MUTE: toggle_mute(); break;
    case CMD_AUDIO_VIS:
      audioVisualization = !audioVisualization;
      vyk::set("audio.visualization", audioVisualization ? "1" : "0");
      layout();
      if (hBar) InvalidateRect(hBar, nullptr, TRUE);
      break;
    case CMD_AUDIO_MONITOR: show_audio_monitor(); break;
    case CMD_EQUALIZER: show_equalizer(); break;
    case CMD_NORMALIZE:
      normalizeVolume = !normalizeVolume.load();
      vyk::set("audio.normalize", normalizeVolume.load() ? "1" : "0");
      break;

    case CMD_SUB_LOAD: {
      wchar_t file[32768]{};
      OPENFILENAMEW o{sizeof o};
      o.hwndOwner = hwnd; o.lpstrFile = file; o.nMaxFile = 32768;
      o.lpstrFilter = L"Subtitle files\0*.srt;*.vtt;*.ass;*.ssa;*.sub;*.txt\0All files\0*.*\0";
      o.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER;
      if (GetOpenFileNameW(&o)) load_subtitles(-1, file, true);
      break;
    }
    case CMD_SUB_DISABLE:
      subCues.clear(); subsEnabled = false; subStream = -1; subExternalPath.clear();
      vyk::set("sub.enabled", "0");
      hide_subtitle_overlay();
      break;
    case CMD_SUB_COLOR: {
      static COLORREF custom[16]{};
      CHOOSECOLORW cc{sizeof cc};
      cc.hwndOwner = hwnd; cc.rgbResult = subColor; cc.lpCustColors = custom;
      cc.Flags = CC_FULLOPEN | CC_RGBINIT;
      if (ChooseColorW(&cc)) {
        subColor = cc.rgbResult;
        wchar_t b[10];
        swprintf(b, 10, L"#%02X%02X%02X", GetRValue(subColor), GetGValue(subColor), GetBValue(subColor));
        vyk::set("sub.color", to_utf8(b));
        subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
      }
      break;
    }
    case CMD_SUB_STYLE:
      subOutline = !subOutline;
      vyk::set("sub.outline", subOutline ? "1" : "0");
      subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
      break;
    case CMD_SUB_STYLE + 1:
      subBackground = !subBackground;
      vyk::set("sub.background", subBackground ? "1" : "0");
      subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
      break;
    case CMD_SUB_STYLE + 2: {
      std::wstring v = subFontFace;
      if (prompt_text(L"Subtitle Font", L"Font face (for example Segoe UI):", v) && !v.empty()) {
        subFontFace = v;
        vyk::set("sub.font", to_utf8(v));
        subStyleVersion++; lastSubStyleKey = 0; subtitle_tick();
      }
      break;
    }

    case CMD_VIEW_FULLSCREEN: toggle_fs(); break;
    case CMD_VIEW_COMPACT:
      compactMode = !compactMode;
      vyk::set("ui.compact", compactMode ? "1" : "0");
      layout();
      break;
    case CMD_VIEW_ONTOP:
      alwaysOnTop = !alwaysOnTop;
      vyk::set("win.alwaysOnTop", alwaysOnTop ? "1" : "0");
      SetWindowPos(hwnd, alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
      break;
    case CMD_VIEW_PLAYLIST: show_playlist(); break;
    case CMD_VIEW_MEDIA_INFO: show_media_information(false); break;
    case CMD_VIEW_CONTROLS: showControls = !showControls; layout(); break;
    case CMD_VIEW_STATUS: showStatusBar = !showStatusBar; layout(); break;
    case CMD_VIEW_STATS: toggle_stats(); break;
    case CMD_RESET_LAYOUT:
      showControls = true; showStatusBar = false; compactMode = false; alwaysOnTop = false; uiScale = 1.0;
      vyk::set("ui.compact", "0");
      vyk::set("win.alwaysOnTop", "0");
      vyk::set("ui.scale", "100");
      SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
      apply_ui_fonts();
      layout();
      if (lastf) draw();
      InvalidateRect(hwnd, nullptr, TRUE);
      break;

    case CMD_MEDIA_INFO: show_media_information(false); break;
    case CMD_CODEC_INFO: show_media_information(true); break;
    case CMD_PERF_MONITOR: show_performance_monitor(); break;
    case CMD_DROPPED: {
      std::wstring s = L"Dropped frames: " + std::to_wstring(dropped.load()) +
                       L"\nDecode-late: " + std::to_wstring(dropDecodeLate.load()) +
                       L"\nQueue-late: " + std::to_wstring(dropQueueLate.load());
      show_info(L"Dropped Frames", s);
      break;
    }    case CMD_CACHE_SETTINGS: show_cache_settings(); break;
    case CMD_PRERENDER:
      preRender = !preRender;
      vyk::set("cache.preRender", preRender ? "1" : "0");
      if (fmt) {
        std::lock_guard<std::mutex> l(mtx);
        if (preRender) qmax = std::min<size_t>(64, qmax + 4);
        else qmax = std::max<size_t>(2, qmax - 4);
      }
      cv.notify_all();
      break;
    case CMD_CREATE_PROXY: create_proxy(); break;
    case CMD_TRANSCODE: transcode_media(); break;
    case CMD_CANCEL_FFMPEG: cancel_ffmpeg_job(); break;
    case CMD_CLEAR_CACHE: clear_cache(); break;
    case CMD_EXPORT_LOG: export_debug_log(); break;
    case CMD_EDIT_PHOTO: show_photo_editor(); break;
    case CMD_EDIT_AUDIO: show_audio_editor(); break;
    case CMD_EDIT_VIDEO: show_video_editor(); break;
  }
}
