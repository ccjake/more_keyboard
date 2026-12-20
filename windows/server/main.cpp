#include "ipc.h"
#include "sync_app.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")

#include <fstream>
#include <memory>
#include <string>

namespace {

std::wstring modulePath() {
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (n == 0) return {};
    if (n < path.size()) {
      path.resize(n);
      return path;
    }
    path.resize(path.size() * 2);
  }
}

std::wstring directoryOf(const std::wstring& path) {
  const std::size_t slash = path.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return L".";
  return path.substr(0, slash);
}

std::wstring joinPath(const std::wstring& dir, const wchar_t* file) {
  if (dir.empty()) return file;
  if (dir.back() == L'\\' || dir.back() == L'/') return dir + file;
  return dir + L'\\' + file;
}

std::wstring trimArg(std::wstring arg) {
  while (!arg.empty() && (arg.front() == L' ' || arg.front() == L'\t')) arg.erase(arg.begin());
  while (!arg.empty() && (arg.back() == L' ' || arg.back() == L'\t')) arg.pop_back();
  if (arg.size() >= 2 && arg.front() == L'"' && arg.back() == L'"') {
    arg = arg.substr(1, arg.size() - 2);
  }
  return arg;
}

bool loadDictionaries(mk::Engine& engine, const std::wstring& folder) {
  {
    std::ifstream in(joinPath(folder, L"pinyin.tsv").c_str(), std::ios::binary);
    if (!in || !engine.loadPinyin(in, nullptr)) return false;
  }
  {
    std::ifstream in(joinPath(folder, L"german.tsv").c_str(), std::ios::binary);
    if (!in || !engine.loadGerman(in, nullptr)) return false;
  }
  return true;
}

bool serverAlreadyRunning(const std::wstring& pipeName) {
  if (pipeName.empty()) return false;
  HANDLE h = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                         SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    CloseHandle(h);
    return true;
  }
  return GetLastError() == ERROR_PIPE_BUSY;
}

std::wstring commandArgument() {
  const wchar_t* cmd = GetCommandLineW();
  if (!cmd) return {};
  if (*cmd == L'"') {
    ++cmd;
    while (*cmd && *cmd != L'"') ++cmd;
    if (*cmd == L'"') ++cmd;
  } else {
    while (*cmd && *cmd != L' ' && *cmd != L'\t') ++cmd;
  }
  while (*cmd == L' ' || *cmd == L'\t') ++cmd;
  return trimArg(cmd);
}

std::wstring localAppFolder() {
  PWSTR path = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)) || path == nullptr) {
    return {};
  }
  std::wstring folder = path;
  CoTaskMemFree(path);
  folder = joinPath(folder, L"more_keyboard");
  if (CreateDirectoryW(folder.c_str(), nullptr) == FALSE && GetLastError() != ERROR_ALREADY_EXISTS) {
    return {};
  }
  return folder;
}

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  INITCOMMONCONTROLSEX icc{};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_STANDARD_CLASSES;
  InitCommonControlsEx(&icc);

  const std::wstring argument = commandArgument();
  const bool startedWithoutDictArg = argument.empty();
  std::wstring folder = argument;
  if (folder.empty()) folder = joinPath(directoryOf(modulePath()), L"dict");

  const std::wstring pipeName = mk::win::defaultPipeName();
  if (serverAlreadyRunning(pipeName)) return 2;

  mk::Engine engine;
  if (!loadDictionaries(engine, folder)) return 1;

  mk::win::PipeServer server(engine, pipeName);
  if (!server.start()) {
    return serverAlreadyRunning(pipeName) ? 2 : 1;
  }

  HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, L"Local\\more_keyboard.stop");
  if (!stopEvent) {
    server.stop();
    return 1;
  }

  std::unique_ptr<mk::win::SyncApp> sync;
  if (startedWithoutDictArg) {
    try {
      const std::wstring data = localAppFolder();
      if (!data.empty()) sync = std::make_unique<mk::win::SyncApp>(data);
    } catch (...) {
    }
  }

  for (;;) {
    const DWORD wait =
        MsgWaitForMultipleObjectsEx(1, &stopEvent, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) break;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (sync && sync->dialogMessage(msg)) continue;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  sync.reset();
  server.stop();
  CloseHandle(stopEvent);
  return 0;
}
