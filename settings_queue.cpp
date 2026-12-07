#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings_internal.h"
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "ui_kit.h"

namespace vyk {
namespace {

enum class JobStatus { Queued, Running, Paused, Done, Failed, Cancelled };

struct Job {
  int id = 0;
  std::wstring label, input, output, args;
  JobStatus status = JobStatus::Queued;
  double progress = 0;      // 0..100
  double duration = 0;      // seconds (0 = unknown)
  double position = 0;      // seconds
  double speed = 0;         // encoding speed multiplier
  std::wstring error;
  HANDLE process = nullptr;
  bool cancelRequested = false;
};

std::mutex gMu;
std::vector<std::shared_ptr<Job>> gJobs;
int gNextId = 1;

HWND hQueue, hQList;
std::vector<HWND> hQButtons;

std::wstring ffmpegPath() {
  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring p(exe);
  size_t slash = p.find_last_of(L"\\/");
  if (slash != std::wstring::npos) {
    std::wstring local = p.substr(0, slash + 1) + L"ffmpeg.exe";
    if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES) return local;
  }
  return L"ffmpeg.exe";
}

std::wstring quote(const std::wstring& s) {
  std::wstring out = L"\"";
  for (wchar_t c : s) {
    if (c == L'"') out += L'\\';
    out += c;
  }
  out += L'"';
  return out;
}

typedef LONG NTSTATUS;
typedef NTSTATUS(NTAPI* PNtProcessOp)(HANDLE);

PNtProcessOp ntOp(const char* name) {
  static HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  return ntdll ? (PNtProcessOp)GetProcAddress(ntdll, name) : nullptr;
}

void pump();

double parseClock(const std::string& t) {
  int h = 0, m = 0;
  double s = 0;
  if (sscanf(t.c_str(), "%d:%d:%lf", &h, &m, &s) == 3) return h * 3600.0 + m * 60.0 + s;
  if (sscanf(t.c_str(), "%d:%lf", &m, &s) == 2) return m * 60.0 + s;
  return atof(t.c_str());
}

void parseLine(const std::shared_ptr<Job>& j, std::string line) {
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line.rfind("out_time_ms=", 0) == 0) {
    double us = atof(line.c_str() + 12);
    std::lock_guard<std::mutex> lk(gMu);
    j->position = us / 1e6;
  } else if (line.rfind("out_time_us=", 0) == 0) {
    double us = atof(line.c_str() + 12);
    std::lock_guard<std::mutex> lk(gMu);
    j->position = us / 1e6;
  } else if (line.rfind("out_time=", 0) == 0) {
    double s = parseClock(line.substr(9));
    std::lock_guard<std::mutex> lk(gMu);
    if (s > 0) j->position = s;
  } else if (line.rfind("speed=", 0) == 0) {
    double sp = atof(line.c_str() + 6);
    std::lock_guard<std::mutex> lk(gMu);
    j->speed = sp;
  } else if (line.rfind("Duration:", 0) == 0) {
    size_t p = line.find(':');
    if (p != std::string::npos) {
      std::string t = line.substr(p + 1);
      size_t comma = t.find(',');
      if (comma != std::string::npos) t = t.substr(0, comma);
      double d = parseClock(t);
      std::lock_guard<std::mutex> lk(gMu);
      if (d > 0) j->duration = d;
    }
  } else if (line.find("Error") != std::string::npos || line.find("error") != std::string::npos ||
             line.find("Invalid") != std::string::npos || line.find("failed") != std::string::npos) {
    std::lock_guard<std::mutex> lk(gMu);
    std::wstring w = internal::u2w(line);
    if (j->error.size() < 600) j->error += w + L"\n";
  }
}

