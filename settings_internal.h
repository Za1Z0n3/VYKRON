#pragma once
#include "settings.h"
#include <string>
#include <map>
#include <vector>

namespace vyk {
namespace internal {

extern std::map<std::string, std::string> values;
extern std::string profileName;
extern bool firstRunFlag;
extern Host gHost;

std::wstring u2w(const std::string& s);
std::string w2u(const std::wstring& s);
std::wstring appDataDir();
bool ensureDir(const std::wstring& dir);
bool readFile(const std::wstring& path, std::string& out);
bool writeFile(const std::wstring& path, const std::string& data);
bool normalize(const SDef& d, std::string& v);
bool writeConfigFile(const std::wstring& path);
bool readConfigFile(const std::wstring& path, bool merge);
std::wstring joinPath(const std::wstring& a, const std::wstring& b);

// ---- tiny JSON ----
struct J {
  enum T { Nul, Bool, Num, Str, Arr, Obj } t = Nul;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<J> a;
  std::vector<std::pair<std::string, J>> o;
  const J* get(const std::string& key) const;
  J* get(const std::string& key);
  void set(const std::string& key, J v);
};
bool parseJson(const std::string& text, J& out, std::string& err);
std::string dumpJson(const J& v);

// ---- UI helpers implemented in settings_ui.cpp ----
void uiInit(HINSTANCE inst);
void uiOpen();
void uiClose();
void uiThemeChanged();
HWND uiHwnd();
void uiToast(const std::wstring& text);
void uiRebuild();
void uiRefreshStatus();
void uiShowText(const std::wstring& title, const std::wstring& body);
bool uiPrompt(const std::wstring& title, const std::wstring& label, std::wstring& value);
std::wstring uiPickFile(bool save, const wchar_t* filter, const std::wstring& defName);
std::wstring uiPickFolder(const std::wstring& current);
void uiProfileChanged();

// ---- config helpers ----
void reloadFromMap();
void saveProfileIfCustom();

// ---- macros ----
const std::vector<std::pair<std::string, std::string>>& macroHotkeys();
void runMacroByName(const std::string& name);
void macrosInit();

}  // namespace internal
}  // namespace vyk
