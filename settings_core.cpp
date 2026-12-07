#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings_internal.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <ctime>

namespace fs = std::filesystem;

namespace vyk {
namespace internal {

std::map<std::string, std::string> values;
std::string profileName = "Default";
bool firstRunFlag = false;
Host gHost;

std::wstring u2w(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}

std::string w2u(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

std::wstring joinPath(const std::wstring& a, const std::wstring& b) {
  if (a.empty()) return b;
  wchar_t last = a.back();
  if (last == L'\\' || last == L'/') return a + b;
  return a + L"\\" + b;
}

bool ensureDir(const std::wstring& dir) {
  std::error_code ec;
  fs::create_directories(fs::path(dir), ec);
  return !ec;
}

bool readFile(const std::wstring& path, std::string& out) {
  std::ifstream f(fs::path(path), std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

bool writeFile(const std::wstring& path, const std::string& data) {
  fs::path p(path);
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::wstring tmp = path + L".tmp";
  {
    std::ofstream f(fs::path(tmp), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), (std::streamsize)data.size());
    if (!f) return false;
  }
  if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  return true;
}

std::wstring appDataDir() {
  wchar_t buf[32768]{};
  DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, 32768);
  if (n > 0 && n < 32768) return joinPath(buf, L"VYKRON");
  wchar_t exe[32768]{};
  GetModuleFileNameW(nullptr, exe, 32768);
  return joinPath(fs::path(exe).parent_path().wstring(), L"VYKRON-data");
}

std::wstring defaultDataDir() { return appDataDir(); }

// ---------------------------------------------------------------------------
// Minimal JSON (objects, arrays, strings, numbers, booleans, null)
// ---------------------------------------------------------------------------
const J* J::get(const std::string& key) const {
  for (const auto& kv : o)
    if (kv.first == key) return &kv.second;
  return nullptr;
}
J* J::get(const std::string& key) {
  for (auto& kv : o)
    if (kv.first == key) return &kv.second;
  return nullptr;
}
void J::set(const std::string& key, J v) {
  for (auto& kv : o)
    if (kv.first == key) { kv.second = std::move(v); return; }
  o.emplace_back(key, std::move(v));
}

namespace {
struct JParser {
  const char* p;
  const char* e;
  std::string err;
  void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
  bool lit(const char* s) {
    size_t n = strlen(s);
    if ((size_t)(e - p) < n || memcmp(p, s, n) != 0) return false;
    p += n;
    return true;
  }
  static void utf8(std::string& out, unsigned cp) {
    if (cp <= 0x7F) out.push_back((char)cp);
    else if (cp <= 0x7FF) {
      out.push_back((char)(0xC0 | (cp >> 6)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back((char)(0xE0 | (cp >> 12)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
      out.push_back((char)(0xF0 | (cp >> 18)));
      out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    }
  }
  bool string(std::string& out) {
    if (p >= e || *p != '"') { err = "expected string"; return false; }
    ++p;
    out.clear();
    while (p < e) {
      unsigned char c = (unsigned char)*p++;
      if (c == '"') return true;
      if (c == '\\') {
        if (p >= e) break;
        char esc = *p++;
        switch (esc) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            if (e - p < 4) { err = "bad unicode escape"; return false; }
            unsigned cp = 0;
            for (int i = 0; i < 4; ++i) {
              char h = *p++;
              cp <<= 4;
              if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
              else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
              else { err = "bad unicode escape"; return false; }
            }
            utf8(out, cp);
            break;
          }
          default: err = "bad escape"; return false;
        }
      } else {
        out.push_back((char)c);
      }
    }
    err = "unterminated string";
    return false;
  }
  bool value(J& v, int depth) {
    if (depth > 64) { err = "too deep"; return false; }
    ws();
    if (p >= e) { err = "unexpected end"; return false; }
    if (*p == '{') {
      ++p; v.t = J::Obj;
      ws();
      if (p < e && *p == '}') { ++p; return true; }
      for (;;) {
        ws();
        std::string key;
        if (!string(key)) return false;
        ws();
        if (p >= e || *p != ':') { err = "expected :"; return false; }
        ++p;
        J child;
        if (!value(child, depth + 1)) return false;
        v.o.emplace_back(std::move(key), std::move(child));
        ws();
        if (p < e && *p == ',') { ++p; continue; }
        if (p < e && *p == '}') { ++p; return true; }
        err = "expected , or }";
        return false;
      }
    }
    if (*p == '[') {
      ++p; v.t = J::Arr;
      ws();
      if (p < e && *p == ']') { ++p; return true; }
      for (;;) {
        J child;
        if (!value(child, depth + 1)) return false;
        v.a.push_back(std::move(child));
        ws();
        if (p < e && *p == ',') { ++p; continue; }
        if (p < e && *p == ']') { ++p; return true; }
        err = "expected , or ]";
        return false;
      }
    }
    if (*p == '"') { v.t = J::Str; return string(v.s); }
    if (lit("true")) { v.t = J::Bool; v.b = true; return true; }
    if (lit("false")) { v.t = J::Bool; v.b = false; return true; }
    if (lit("null")) { v.t = J::Nul; return true; }
    char* end = nullptr;
    double d = strtod(p, &end);
    if (end == p) { err = "bad value"; return false; }
    p = end;
    v.t = J::Num;
    v.n = d;
    return true;
  }
};
}  // namespace

bool parseJson(const std::string& text, J& out, std::string& err) {
  JParser p{text.c_str(), text.c_str() + text.size(), {}};
  out = J{};
  if (!p.value(out, 0)) { err = p.err; return false; }
  p.ws();
  if (p.p != p.e) { err = "trailing characters"; return false; }
  return true;
}

namespace {
void dumpStr(std::string& out, const std::string& s) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          out += b;
        } else {
          out.push_back((char)c);
        }
    }
  }
  out.push_back('"');
}
void dumpVal(std::string& out, const J& v) {
  switch (v.t) {
    case J::Nul: out += "null"; break;
    case J::Bool: out += v.b ? "true" : "false"; break;
    case J::Num: {
      char b[64];
      snprintf(b, sizeof b, "%.17g", v.n);
      out += b;
      break;
    }
    case J::Str: dumpStr(out, v.s); break;
    case J::Arr:
      out.push_back('[');
      for (size_t i = 0; i < v.a.size(); ++i) {
        if (i) out.push_back(',');
        dumpVal(out, v.a[i]);
      }
      out.push_back(']');
      break;
    case J::Obj:
      out.push_back('{');
      for (size_t i = 0; i < v.o.size(); ++i) {
        if (i) out.push_back(',');
        dumpStr(out, v.o[i].first);
        out.push_back(':');
        dumpVal(out, v.o[i].second);
      }
      out.push_back('}');
      break;
  }
}
}  // namespace

std::string dumpJson(const J& v) {
  std::string out;
  out.reserve(4096);
  dumpVal(out, v);
  return out;
}

// ---------------------------------------------------------------------------
// Value normalisation
// ---------------------------------------------------------------------------
static std::string fmtNum(double d, bool integer) {
  char b[64];
  if (integer) snprintf(b, sizeof b, "%d", (int)std::lround(d));
  else snprintf(b, sizeof b, "%.6g", d);
  return b;
}

bool normalize(const SDef& d, std::string& v) {
  switch (d.type) {
    case SType::Bool:
      v = (v == "1" || v == "true" || v == "True" || v == "on" || v == "yes") ? "1" : "0";
      return true;
    case SType::Int: {
      char* end = nullptr;
      double n = strtod(v.c_str(), &end);
      if (end == v.c_str()) n = strtod(d.def, nullptr);
      if (d.maxv > d.minv) n = std::clamp(n, d.minv, d.maxv);
      v = fmtNum(n, true);
      return true;
    }
    case SType::Float: {
      char* end = nullptr;
      double n = strtod(v.c_str(), &end);
      if (end == v.c_str()) n = strtod(d.def, nullptr);
      if (d.maxv > d.minv) n = std::clamp(n, d.minv, d.maxv);
      v = fmtNum(n, false);
      return true;
    }
    case SType::Enum: {
      if (!d.options || !*d.options) return true;
      std::string opts = d.options, item;
      std::stringstream ss(opts);
      while (std::getline(ss, item, '|'))
        if (item == v) return true;
      v = d.def;
      return true;
    }
    case SType::Color: {
      unsigned r = 0, g = 0, b = 0;
      if (sscanf(v.c_str(), "#%2x%2x%2x", &r, &g, &b) != 3 || v.size() < 7) v = d.def;
      char out[16];
      snprintf(out, sizeof out, "#%02X%02X%02X", r & 255, g & 255, b & 255);
      v = out;
      return true;
    }
    default: return true;
  }
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------
bool writeConfigFile(const std::wstring& path) {
  J root;
  root.t = J::Obj;
  J ver;
  ver.t = J::Num;
  ver.n = 2;
  root.set("version", ver);
  J prof;
  prof.t = J::Str;
  prof.s = profileName;
  root.set("profile", prof);
  J vals;
  vals.t = J::Obj;
  for (const auto& d : defs()) {
    auto it = values.find(d.id);
    J v;
    v.t = J::Str;
    v.s = it == values.end() ? d.def : it->second;
    vals.set(d.id, v);
  }
  root.set("values", vals);
  std::string text = dumpJson(root);
  text += "\n";
  return writeFile(path, text);
}

bool readConfigFile(const std::wstring& path, bool merge) {
  std::string text;
  if (!readFile(path, text)) return false;
  J root;
  std::string err;
  if (!parseJson(text, root, err) || root.t != J::Obj) return false;
  const J* vals = root.get("values");
  if (!vals || vals->t != J::Obj) return false;
  if (!merge) {
    for (const auto& d : defs()) values[d.id] = d.def;
  }
  for (const auto& d : defs()) {
    const J* v = vals->get(d.id);
    if (!v) continue;
    std::string s;
    if (v->t == J::Str) s = v->s;
    else if (v->t == J::Num) s = fmtNum(v->n, d.type == SType::Int);
    else if (v->t == J::Bool) s = v->b ? "1" : "0";
    else continue;
    normalize(d, s);
    values[d.id] = s;
  }
  const J* p = root.get("profile");
  if (p && p->t == J::Str && !p->s.empty()) profileName = p->s;
  macrosInit();
  return true;
}

static void seedDefaults() {
  values.clear();
  for (const auto& d : defs()) values[d.id] = d.def;
}

void load() {
  seedDefaults();
  firstRunFlag = false;
  std::wstring path = configPath();
  std::string text;
  bool exists = readFile(path, text);
  if (exists) {
    J root;
    std::string err;
    bool ok = parseJson(text, root, err) && root.t == J::Obj;
    const J* vals = ok ? root.get("values") : nullptr;
    if (!ok || !vals || vals->t != J::Obj) {
      std::wstring bad = path + L".corrupt";
      MoveFileExW(path.c_str(), bad.c_str(), MOVEFILE_REPLACE_EXISTING);
      firstRunFlag = true;
    } else {
      for (const auto& d : defs()) {
        const J* v = vals->get(d.id);
        if (!v) continue;
        std::string s;
        if (v->t == J::Str) s = v->s;
        else if (v->t == J::Num) s = fmtNum(v->n, d.type == SType::Int);
        else if (v->t == J::Bool) s = v->b ? "1" : "0";
        else continue;
        normalize(d, s);
        values[d.id] = s;
      }
      // Every key is saved, so the old cyan default sits in each existing file: move it to the icon blue.
      for (const char* id : {"ui.accent", "ui.timeline"}) {
        auto it = values.find(id);
        if (it != values.end() && _stricmp(it->second.c_str(), "#35D0E6") == 0) it->second = "#1F7BFF";
      }
      const J* p = root.get("profile");
      if (p && p->t == J::Str && !p->s.empty()) profileName = p->s;
      const J* ver = root.get("version");
      if (ver && ver->t == J::Num && ver->n < 2) {
        std::wstring bak = path + L".v1.bak";
        writeFile(bak, text);
      }
    }
  } else {
    firstRunFlag = true;
  }
  // Migrate the legacy registry values the first time the JSON store is used.
  if (firstRunFlag) {
    DWORD v = 0, sz = sizeof v, ty = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\VYKRON", L"ThemeMode", RRF_RT_REG_DWORD, &ty, &v, &sz) ==
        ERROR_SUCCESS) {
      static const char* names[] = {"Light", "Dark", "System"};
      if (v <= 2) values["ui.theme"] = names[v];
    }
  }
  macrosInit();
}

void save() {
  ensureDir(appDataDir());
  writeConfigFile(configPath());
}

bool loaded() { return true; }
bool firstRun() { return firstRunFlag; }

std::wstring configPath() { return joinPath(appDataDir(), L"settings.json"); }
std::wstring profileDir() { return joinPath(appDataDir(), L"profiles"); }

std::wstring currentProfile() { return u2w(profileName); }

std::vector<std::wstring> listProfiles() {
  std::vector<std::wstring> out;
  out.push_back(L"Default");
  std::error_code ec;
  for (auto& e : fs::directory_iterator(fs::path(profileDir()), ec)) {
    if (!e.is_regular_file()) continue;
    if (e.path().extension() != L".json") continue;
    std::wstring name = e.path().stem().wstring();
    if (name != L"Default") out.push_back(name);
  }
  std::sort(out.begin() + 1, out.end());
  return out;
}

bool saveProfile(const std::wstring& name) {
  if (name.empty()) return false;
  ensureDir(profileDir());
  std::wstring old = u2w(profileName);
  profileName = w2u(name);
  bool ok = writeConfigFile(joinPath(profileDir(), name + L".json"));
  profileName = w2u(old);
  return ok;
}

bool loadProfile(const std::wstring& name) {
  std::wstring file = joinPath(profileDir(), name + L".json");
  if (name == L"Default" && !fs::exists(fs::path(file))) {
    seedDefaults();
  } else if (!readConfigFile(file, false)) {
    return false;
  }
  profileName = w2u(name);
  return true;
}

bool deleteProfile(const std::wstring& name) {
  if (name == L"Default" || name.empty()) return false;
  std::error_code ec;
  return fs::remove(fs::path(joinPath(profileDir(), name + L".json")), ec);
}

bool exportConfig(const std::wstring& file, std::wstring& err) {
  if (!writeConfigFile(file)) { err = L"The configuration could not be written."; return false; }
  return true;
}

bool importConfig(const std::wstring& file, std::wstring& err, bool merge) {
  std::string text;
  if (!readFile(file, text)) { err = L"The file could not be read."; return false; }
  J root;
  std::string perr;
  if (!parseJson(text, root, perr) || root.t != J::Obj || !root.get("values")) {
    err = L"This file is not a valid VYKRON configuration.";
    return false;
  }
  if (!readConfigFile(file, merge)) { err = L"The configuration could not be applied."; return false; }
  return true;
}

bool backupConfig(std::wstring& file) {
  ensureDir(joinPath(appDataDir(), L"backups"));
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t name[128];
  swprintf(name, 128, L"settings-%04d%02d%02d-%02d%02d%02d.json", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
           st.wSecond);
  file = joinPath(joinPath(appDataDir(), L"backups"), name);
  return writeConfigFile(file);
}

bool restoreConfig(const std::wstring& file, std::wstring& err) {
  return importConfig(file, err, false);
}

// ---------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------
static std::string raw(const char* id) {
  auto it = values.find(id);
  if (it != values.end()) return it->second;
  const SDef* d = def(id);
  return d ? d->def : std::string();
}

bool b(const char* id) {
  std::string v = raw(id);
  return v == "1" || v == "true" || v == "on";
}
int i(const char* id) { return (int)std::lround(strtod(raw(id).c_str(), nullptr)); }
double f(const char* id) { return strtod(raw(id).c_str(), nullptr); }
std::string s(const char* id) { return raw(id); }
std::wstring w(const char* id) { return u2w(raw(id)); }

COLORREF color(const char* id) {
  std::string v = raw(id);
  unsigned r = 0, g = 0, bl = 0;
  if (sscanf(v.c_str(), "#%2x%2x%2x", &r, &g, &bl) != 3) return RGB(0, 0, 0);
  return RGB(r, g, bl);
}

void set(const char* id, const std::string& value) {
  const SDef* d = def(id);
  if (!d) return;
  std::string v = value;
  normalize(*d, v);
  values[id] = v;
}

void resetCategory(const std::string& cat) {
  for (const auto& d : defs())
    if (cat == d.cat) values[d.id] = d.def;
  macrosInit();
}

void resetAll() {
  seedDefaults();
  macrosInit();
}

void saveNow() { save(); }

int modifiedCount() {
  int n = 0;
  for (const auto& d : defs()) {
    if (!available(d.id)) continue;
    auto it = values.find(d.id);
    if (it != values.end() && it->second != d.def) ++n;
  }
  return n;
}

void reloadFromMap() {
  for (const auto& d : defs()) {
    auto it = values.find(d.id);
    if (it == values.end()) values[d.id] = d.def;
  }
}

void saveProfileIfCustom() {
  if (profileName != "Default") saveProfile(u2w(profileName));
}

// ---------------------------------------------------------------------------
// Public wrapper functions
// ---------------------------------------------------------------------------
void init(HINSTANCE inst) {
  gHost.inst = inst;
  uiInit(inst);
}

void setHost(const Host& h) { gHost = h; }
const Host& host() { return gHost; }

void applyStartup() {
  if (gHost.applyAll) gHost.applyAll();
  else if (gHost.apply)
    for (const auto& d : defs())
      if (d.apply == SApply::Immediate) gHost.apply(d.id);
}

void openSettings() { uiOpen(); }
void closeSettings() { uiClose(); }
bool settingsOpen() { return uiHwnd() != nullptr; }
void settingsThemeChanged() { uiThemeChanged(); }

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
std::wstring logPath() {
  std::wstring dir = w("files.logDir");
  if (dir.empty()) dir = appDataDir();
  ensureDir(dir);
  return joinPath(dir, L"vykron.log");
}

void logLine(const std::wstring& text) {
  std::wstring path = logPath();
  std::error_code ec;
  if (fs::exists(fs::path(path), ec) && fs::file_size(fs::path(path), ec) > 2u * 1024 * 1024)
    MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t stamp[64];
  swprintf(stamp, 64, L"%04d-%02d-%02d %02d:%02d:%02d  ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
           st.wSecond);
  std::string line = w2u(std::wstring(stamp) + text) + "\n";
  std::ofstream f(fs::path(path), std::ios::binary | std::ios::app);
  if (f) f.write(line.data(), (std::streamsize)line.size());
}

void openLogFile() {
  std::wstring p = logPath();
  if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) save();
  ShellExecuteW(gHost.owner, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void clearLogFile() {
  std::wstring p = logPath();
  DeleteFileW(p.c_str());
  DeleteFileW((p + L".old").c_str());
  logLine(L"Log cleared");
}

}  // namespace internal

// ---------------------------------------------------------------------------
// Public API forwarding
// ---------------------------------------------------------------------------
void set(const char* id, const std::string& value) { internal::set(id, value); }
bool b(const char* id) { return internal::b(id); }
int i(const char* id) { return internal::i(id); }
double f(const char* id) { return internal::f(id); }
std::string s(const char* id) { return internal::s(id); }
std::wstring w(const char* id) { return internal::w(id); }
COLORREF color(const char* id) { return internal::color(id); }
void resetCategory(const std::string& cat) { internal::resetCategory(cat); }
void resetAll() { internal::resetAll(); }
void saveNow() { internal::saveNow(); }
int modifiedCount() { return internal::modifiedCount(); }

std::wstring configPath() { return internal::configPath(); }
std::wstring profileDir() { return internal::profileDir(); }
std::wstring defaultDataDir() { return internal::defaultDataDir(); }
std::wstring currentProfile() { return internal::currentProfile(); }
std::vector<std::wstring> listProfiles() { return internal::listProfiles(); }
bool loadProfile(const std::wstring& name) { return internal::loadProfile(name); }
bool saveProfile(const std::wstring& name) { return internal::saveProfile(name); }
bool deleteProfile(const std::wstring& name) { return internal::deleteProfile(name); }
bool exportConfig(const std::wstring& file, std::wstring& err) { return internal::exportConfig(file, err); }
bool importConfig(const std::wstring& file, std::wstring& err, bool merge) {
  return internal::importConfig(file, err, merge);
}
bool backupConfig(std::wstring& file) { return internal::backupConfig(file); }
bool restoreConfig(const std::wstring& file, std::wstring& err) { return internal::restoreConfig(file, err); }

void load() { internal::load(); }
void save() { internal::save(); }
bool loaded() { return internal::loaded(); }
bool firstRun() { return internal::firstRun(); }
void init(HINSTANCE inst) { internal::init(inst); }
void setHost(const Host& h) { internal::setHost(h); }
const Host& host() { return internal::host(); }
void applyStartup() { internal::applyStartup(); }
void openSettings() { internal::openSettings(); }
void closeSettings() { internal::closeSettings(); }
bool settingsOpen() { return internal::settingsOpen(); }
void settingsThemeChanged() { internal::settingsThemeChanged(); }
std::wstring logPath() { return internal::logPath(); }
void logLine(const std::wstring& text) { internal::logLine(text); }
void openLogFile() { internal::openLogFile(); }
void clearLogFile() { internal::clearLogFile(); }

}  // namespace vyk
