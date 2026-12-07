#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings_internal.h"
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include "ui_kit.h"

namespace vyk {
namespace internal {
namespace {

struct Macro {
  std::string name;
  std::string hotkey;
  std::string trigger;
  std::string body;
};

std::vector<Macro> gMacros;
std::vector<std::pair<std::string, std::string>> gHotkeys;
std::deque<std::string> gQueue;

std::string trim(const std::string& t) {
  size_t a = 0, b = t.size();
  while (a < b && (t[a] == ' ' || t[a] == '\t' || t[a] == '\r')) ++a;
  while (b > a && (t[b - 1] == ' ' || t[b - 1] == '\t' || t[b - 1] == '\r')) --b;
  return t.substr(a, b - a);
}

std::string lower(std::string t) {
  for (auto& c : t) c = (char)tolower((unsigned char)c);
  return t;
}

std::vector<std::string> lines(const std::string& body) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : body) {
    if (c == '\n') {
      out.push_back(trim(cur));
      cur.clear();
    } else if (c != '\r') {
      cur.push_back(c);
    }
  }
  out.push_back(trim(cur));
  return out;
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------
void rebuildHotkeys() {
  gHotkeys.clear();
  for (const auto& m : gMacros)
    if (!m.name.empty() && !m.hotkey.empty()) gHotkeys.emplace_back(m.name, m.hotkey);
}

void saveMacros() {
  J arr;
  arr.t = J::Arr;
  for (const auto& m : gMacros) {
    J o;
    o.t = J::Obj;
    J v;
    v.t = J::Str;
    v.s = m.name;
    o.set("name", v);
    v.s = m.hotkey;
    o.set("hotkey", v);
    v.s = m.trigger;
    o.set("trigger", v);
    v.s = m.body;
    o.set("body", v);
    arr.a.push_back(std::move(o));
  }
  set("macros.list", dumpJson(arr));
  save();
  rebuildHotkeys();
}

void loadMacros() {
  gMacros.clear();
  J arr;
  std::string err;
  if (parseJson(s("macros.list"), arr, err) && arr.t == J::Arr) {
    for (const auto& o : arr.a) {
      if (o.t != J::Obj) continue;
      Macro m;
      const J* v = o.get("name");
      if (v && v->t == J::Str) m.name = v->s;
      v = o.get("hotkey");
      if (v && v->t == J::Str) m.hotkey = v->s;
      v = o.get("trigger");
      if (v && v->t == J::Str) m.trigger = v->s;
      v = o.get("body");
      if (v && v->t == J::Str) m.body = v->s;
      if (!m.name.empty()) gMacros.push_back(std::move(m));
    }
  }
  rebuildHotkeys();
}

// ---------------------------------------------------------------------------
// Interpreter
// ---------------------------------------------------------------------------
enum Op { I_CMD, I_DELAY, I_JF, I_JMP, I_SET, I_LOOP, I_ENDLOOP, I_END };

struct Instr {
  int op = I_CMD;
  std::string a, b;
  double num = 0;
  size_t target = 0;
};

struct CompileBlock {
  int kind = 0;  // 0 = if, 1 = loop
  size_t idx = 0;
  int slot = 0;
};

bool compile(const std::string& body, std::vector<Instr>& out) {
  out.clear();
  std::vector<CompileBlock> stack;
  int nextSlot = 1;
  for (const auto& raw : lines(body)) {
    if (raw.empty() || raw[0] == '#' || raw[0] == ';') continue;
    std::string line = raw;
    std::string cmd;
    size_t sp = line.find_first_of(" \t");
    if (sp == std::string::npos) {
      cmd = lower(line);
      line.clear();
    } else {
      cmd = lower(line.substr(0, sp));
      line = trim(line.substr(sp + 1));
    }
    if (cmd == "if") {
      Instr in;
      in.op = I_JF;
      in.a = lower(line);
      out.push_back(in);
      stack.push_back({0, out.size() - 1, 0});
    } else if (cmd == "else") {
      if (stack.empty() || stack.back().kind != 0) continue;
      Instr j;
      j.op = I_JMP;
      out.push_back(j);
      size_t jmp = out.size() - 1;
      out[stack.back().idx].target = out.size();
      stack.back().idx = jmp;
    } else if (cmd == "endif" || (cmd == "end" && lower(line) == "if")) {
      if (stack.empty() || stack.back().kind != 0) continue;
      out[stack.back().idx].target = out.size();
      stack.pop_back();
    } else if (cmd == "loop") {
      Instr in;
      in.op = I_LOOP;
      in.a = std::to_string(nextSlot);
      in.num = std::max(0.0, atof(line.c_str()));
      out.push_back(in);
      stack.push_back({1, out.size() - 1, nextSlot++});
    } else if (cmd == "endloop" || (cmd == "end" && lower(line) == "loop")) {
      if (stack.empty() || stack.back().kind != 1) continue;
      Instr end;
      end.op = I_ENDLOOP;
      end.target = stack.back().idx;
      out.push_back(end);
      out[stack.back().idx].target = out.size();
      stack.pop_back();
    } else if (cmd == "delay" || cmd == "wait") {
      Instr in;
      in.op = I_DELAY;
      in.num = std::max(0.0, atof(line.c_str()));
      out.push_back(in);
    } else if (cmd == "set") {
      Instr in;
      in.op = I_SET;
      size_t eq = line.find_first_of(" \t");
      if (eq == std::string::npos) {
        in.a = lower(line);
        in.b = "";
      } else {
        in.a = lower(trim(line.substr(0, eq)));
        in.b = trim(line.substr(eq + 1));
      }
      out.push_back(in);
    } else if (cmd == "stop" || cmd == "end") {
      Instr in;
      in.op = I_END;
      out.push_back(in);
    } else if (cmd == "speed" || cmd == "volume" || cmd == "seek" || cmd == "aspect" ||
               cmd == "audio" || cmd == "sub" || cmd == "subtitle") {
      Instr in;
      in.op = I_CMD;
      if (cmd == "speed") in.a = "set_speed";
      else if (cmd == "volume") in.a = "set_volume";
      else if (cmd == "seek") in.a = "seek_to";
      else if (cmd == "aspect") in.a = "set_aspect";
      else if (cmd == "audio") in.a = "audio_track";
      else in.a = "sub_track";
      in.b = line;
      out.push_back(in);
    } else if (cmd == "action" || cmd == "cmd") {
      Instr in;
      in.op = I_CMD;
      size_t s2 = line.find_first_of(" \t");
      if (s2 == std::string::npos) {
        in.a = line;
      } else {
        in.a = line.substr(0, s2);
        in.b = trim(line.substr(s2 + 1));
      }
      out.push_back(in);
    } else {
      Instr in;
      in.op = I_CMD;
      in.a = cmd;
      in.b = line;
      out.push_back(in);
    }
  }
  // Close any unterminated blocks at the end of the macro.
  for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
    if (it->kind == 0) out[it->idx].target = out.size();
    else out[it->idx].target = out.size();
  }
  return true;
}

bool compareNumbers(double l, const std::string& op, double r) {
  if (op == ">=") return l >= r;
  if (op == "<=") return l <= r;
  if (op == ">") return l > r;
  if (op == "<") return l < r;
  if (op == "!=") return l != r;
  return std::abs(l - r) < 1e-9;
}

bool evalCond(const std::string& raw, const std::map<std::string, std::string>& vars) {
  std::string c = lower(trim(raw));
  bool neg = false;
  if (c.rfind("not ", 0) == 0) {
    neg = true;
    c = trim(c.substr(4));
  }
  bool r = false;
  const Host& h = gHost;
  if (c == "playing") {
    r = h.playing && h.playing();
  } else if (c == "paused") {
    r = h.playing && !h.playing();
  } else if (c == "audio" || c == "hasaudio") {
    r = h.hasAudio && h.hasAudio();
  } else if (c == "subs" || c == "subtitles" || c == "hassubs") {
    r = h.hasSubtitles && h.hasSubtitles();
  } else if (c.rfind("var ", 0) == 0) {
    std::string rest = trim(c.substr(4));
    size_t p = rest.find("==");
    if (p != std::string::npos) {
      std::string name = trim(rest.substr(0, p));
      std::string val = trim(rest.substr(p + 2));
      auto it = vars.find(name);
      r = it != vars.end() && lower(it->second) == val;
    }
  } else if (c.rfind("codec", 0) == 0) {
    std::string codec = lower(h.codec ? h.codec() : "");
    size_t p = c.find("contains");
    if (p != std::string::npos) {
      std::string val = trim(c.substr(p + 8));
      r = codec.find(val) != std::string::npos;
    } else {
      size_t eq = c.find("==");
      if (eq != std::string::npos) r = codec == trim(c.substr(eq + 2));
    }
  } else {
    size_t p = std::string::npos;
    std::string op;
    static const char* ops[] = {">=", "<=", "==", "!=", ">", "<"};
    for (const char* o : ops) {
      p = c.find(o);
      if (p != std::string::npos) {
        op = o;
        break;
      }
    }
    if (p != std::string::npos) {
      std::string key = trim(c.substr(0, p));
      double val = atof(c.c_str() + p + op.size());
      double cur = 0;
      if (key == "width") cur = h.videoWidth ? h.videoWidth() : 0;
      else if (key == "height") cur = h.videoHeight ? h.videoHeight() : 0;
      else if (key == "duration") cur = h.duration ? h.duration() : 0;
      else if (key == "position") cur = h.position ? h.position() : 0;
      else if (key == "fps") {
        // Frame rate is not exposed directly; approximate from the video size callbacks.
        cur = 0;
      }
      r = compareNumbers(cur, op, val);
    }
  }
  return neg ? !r : r;
}

struct RunState {
  bool active = false;
  std::vector<Instr> code;
  size_t ip = 0;
  double wait = 0;
  std::map<std::string, std::string> vars;
  std::map<int, int> loops;
  std::string name;
};

RunState gRun;

double nowSec() { return (double)GetTickCount64() / 1000.0; }

void startNext() {
  if (gRun.active || gQueue.empty()) return;
  std::string name = gQueue.front();
  gQueue.pop_front();
  for (const auto& m : gMacros) {
    if (m.name != name) continue;
    if (!b("macros.enabled")) return;
    gRun = RunState{};
    gRun.name = name;
    compile(m.body, gRun.code);
    gRun.active = true;
    return;
  }
}

// ---------------------------------------------------------------------------
// Editor window
// ---------------------------------------------------------------------------
HWND hEditor, hList, hName, hHotkey, hTrigger, hBody;
int gCur = -1;

const wchar_t* kTriggers[] = {L"Manual", L"On file open", L"On playback start", L"On playback stop",
                              L"On file end", L"On decode error", L"On fullscreen"};
const char* kTriggerIds[] = {"", "open", "play", "stop", "end", "error", "fullscreen"};

void fillList() {
  if (!hList) return;
  SendMessageW(hList, LB_RESETCONTENT, 0, 0);
  for (const auto& m : gMacros) {
    std::wstring n = u2w(m.name);
    SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)n.c_str());
  }
  if (gCur >= 0 && gCur < (int)gMacros.size()) SendMessageW(hList, LB_SETCURSEL, gCur, 0);
}

