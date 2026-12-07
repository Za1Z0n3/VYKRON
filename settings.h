#pragma once
// VYKRON settings framework: a table-driven registry, JSON persistence, profiles and the
// settings window.  Adding a new option only requires one row in the catalog (settings_core.cpp).
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <utility>

namespace vyk {

enum class SType { Bool, Int, Float, String, Enum, Color, FilePath, DirPath, Keybind, Array, Object };
enum class SApply { Immediate, MediaReload, Restart };

struct SDef {
  const char* id;        // technical name, e.g. "ui.scale"
  const char* name;      // display name
  const char* desc;      // one-line description
  const char* cat;       // category id
  const char* group;     // section inside the category
  SType type;
  const char* def;       // default value (string form)
  double minv, maxv;     // numeric limits (0,0 = none)
  bool restart;          // takes effect after restart
  bool advanced;         // only shown in advanced mode
  SApply apply;          // when the value is applied
  const char* options;   // enum values separated by '|'
  const char* keywords;  // extra search words / synonyms
};

struct SCategory { const char* id; const char* name; const char* hint; };

struct KeyChord { bool ctrl = false, alt = false, shift = false, dbl = false; UINT vk = 0; };

// Everything the settings UI needs from the player.  Keeping this as callbacks means the
// settings module has no dependency on player internals.
struct Host {
  HWND owner = nullptr;
  HINSTANCE inst = nullptr;
  double scale = 1.0;
  bool dark = false;
  COLORREF bg{}, panel{}, text{}, muted{}, accent{}, button{}, control{}, timeline{};
  HFONT font = nullptr, fontSmall = nullptr;
  std::function<void(const std::string& id)> apply;             // apply one setting now
  std::function<void()> applyAll;                               // apply everything now
  std::function<void(const std::string& cmd, const std::string& param)> command;  // player actions
  std::function<bool()> playing;
  std::function<double()> position;
  std::function<double()> duration;
  std::function<int()> videoWidth;
  std::function<int()> videoHeight;
  std::function<std::string()> codec;
  std::function<bool()> hasAudio;
  std::function<bool()> hasSubtitles;
  std::function<void(const std::wstring&)> toast;
  std::function<void()> refresh;                                // theme / scale changed
  std::function<void(HWND)> windowIcon;                         // apply the player's theme-matched icon
  std::function<std::wstring()> audioDevices;                   // "label|label|..."
  std::function<std::wstring()> gpuAdapters;                    // "label|label|..."
  // Themed replacements for the native message boxes, owned by the window that asks.
  std::function<void(HWND, const std::wstring&, const std::wstring&)> showText;
  std::function<bool(HWND, const std::wstring&, const std::wstring&, const std::wstring&)> confirm;
  std::function<bool(HWND, const std::wstring&, const std::wstring&, std::wstring&)> prompt;
};

void init(HINSTANCE inst);
void setHost(const Host& h);
const Host& host();

void load();
void save();
bool loaded();
bool firstRun();
void applyStartup();

void openSettings();
void closeSettings();
bool settingsOpen();
void settingsThemeChanged();

// ---- typed accessors ----
bool b(const char* id);
int i(const char* id);
double f(const char* id);
std::string s(const char* id);
std::wstring w(const char* id);
COLORREF color(const char* id);
void set(const char* id, const std::string& value);
void resetCategory(const std::string& cat);
void resetAll();
void saveNow();
int modifiedCount();

const std::vector<SDef>& defs();
const std::vector<SCategory>& categories();
const SDef* def(const std::string& id);
bool available(const char* id);  // the player reads this setting, so the UI may show it

std::wstring configPath();
std::wstring profileDir();
std::wstring defaultDataDir();

// ---- profiles / config ----
std::vector<std::wstring> listProfiles();
bool loadProfile(const std::wstring& name);
bool saveProfile(const std::wstring& name);
bool deleteProfile(const std::wstring& name);
std::wstring currentProfile();
bool exportConfig(const std::wstring& file, std::wstring& err);
bool importConfig(const std::wstring& file, std::wstring& err, bool merge);
bool backupConfig(std::wstring& file);
bool restoreConfig(const std::wstring& file, std::wstring& err);

// ---- keybinds / mouse ----
const std::vector<std::pair<const char*, const char*>>& keyActions();
std::string defaultBinding(const char* action);
std::string binding(const char* action);
void setBinding(const char* action, const std::string& text);
bool bindingConflict(const char* action, const std::string& text, std::string& other);
bool dispatchKey(UINT vk, bool ctrl, bool alt, bool shift, bool repeat);
bool dispatchMouse(const char* slot, bool dbl = false);
void applyKeyProfile(const std::string& profile);
std::vector<KeyChord> parseBinding(const std::string& text);
std::string keyChordName(const KeyChord& c);
std::wstring vkName(UINT vk);

// ---- macros ----
void runTrigger(const char* trigger);
void macroTick();
void openMacroEditor();

// ---- transcode queue ----
void queueAdd(const std::wstring& input, const std::wstring& output, const std::wstring& args,
              const std::wstring& label);
void queueShow();
int queueActive();
void queueShutdown();

// ---- logs ----
void logLine(const std::wstring& text);
std::wstring logPath();
void openLogFile();
void clearLogFile();

}  // namespace vyk