void runJob(std::shared_ptr<Job> j) {
  std::wstring cmd = quote(ffmpegPath()) + L" -hide_banner -y -i " + quote(j->input) + L" " + j->args +
                     L" -progress pipe:1 -nostats " + quote(j->output);
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) {
    std::lock_guard<std::mutex> lk(gMu);
    j->status = JobStatus::Failed;
    j->error = L"Could not create the FFmpeg output pipe.";
    return;
  }
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = wr;
  si.hStdError = wr;
  si.hStdInput = nullptr;
  PROCESS_INFORMATION pi{};
  std::wstring mut = cmd;
  if (!CreateProcessW(nullptr, mut.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    CloseHandle(rd);
    CloseHandle(wr);
    std::lock_guard<std::mutex> lk(gMu);
    j->status = JobStatus::Failed;
    j->error = L"FFmpeg could not be started. Make sure ffmpeg.exe is next to vykron.exe.";
    return;
  }
  CloseHandle(wr);
  {
    std::lock_guard<std::mutex> lk(gMu);
    j->process = pi.hProcess;
    if (j->cancelRequested) TerminateProcess(pi.hProcess, 1);
  }
  std::string acc;
  char buf[4096];
  for (;;) {
    DWORD n = 0;
    if (!ReadFile(rd, buf, sizeof buf, &n, nullptr) || n == 0) break;
    acc.append(buf, n);
    size_t pos;
    while ((pos = acc.find('\n')) != std::string::npos) {
      std::string line = acc.substr(0, pos);
      acc.erase(0, pos + 1);
      parseLine(j, line);
    }
    if (acc.size() > 1 << 20) acc.clear();
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(rd);
  CloseHandle(pi.hThread);
  {
    std::lock_guard<std::mutex> lk(gMu);
    j->process = nullptr;
    if (j->status == JobStatus::Running || j->status == JobStatus::Paused) {
      if (code == 0) {
        j->status = JobStatus::Done;
        j->progress = 100;
      } else if (j->cancelRequested) {
        j->status = JobStatus::Cancelled;
      } else {
        j->status = JobStatus::Failed;
        if (j->error.empty())
          j->error = L"FFmpeg exited with code " + std::to_wstring((int)code) + L".";
      }
    }
  }
  CloseHandle(pi.hProcess);
  pump();
}

void pump() {
  std::vector<std::shared_ptr<Job>> toStart;
  {
    std::lock_guard<std::mutex> lk(gMu);
    int running = 0;
    for (const auto& j : gJobs)
      if (j->status == JobStatus::Running || j->status == JobStatus::Paused) ++running;
    int maxParallel = std::clamp(i("tc.parallel"), 1, 8);
    for (const auto& j : gJobs) {
      if (running >= maxParallel) break;
      if (j->status == JobStatus::Queued) {
        j->status = JobStatus::Running;
        j->cancelRequested = false;
        j->progress = 0;
        j->position = 0;
        j->speed = 0;
        j->error.clear();
        toStart.push_back(j);
        ++running;
      }
    }
  }
  for (auto& j : toStart) std::thread(runJob, j).detach();
}

std::wstring statusText(JobStatus s) {
  switch (s) {
    case JobStatus::Queued: return L"Queued";
    case JobStatus::Running: return L"Running";
    case JobStatus::Paused: return L"Paused";
    case JobStatus::Done: return L"Done";
    case JobStatus::Failed: return L"Failed";
    case JobStatus::Cancelled: return L"Cancelled";
  }
  return L"?";
}

std::wstring fmtClock(double s) {
  if (s < 0 || s > 359999) return L"--:--";
  int total = (int)(s + 0.5);
  wchar_t b[32];
  swprintf(b, 32, L"%02d:%02d:%02d", total / 3600, (total / 60) % 60, total % 60);
  return b;
}

std::wstring jobLine(const Job& j) {
  std::wstring line = L"[" + statusText(j.status) + L"]  " + (j.label.empty() ? j.output : j.label);
  if (j.status == JobStatus::Running || j.status == JobStatus::Paused || j.status == JobStatus::Done) {
    wchar_t b[64];
    swprintf(b, 64, L"   %.1f%%", j.progress);
    line += b;
    if (j.speed > 0.001) {
      swprintf(b, 64, L"   %.2fx", j.speed);
      line += b;
    }
    if (j.duration > 0 && j.speed > 0.001 && j.status == JobStatus::Running) {
      double eta = std::max(0.0, (j.duration - j.position) / j.speed);
      line += L"   ETA " + fmtClock(eta);
    }
  }
  if (j.status == JobStatus::Failed && !j.error.empty()) {
    std::wstring e = j.error;
    size_t nl = e.find(L'\n');
    if (nl != std::wstring::npos) e.resize(nl);
    line += L"   \u2014 " + e;
  }
  return line;
}

void refreshList() {
  if (!hQList) return;
  int sel = (int)SendMessageW(hQList, LB_GETCURSEL, 0, 0);
  SendMessageW(hQList, WM_SETREDRAW, FALSE, 0);  // the twice-a-second refill repaints once, without flashing
  SendMessageW(hQList, LB_RESETCONTENT, 0, 0);
  std::lock_guard<std::mutex> lk(gMu);
  for (const auto& j : gJobs) {
    if (j->duration > 0) {
      double p = j->position / j->duration * 100.0;
      j->progress = std::clamp(p, 0.0, 99.9);
      if (j->status == JobStatus::Done) j->progress = 100;
    }
    std::wstring line = jobLine(*j);
    SendMessageW(hQList, LB_ADDSTRING, 0, (LPARAM)line.c_str());
  }
  if (sel >= 0 && sel < (int)gJobs.size()) SendMessageW(hQList, LB_SETCURSEL, sel, 0);
  SendMessageW(hQList, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(hQList, nullptr, TRUE);
}

int selectedJob() {
  if (!hQList) return -1;
  int sel = (int)SendMessageW(hQList, LB_GETCURSEL, 0, 0);
  if (sel < 0 || sel >= (int)gJobs.size()) return -1;
  return sel;
}

void pauseJob(bool pause) {
  int idx = selectedJob();
  if (idx < 0) return;
  std::lock_guard<std::mutex> lk(gMu);
  auto& j = gJobs[idx];
  if (!j->process) return;
  if (pause && j->status == JobStatus::Running) {
    auto op = ntOp("NtSuspendProcess");
    if (op) op(j->process);
    j->status = JobStatus::Paused;
  } else if (!pause && j->status == JobStatus::Paused) {
    auto op = ntOp("NtResumeProcess");
    if (op) op(j->process);
    j->status = JobStatus::Running;
  }
}

void cancelJob() {
  int idx = selectedJob();
  if (idx < 0) return;
  std::lock_guard<std::mutex> lk(gMu);
  auto& j = gJobs[idx];
  j->cancelRequested = true;
  if (j->process) TerminateProcess(j->process, 1);
  if (j->status == JobStatus::Queued || j->status == JobStatus::Paused) j->status = JobStatus::Cancelled;
}

void retryJob() {
  int idx = selectedJob();
  if (idx < 0) return;
  {
    std::lock_guard<std::mutex> lk(gMu);
    auto& j = gJobs[idx];
    if (j->status == JobStatus::Running || j->status == JobStatus::Paused) return;
    j->status = JobStatus::Queued;
    j->cancelRequested = false;
    j->progress = 0;
    j->position = 0;
    j->speed = 0;
    j->error.clear();
  }
  pump();
}

void removeJob() {
  int idx = selectedJob();
  if (idx < 0) return;
  std::lock_guard<std::mutex> lk(gMu);
  if (gJobs[idx]->status == JobStatus::Running || gJobs[idx]->status == JobStatus::Paused) return;
  gJobs.erase(gJobs.begin() + idx);
}

void clearFinished() {
  std::lock_guard<std::mutex> lk(gMu);
  gJobs.erase(std::remove_if(gJobs.begin(), gJobs.end(),
                             [](const std::shared_ptr<Job>& j) {
                               return j->status == JobStatus::Done || j->status == JobStatus::Failed ||
                                      j->status == JobStatus::Cancelled;
                             }),
              gJobs.end());
}

LRESULT CALLBACK queueProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ui::paint_panel(h); return 0;
    case WM_CTLCOLORLISTBOX: return ui::ctl_field((HDC)w);
    case WM_DRAWITEM: {
      auto* di = (DRAWITEMSTRUCT*)l;
      if (di->CtlType == ODT_LISTBOX) ui::list_row(di);
      else ui::button(di, ui::PANEL, ui::SECONDARY);
      return TRUE;
    }
    case WM_TIMER:
      pump();
      refreshList();
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(w);
      switch (id) {
        case 20: pauseJob(true); break;
        case 21: pauseJob(false); break;
        case 22: cancelJob(); break;
        case 23: retryJob(); break;
        case 24: removeJob(); break;
        case 25: clearFinished(); break;
        case 26:
          DestroyWindow(h);
          return 0;
      }
      refreshList();
      return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      KillTimer(h, 1);
      hQueue = nullptr;
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

}  // namespace

void queueAdd(const std::wstring& input, const std::wstring& output, const std::wstring& args,
              const std::wstring& label) {
  auto j = std::make_shared<Job>();
  {
    std::lock_guard<std::mutex> lk(gMu);
    j->id = gNextId++;
    j->input = input;
    j->output = output;
    j->args = args;
    j->label = label;
    gJobs.push_back(j);
  }
  pump();
}

int queueActive() {
  std::lock_guard<std::mutex> lk(gMu);
  int n = 0;
  for (const auto& j : gJobs)
    if (j->status == JobStatus::Queued || j->status == JobStatus::Running || j->status == JobStatus::Paused) ++n;
  return n;
}

void queueShutdown() {
  std::lock_guard<std::mutex> lk(gMu);
  for (auto& j : gJobs) {
    j->cancelRequested = true;
    if (j->process) TerminateProcess(j->process, 1);
  }
}

void queueShow() {
  using namespace internal;
  if (hQueue) {
    ShowWindow(hQueue, SW_SHOW);
    SetForegroundWindow(hQueue);
    refreshList();
    return;
  }
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.hInstance = gHost.inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpfnWndProc = queueProc;
    wc.lpszClassName = L"VykQueue";
    RegisterClassW(&wc);
    registered = true;
  }
  hQueue = ui::create(L"VykQueue", L"Transcode Queue", 820, 404, gHost.owner);
  if (!hQueue) return;
  if (gHost.windowIcon) gHost.windowIcon(hQueue);
  hQList = CreateWindowExW(0, L"LISTBOX", L"",
                           WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED |
                               LBS_HASSTRINGS,
                           28, 28, 764, 288, hQueue, (HMENU)19, gHost.inst, nullptr);
  struct { const wchar_t* t; int id; int x, w; } btns[] = {
      {L"Pause", 20, 20, 84},   {L"Resume", 21, 112, 92},  {L"Cancel", 22, 212, 84},
      {L"Retry", 23, 304, 80},  {L"Remove", 24, 392, 92},  {L"Clear finished", 25, 492, 132},
      {L"Close", 26, 716, 84}};
  for (const auto& b : btns) {
    HWND c = CreateWindowW(L"BUTTON", b.t, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, b.x, 356, b.w, 34, hQueue,
                           (HMENU)(INT_PTR)b.id, gHost.inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)ui::font(14, true), FALSE);
  }
  SendMessageW(hQList, WM_SETFONT, (WPARAM)ui::font(14), FALSE);
  SendMessageW(hQList, LB_SETITEMHEIGHT, 0, 30);
  SetPropW(hQList, L"uiWell", (HANDLE)1);
  SetPropW(hQueue, L"uiFooter", (HANDLE)(INT_PTR)340);
  if (gHost.dark) SetWindowTheme(hQList, L"DarkMode_Explorer", nullptr);  // dark scrollbar
  ui::skin(hQueue, ui::PANEL);
  SetTimer(hQueue, 1, 500, nullptr);
  refreshList();
  ShowWindow(hQueue, SW_SHOW);
}

}  // namespace vyk