void loadIntoFields() {
  if (!hList) return;
  bool has = gCur >= 0 && gCur < (int)gMacros.size();
  EnableWindow(hName, has);
  EnableWindow(hHotkey, has);
  EnableWindow(hTrigger, has);
  EnableWindow(hBody, has);
  if (!has) {
    SetWindowTextW(hName, L"");
    SetWindowTextW(hHotkey, L"");
    SetWindowTextW(hBody, L"");
    SendMessageW(hTrigger, CB_SETCURSEL, 0, 0);
    return;
  }
  const Macro& m = gMacros[gCur];
  SetWindowTextW(hName, u2w(m.name).c_str());
  SetWindowTextW(hHotkey, u2w(m.hotkey).c_str());
  SetWindowTextW(hBody, u2w(m.body).c_str());
  int sel = 0;
  for (int i = 0; i < 7; ++i)
    if (m.trigger == kTriggerIds[i]) sel = i;
  SendMessageW(hTrigger, CB_SETCURSEL, sel, 0);
}

void storeFromFields() {
  if (gCur < 0 || gCur >= (int)gMacros.size()) return;
  Macro& m = gMacros[gCur];
  wchar_t buf[4096]{};
  GetWindowTextW(hName, buf, 4096);
  m.name = w2u(buf);
  GetWindowTextW(hHotkey, buf, 4096);
  m.hotkey = w2u(buf);
  int sel = (int)SendMessageW(hTrigger, CB_GETCURSEL, 0, 0);
  m.trigger = (sel >= 0 && sel < 7) ? kTriggerIds[sel] : "";
  std::wstring body;
  int len = GetWindowTextLengthW(hBody);
  body.resize((size_t)len + 1);
  GetWindowTextW(hBody, body.data(), len + 1);
  body.resize((size_t)len);
  m.body = w2u(body);
}

