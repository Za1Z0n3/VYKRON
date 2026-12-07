#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings_internal.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vyk {
namespace {

struct KA { const char* id; const char* name; };
const KA kActions[] = {
    {"play_pause", "Play / Pause"},
    {"stop", "Stop"},
    {"prev", "Previous file"},
    {"next", "Next file"},
    {"seek_back", "Seek backward"},
    {"seek_fwd", "Seek forward"},
    {"seek_back_alt", "Seek backward (alt)"},
    {"seek_fwd_alt", "Seek forward (alt)"},
    {"step_back", "Previous frame"},
    {"step_fwd", "Next frame"},
    {"vol_up", "Volume up"},
    {"vol_down", "Volume down"},
    {"mute", "Mute"},
    {"fullscreen", "Fullscreen"},
    {"stats", "Statistics"},
    {"screenshot", "Screenshot"},
    {"open", "Open file"},
    {"ab_a", "Set loop point A"},
    {"ab_b", "Set loop point B"},
    {"ab_toggle", "Toggle A-B loop"},
    {"repeat", "Cycle repeat mode"},
    {"shuffle", "Toggle shuffle"},
    {"speed_up", "Speed up"},
    {"speed_down", "Speed down"},
    {"speed_reset", "Normal speed"},
    {"subtitles", "Toggle subtitles"},
    {"audio_next", "Next audio track"},
    {"sub_next", "Next subtitle track"},
    {"aspect", "Cycle aspect ratio"},
    {"playlist", "Playlist"},
    {"settings", "Settings"},
    {"osd", "Toggle OSD"},
    {"ambient", "Ambient light"},
    {"quit", "Quit"},
};

double nowSec() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
  return s.substr(a, b - a);
}

std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

UINT vkFromName(const std::string& nameIn) {
  std::string n = lower(trim(nameIn));
  if (n.empty()) return 0;
  if (n.size() == 1) {
    char c = n[0];
    if (c >= 'a' && c <= 'z') return (UINT)toupper(c);
    if (c >= '0' && c <= '9') return (UINT)c;
    switch (c) {
      case ',': return VK_OEM_COMMA;
      case '.': return VK_OEM_PERIOD;
      case '/': return VK_OEM_2;
      case ';': return VK_OEM_1;
      case '\'': return VK_OEM_7;
      case '[': return VK_OEM_4;
      case ']': return VK_OEM_6;
      case '\\': return VK_OEM_5;
      case '-': return VK_OEM_MINUS;
      case '=': return VK_OEM_PLUS;
      case '`': return VK_OEM_3;
      default: return 0;
    }
  }
  if (n.size() >= 2 && n[0] == 'f' && isdigit((unsigned char)n[1])) {
    int num = atoi(n.c_str() + 1);
    if (num >= 1 && num <= 24) return VK_F1 + num - 1;
  }
  if (n.size() == 7 && n.compare(0, 6, "numpad") == 0 && isdigit((unsigned char)n[6]))
    return VK_NUMPAD0 + (n[6] - '0');
  static const struct { const char* n; UINT v; } map[] = {
      {"space", VK_SPACE}, {"enter", VK_RETURN}, {"return", VK_RETURN}, {"esc", VK_ESCAPE},
      {"escape", VK_ESCAPE}, {"tab", VK_TAB}, {"backspace", VK_BACK}, {"delete", VK_DELETE},
      {"del", VK_DELETE}, {"insert", VK_INSERT}, {"ins", VK_INSERT}, {"home", VK_HOME},
      {"end", VK_END}, {"pageup", VK_PRIOR}, {"pgup", VK_PRIOR}, {"pagedown", VK_NEXT},
      {"pgdn", VK_NEXT}, {"left", VK_LEFT}, {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN},
      {"comma", VK_OEM_COMMA}, {"period", VK_OEM_PERIOD}, {"slash", VK_OEM_2},
      {"backslash", VK_OEM_5}, {"semicolon", VK_OEM_1}, {"quote", VK_OEM_7},
      {"minus", VK_OEM_MINUS}, {"plus", VK_OEM_PLUS}, {"equal", VK_OEM_PLUS},
      {"bracketleft", VK_OEM_4}, {"bracketright", VK_OEM_6}, {"backtick", VK_OEM_3},
      {"grave", VK_OEM_3}, {"capslock", VK_CAPITAL}, {"numlock", VK_NUMLOCK},
      {"scrolllock", VK_SCROLL}, {"printscreen", VK_SNAPSHOT}, {"pause", VK_PAUSE},
      {"apps", VK_APPS}, {"multiply", VK_MULTIPLY}, {"add", VK_ADD}, {"subtract", VK_SUBTRACT},
      {"divide", VK_DIVIDE}, {"decimal", VK_DECIMAL}, {"mediaplay", VK_MEDIA_PLAY_PAUSE},
      {"medianext", VK_MEDIA_NEXT_TRACK}, {"mediaprev", VK_MEDIA_PREV_TRACK},
      {"mediastop", VK_MEDIA_STOP}, {"volumeup", VK_VOLUME_UP}, {"volumedown", VK_VOLUME_DOWN},
      {"volumemute", VK_VOLUME_MUTE}};
  for (const auto& e : map)
    if (n == e.n) return e.v;
  // Fall back to a virtual-key scan so unusual keys can still be typed by name.
  for (UINT vk = 1; vk < 255; ++vk) {
    wchar_t buf[64]{};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16;
    if (GetKeyNameTextW((LONG)scan, buf, 64) > 0 && lower(internal::w2u(buf)) == n) return vk;
  }
  return 0;
}

