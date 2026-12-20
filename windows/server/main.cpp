#include "ipc.h"

#include <windows.h>

#include <fstream>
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

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  std::wstring folder = commandArgument();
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

  WaitForSingleObject(stopEvent, INFINITE);
  server.stop();
  CloseHandle(stopEvent);
  return 0;
}