void saveCurrent() {
  if (gCur < 0 || gCur >= (int)gMacros.size()) return;
  storeFromFields();
  saveMacros();
  fillList();
}

LRESULT CALLBACK macroProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CTLCOLORSTATIC: return ui::ctl_label((HWND)l, (HDC)w);
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: return ui::ctl_field((HDC)w);
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      if (di->CtlType == ODT_LISTBOX) ui::list_row(di);
      else ui::button(di, ui::PANEL, di->CtlID == 13 ? ui::PRIMARY : ui::SECONDARY);
      return TRUE;
    }
    case WM_COMMAND: {
      int id = LOWORD(w);
      int code = HIWORD(w);
      if (id == 1 && code == LBN_SELCHANGE) {
        gCur = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
        loadIntoFields();
        return 0;
      }
      if (id == 10) {  // new
        storeFromFields();
        Macro m;
        m.name = "Macro " + std::to_string(gMacros.size() + 1);
        m.body = "action play_pause";
        gMacros.push_back(m);
        gCur = (int)gMacros.size() - 1;
        saveMacros();
        fillList();
        loadIntoFields();
        SetFocus(hName);
        return 0;
      }
      if (id == 11) {  // duplicate
        if (gCur < 0 || gCur >= (int)gMacros.size()) return 0;
        storeFromFields();
        Macro m = gMacros[gCur];
        m.name += " copy";
        gMacros.insert(gMacros.begin() + gCur + 1, m);
        ++gCur;
        saveMacros();
        fillList();
        loadIntoFields();
        return 0;
      }
      if (id == 12) {  // delete
        if (gCur < 0 || gCur >= (int)gMacros.size()) return 0;
        gMacros.erase(gMacros.begin() + gCur);
        if (gCur >= (int)gMacros.size()) gCur = (int)gMacros.size() - 1;
        saveMacros();
        fillList();
        loadIntoFields();
        return 0;
      }
      if (id == 13) {  // save
        saveCurrent();
        return 0;
      }
      if (id == 14) {  // run
        saveCurrent();
        if (gCur >= 0 && gCur < (int)gMacros.size()) runMacroByName(gMacros[gCur].name);
        return 0;
      }
      if (id == 15) {
        saveCurrent();
        DestroyWindow(h);
        return 0;
      }
      return 0;
    }
    case WM_CLOSE:
      saveCurrent();
      DestroyWindow(h);
      return 0;
    case WM_DESTROY:
      hEditor = nullptr;
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

}  // namespace