KeyChord parseChord(const std::string& raw) {
  KeyChord c;
  std::string s = trim(raw);
  if (s.size() > 2 && (s[0] == '2' || s[0] == '2') && (s[1] == 'x' || s[1] == 'X')) {
    c.dbl = true;
    s = trim(s.substr(2));
  }
  size_t pos = 0;
  while (pos < s.size()) {
    size_t plus = s.find('+', pos);
    std::string part = trim(s.substr(pos, plus == std::string::npos ? std::string::npos : plus - pos));
    std::string lp = lower(part);
    if (lp == "ctrl" || lp == "control") c.ctrl = true;
    else if (lp == "alt") c.alt = true;
    else if (lp == "shift") c.shift = true;
    else {
      UINT vk = vkFromName(part);
      if (vk) c.vk = vk;
    }
    if (plus == std::string::npos) break;
    pos = plus + 1;
  }
  return c;
}

struct Seq { std::vector<KeyChord> chords; };

std::vector<Seq> parseAlternatives(const std::string& text) {
  std::vector<Seq> out;
  std::string alt;
  auto flush = [&]() {
    Seq s;
    std::string token;
    for (size_t i = 0; i <= alt.size(); ++i) {
      char c = i < alt.size() ? alt[i] : ' ';
      if (c == ' ' || c == '\t') {
        if (!trim(token).empty()) {
          KeyChord k = parseChord(token);
          if (k.vk) s.chords.push_back(k);
        }
        token.clear();
      } else {
        token.push_back(c);
      }
    }
    if (!s.chords.empty()) out.push_back(std::move(s));
    alt.clear();
  };
  for (char c : text) {
    if (c == '|') flush();
    else alt.push_back(c);
  }
  flush();
  return out;
}

bool chordMatches(const KeyChord& c, UINT vk, bool ctrl, bool alt, bool shift) {
  return c.vk == vk && c.ctrl == ctrl && c.alt == alt && c.shift == shift;
}

bool repeatable(const std::string& a) {
  return a == "seek_back" || a == "seek_fwd" || a == "seek_back_alt" || a == "seek_fwd_alt" ||
         a == "step_back" || a == "step_fwd" || a == "vol_up" || a == "vol_down" || a == "speed_up" ||
         a == "speed_down";
}

struct Pending {
  bool valid = false;
  std::string action;
  size_t alt = 0, step = 0;
  double time = 0;
};
Pending gPending;
UINT gLastDblVk = 0;
double gLastDblTime = 0;
bool gLastDblCtrl = false, gLastDblAlt = false, gLastDblShift = false;

bool fire(const std::string& action) {
  if (internal::gHost.command) internal::gHost.command(action, "");
  return true;
}

bool macroHotkey(UINT vk, bool ctrl, bool alt, bool shift, bool repeat) {
  if (repeat) return false;
  if (!b("macros.enabled")) return false;
  auto& hk = internal::macroHotkeys();
  for (const auto& m : hk) {
    if (m.second.empty()) continue;
    auto alts = parseAlternatives(m.second);
    for (const auto& a : alts) {
      if (a.chords.size() == 1 && chordMatches(a.chords[0], vk, ctrl, alt, shift)) {
        internal::runMacroByName(m.first);
        return true;
      }
    }
  }
  return false;
}

}  // namespace

std::wstring vkName(UINT vk) {
  if (!vk) return L"None";
  if (vk >= 'A' && vk <= 'Z') return std::wstring(1, (wchar_t)vk);
  if (vk >= '0' && vk <= '9') return std::wstring(1, (wchar_t)vk);
  if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Numpad" + std::to_wstring(vk - VK_NUMPAD0);
  switch (vk) {
    case VK_SPACE: return L"Space";
    case VK_RETURN: return L"Enter";
    case VK_ESCAPE: return L"Esc";
    case VK_TAB: return L"Tab";
    case VK_BACK: return L"Backspace";
    case VK_DELETE: return L"Delete";
    case VK_INSERT: return L"Insert";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_PRIOR: return L"PageUp";
    case VK_NEXT: return L"PageDown";
    case VK_LEFT: return L"Left";
    case VK_RIGHT: return L"Right";
    case VK_UP: return L"Up";
    case VK_DOWN: return L"Down";
    case VK_OEM_COMMA: return L"Comma";
    case VK_OEM_PERIOD: return L"Period";
    case VK_OEM_1: return L"Semicolon";
    case VK_OEM_2: return L"Slash";
    case VK_OEM_3: return L"Backtick";
    case VK_OEM_4: return L"BracketLeft";
    case VK_OEM_5: return L"Backslash";
    case VK_OEM_6: return L"BracketRight";
    case VK_OEM_7: return L"Quote";
    case VK_OEM_MINUS: return L"Minus";
    case VK_OEM_PLUS: return L"Plus";
    case VK_CAPITAL: return L"CapsLock";
    case VK_SNAPSHOT: return L"PrintScreen";
    case VK_PAUSE: return L"Pause";
    case VK_MEDIA_PLAY_PAUSE: return L"MediaPlay";
    case VK_MEDIA_NEXT_TRACK: return L"MediaNext";
    case VK_MEDIA_PREV_TRACK: return L"MediaPrev";
    case VK_MEDIA_STOP: return L"MediaStop";
    case VK_VOLUME_UP: return L"VolumeUp";
    case VK_VOLUME_DOWN: return L"VolumeDown";
    case VK_VOLUME_MUTE: return L"VolumeMute";
  }
  wchar_t buf[64]{};
  UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16;
  if (GetKeyNameTextW((LONG)scan, buf, 64) > 0) return buf;
  swprintf(buf, 64, L"VK%u", vk);
  return buf;
}

std::string keyChordName(const KeyChord& c) {
  std::string s;
  if (c.dbl) s += "2x";
  if (c.ctrl) s += "Ctrl+";
  if (c.alt) s += "Alt+";
  if (c.shift) s += "Shift+";
  s += internal::w2u(vkName(c.vk));
  return s;
}

std::vector<KeyChord> parseBinding(const std::string& text) {
  std::vector<KeyChord> out;
  for (const auto& a : parseAlternatives(text))
    for (const auto& c : a.chords) out.push_back(c);
  return out;
}

const std::vector<std::pair<const char*, const char*>>& keyActions() {
  static std::vector<std::pair<const char*, const char*>> v;
  if (v.empty())
    for (const auto& a : kActions) v.emplace_back(a.id, a.name);
  return v;
}

std::string defaultBinding(const char* action) {
  const SDef* d = def(std::string("key.") + action);
  return d ? d->def : std::string();
}

std::string binding(const char* action) {
  return s((std::string("key.") + action).c_str());
}

void setBinding(const char* action, const std::string& text) {
  set((std::string("key.") + action).c_str(), text);
}

bool bindingConflict(const char* action, const std::string& text, std::string& other) {
  auto alts = parseAlternatives(text);
  if (alts.empty()) return false;
  KeyChord first = alts[0].chords[0];
  for (const auto& a : kActions) {
    if (std::string(action) == a.id) continue;
    auto b = parseAlternatives(binding(a.id));
    for (const auto& alt : b) {
      if (alt.chords.empty()) continue;
      const KeyChord& c = alt.chords[0];
      if (c.vk == first.vk && c.ctrl == first.ctrl && c.alt == first.alt && c.shift == first.shift &&
          c.dbl == first.dbl) {
        other = a.name;
        return true;
      }
    }
  }
  return false;
}