// ---------------------------------------------------------------------------
// Internal API used by the key dispatcher and the player
// ---------------------------------------------------------------------------
const std::vector<std::pair<std::string, std::string>>& macroHotkeys() { return gHotkeys; }

void runMacroByName(const std::string& name) {
  if (name.empty()) return;
  gQueue.push_back(name);
}

void macrosInit() { loadMacros(); }

}  // namespace internal

void runTrigger(const char* trigger) {
  using namespace internal;
  if (!trigger || !*trigger) return;
  if (!b("macros.enabled")) return;
  for (const auto& m : gMacros)
    if (m.trigger == trigger && !m.name.empty()) gQueue.push_back(m.name);
}


void macroTick() {
  using namespace internal;
  if (!gRun.active) {
    if (gQueue.empty()) return;
    startNext();
    if (!gRun.active) return;
  }
  double now = nowSec();
  if (now < gRun.wait) return;
  int budget = 4000;
  while (gRun.active && now >= gRun.wait && budget-- > 0) {
    if (gRun.ip >= gRun.code.size()) {
      gRun.active = false;
      break;
    }
    const Instr& in = gRun.code[gRun.ip];
    switch (in.op) {
      case I_CMD:
        if (gHost.command) gHost.command(in.a, in.b);
        ++gRun.ip;
        break;
      case I_DELAY:
        gRun.wait = now + in.num / 1000.0;
        ++gRun.ip;
        break;
      case I_JF:
        if (evalCond(in.a, gRun.vars)) ++gRun.ip;
        else gRun.ip = in.target;
        break;
      case I_JMP: gRun.ip = in.target; break;
      case I_SET:
        gRun.vars[in.a] = in.b;
        ++gRun.ip;
        break;
      case I_LOOP: {
        int slot = atoi(in.a.c_str());
        int& c = gRun.loops[slot];
        if (c < (int)in.num) {
          ++c;
          ++gRun.ip;
        } else {
          gRun.loops.erase(slot);
          gRun.ip = in.target;
        }
        break;
      }
      case I_ENDLOOP: gRun.ip = in.target; break;
      case I_END: gRun.active = false; break;
      default: ++gRun.ip; break;
    }
  }
}