bool dispatchKey(UINT vk, bool ctrl, bool alt, bool shift, bool repeat) {
  if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return false;
  if (macroHotkey(vk, ctrl, alt, shift, repeat)) return true;
  double t = nowSec();

  if (gPending.valid && t - gPending.time > 1.5) gPending.valid = false;

  if (gPending.valid) {
    const SDef* d = def(std::string("key.") + gPending.action);
    if (d) {
      auto alts = parseAlternatives(binding(gPending.action.c_str()));
      if (gPending.alt < alts.size() && gPending.step < alts[gPending.alt].chords.size()) {
        const KeyChord& c = alts[gPending.alt].chords[gPending.step];
        if (chordMatches(c, vk, ctrl, alt, shift)) {
          gPending.step++;
          gPending.time = t;
          if (gPending.step >= alts[gPending.alt].chords.size()) {
            std::string a = gPending.action;
            gPending.valid = false;
            return fire(a);
          }
          return true;
        }
      }
    }
    gPending.valid = false;
  }

  for (const auto& a : kActions) {
    std::string id = a.id;
    if (repeat && !repeatable(id)) continue;
    auto alts = parseAlternatives(binding(a.id));
    for (size_t ai = 0; ai < alts.size(); ++ai) {
      const auto& seq = alts[ai];
      if (seq.chords.empty()) continue;
      const KeyChord& c = seq.chords[0];
      if (!chordMatches(c, vk, ctrl, alt, shift)) continue;
      if (c.dbl) {
        if (gLastDblVk == vk && gLastDblCtrl == ctrl && gLastDblAlt == alt && gLastDblShift == shift &&
            t - gLastDblTime < 0.45) {
          gLastDblVk = 0;
          return fire(id);
        }
        gLastDblVk = vk;
        gLastDblCtrl = ctrl;
        gLastDblAlt = alt;
        gLastDblShift = shift;
        gLastDblTime = t;
        continue;
      }
      if (seq.chords.size() == 1) return fire(id);
      gPending = {true, id, ai, 1, t};
      return true;
    }
  }
  return false;
}

bool dispatchMouse(const char* slot, bool dbl) {
  std::string key = std::string("mouse.") + (dbl ? "double" : slot);
  std::string v = s(key.c_str());
  if (v == "Nothing" || v.empty()) return false;
  std::string action;
  if (v == "Play / Pause") action = "play_pause";
  else if (v == "Fullscreen") action = "fullscreen";
  else if (v == "Toggle Controls") action = "toggle_controls";
  else if (v == "Seek") action = "seek_forward";
  else if (v == "Mute") action = "mute";
  else if (v == "Context Menu") action = "context_menu";
  else if (v == "Previous File") action = "prev";
  else if (v == "Next File") action = "next";
  else if (v == "Seek Back") action = "seek_back";
  else if (v == "Seek Forward") action = "seek_fwd";
  else return false;
  if (internal::gHost.command) internal::gHost.command(action, "");
  return true;
}

void applyKeyProfile(const std::string& profile) {
  if (profile == "Default") {
    for (const auto& a : kActions) setBinding(a.id, defaultBinding(a.id));
  } else if (profile == "VLC-like") {
    static const struct { const char* id; const char* b; } vlc[] = {
        {"play_pause", "Space"}, {"stop", "S"}, {"prev", "P"}, {"next", "N"}, {"seek_back", "Left"},
        {"seek_fwd", "Right"}, {"seek_back_alt", "Shift+Left"}, {"seek_fwd_alt", "Shift+Right"},
        {"step_back", "Shift+Left"}, {"step_fwd", "Shift+Right"}, {"vol_up", "Up"}, {"vol_down", "Down"},
        {"mute", "M"}, {"fullscreen", "F"}, {"stats", "Tab"}, {"screenshot", "Ctrl+Alt+S"},
        {"open", "Ctrl+O"}, {"ab_a", "A"}, {"ab_b", "B"}, {"ab_toggle", "Shift+A"}, {"repeat", "L"},
        {"shuffle", "R"}, {"speed_up", "]"}, {"speed_down", "["}, {"speed_reset", "Backspace"},
        {"subtitles", "V"}, {"audio_next", "Ctrl+Shift+A"}, {"sub_next", "Ctrl+Shift+S"},
        {"aspect", "Ctrl+Shift+R"}, {"playlist", "Ctrl+P"}, {"settings", "Ctrl+,"},
        {"osd", "Ctrl+Shift+O"}, {"ambient", "G"}, {"quit", "Ctrl+Q"}};
    for (const auto& a : kActions) setBinding(a.id, defaultBinding(a.id));
    for (const auto& v : vlc) setBinding(v.id, v.b);
  }
  set("input.profile", profile.c_str());
}

}  // namespace vyk