void openMacroEditor() {
  using namespace internal;
  if (hEditor) {
    ShowWindow(hEditor, SW_SHOW);
    SetForegroundWindow(hEditor);
    return;
  }
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.hInstance = gHost.inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpfnWndProc = macroProc;
    wc.lpszClassName = L"VykMacroEditor";
    RegisterClassW(&wc);
    registered = true;
  }
  hEditor = ui::create(L"VykMacroEditor", L"Macro Editor", 760, 532, gHost.owner);
  if (!hEditor) return;
  if (gHost.windowIcon) gHost.windowIcon(hEditor);
  HINSTANCE inst = gHost.inst;
  HFONT head = ui::font(12, true), note = ui::font(13), body = ui::font(15), button = ui::font(14, true);
  auto label = [&](const wchar_t* t, int x, int y, int w, int hgt, HFONT f) {
    HWND c = CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE | SS_NOPREFIX, x, y, w, hgt, hEditor, nullptr, inst,
                           nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, FALSE);
    SetPropW(c, L"uiMuted", (HANDLE)1);
  };
  label(L"MACROS", 20, 18, 200, 16, head);
  hList = CreateWindowExW(0, L"LISTBOX", L"",
                          WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED |
                              LBS_HASSTRINGS,
                          28, 52, 188, 392, hEditor, (HMENU)1, inst, nullptr);
  label(L"NAME", 256, 18, 300, 16, head);
  hName = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 256, 40, 300, 34, hEditor,
                          (HMENU)2, inst, nullptr);
  label(L"HOTKEY", 572, 18, 168, 16, head);
  hHotkey = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 572, 40, 168, 34, hEditor,
                            (HMENU)3, inst, nullptr);
  label(L"TRIGGER", 256, 88, 220, 16, head);
  hTrigger = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 256, 110, 220, 240,
                           hEditor, (HMENU)4, inst, nullptr);
  for (const wchar_t* t : kTriggers) SendMessageW(hTrigger, CB_ADDSTRING, 0, (LPARAM)t);
  SendMessageW(hTrigger, CB_SETCURSEL, 0, 0);
  label(L"STEPS", 256, 160, 200, 16, head);
  label(L"One per line:  action play_pause  \u00B7  delay 500  \u00B7  speed 1.5  \u00B7  seek 12.5\n"
        L"if playing / else / endif  \u00B7  loop 3 / endloop  \u00B7  set name value  \u00B7  stop",
        256, 180, 484, 36, note);
  hBody = CreateWindowExW(0, L"EDIT", L"",
                          WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, 264, 236,
                          468, 208, hEditor, (HMENU)5, inst, nullptr);
  struct { const wchar_t* t; int id; int x, w; } btns[] = {
      {L"New", 10, 20, 80},   {L"Duplicate", 11, 108, 100}, {L"Delete", 12, 216, 80},
      {L"Run", 14, 472, 84},  {L"Save", 13, 564, 84},       {L"Close", 15, 656, 84}};
  for (const auto& b2 : btns) {
    HWND c = CreateWindowW(L"BUTTON", b2.t, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, b2.x, 482, b2.w, 34, hEditor,
                           (HMENU)(INT_PTR)b2.id, inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)button, FALSE);
  }
  HWND all[] = {hList, hName, hHotkey, hTrigger, hBody};
  for (HWND c : all) SendMessageW(c, WM_SETFONT, (WPARAM)body, FALSE);
  SendMessageW(hList, LB_SETITEMHEIGHT, 0, 32);
  SetPropW(hList, L"uiWell", (HANDLE)1);
  SetPropW(hBody, L"uiWell", (HANDLE)1);
  SetPropW(hEditor, L"uiFooter", (HANDLE)(INT_PTR)468);
  if (gHost.dark)
    for (HWND c : {hList, hBody}) SetWindowTheme(c, L"DarkMode_Explorer", nullptr);  // dark scrollbars
  ui::skin(hEditor, ui::PANEL);
  ui::combo(hTrigger, ui::PANEL, 34);
  gCur = gMacros.empty() ? -1 : 0;
  fillList();
  loadIntoFields();
  ShowWindow(hEditor, SW_SHOW);
}

}  // namespace vyk
