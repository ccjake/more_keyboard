#include "crypto_cng.h"
#include "device_store.h"
#include "ipc.h"
#include "sync_app.h"
#include "word_store.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")

#include <atomic>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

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
  {
    std::ifstream in(joinPath(folder, L"english.tsv").c_str(), std::ios::binary);
    if (in) {
      std::string error;
      if (!engine.loadEnglish(in, &error)) {
        const std::string msg = "english.tsv: " + error + "\n";
        OutputDebugStringA(msg.c_str());
      }
    }
  }
  {
    std::ifstream in(joinPath(folder, L"chinese.lm").c_str(), std::ios::binary);
    if (in) {
      std::string error;
      if (!engine.loadLanguageModel(in, &error)) {
        const std::string msg = "chinese.lm: " + error + "\n";
        OutputDebugStringA(msg.c_str());
      }
    }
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

bool validWordsId(const std::string& id) {
  if (id.size() != 32) return false;
  for (char c : id) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return false;
  }
  return true;
}

std::string toHex(const mk::sync::Bytes& bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out(bytes.size() * 2, '0');
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    out[i * 2] = kDigits[(bytes[i] >> 4) & 0x0F];
    out[i * 2 + 1] = kDigits[bytes[i] & 0x0F];
  }
  return out;
}

std::string readSmallFile(const std::wstring& path) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) return {};
  char buf[64] = {};
  DWORD got = 0;
  const BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(h);
  if (ok == FALSE) return {};
  std::string text(buf, buf + got);
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
  return text;
}

bool writeSmallFile(const std::wstring& path, const std::string& text) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const BOOL ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  CloseHandle(h);
  return ok != FALSE && written == text.size();
}

std::string wordsSelfId(const std::wstring& folder, mk::sync::Crypto& crypto) {
  const std::wstring devices = joinPath(folder, L"devices");
  const DWORD attr = GetFileAttributesW(devices.c_str());
  if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    mk::win::DeviceStore store(devices, crypto);
    if (store.ok() && validWordsId(store.self().device.id)) return store.self().device.id;
  }
  const std::wstring idPath = joinPath(folder, L"words-id");
  const std::string existing = readSmallFile(idPath);
  if (validWordsId(existing)) return existing;
  mk::sync::Bytes rnd;
  if (!crypto.random(16, rnd) || rnd.size() != 16) return {};
  const std::string id = toHex(rnd);
  if (!writeSmallFile(idPath, id)) return {};
  return id;
}

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  INITCOMMONCONTROLSEX icc{};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_STANDARD_CLASSES;
  InitCommonControlsEx(&icc);

  const std::wstring argument = commandArgument();
  const bool openSettingsArg = argument == L"--settings";
  const bool startedWithoutDictArg = argument.empty() || openSettingsArg;
  std::wstring folder = startedWithoutDictArg ? std::wstring() : argument;
  if (folder.empty()) folder = joinPath(directoryOf(modulePath()), L"dict");

  const std::wstring pipeName = mk::win::defaultPipeName();
  if (serverAlreadyRunning(pipeName)) {
    if (openSettingsArg) {
      mk::win::PipeSource client(pipeName, 2000);
      client.openSettings();
    }
    return 2;
  }

  mk::Engine engine;
  if (!loadDictionaries(engine, folder)) return 1;

  std::unique_ptr<mk::sync::Crypto> crypto;
  std::unique_ptr<mk::win::WordStore> words;
  mk::win::WordsHandler handler;
  try {
    const std::wstring data = localAppFolder();
    crypto = mk::win::makeCrypto();
    if (!data.empty() && crypto) {
      const std::string selfId = wordsSelfId(data, *crypto);
      if (!selfId.empty()) {
        words = std::make_unique<mk::win::WordStore>(joinPath(data, L"words"), selfId, *crypto);
        words->attach(engine);
        mk::win::WordStore* store = words.get();
        handler.learn = [store](const std::vector<mk::WordKey>& keys) { return store->learn(keys); };
        handler.remove = [store](const mk::WordKey& key) { return store->remove(key); };
        handler.pin = [store](const mk::WordKey& key) { return store->addPhrase(key); };
      }
    }
  } catch (...) {
    words.reset();
    handler = {};
  }

  HANDLE settingsEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!settingsEvent) {
    return 1;
  }
  std::atomic<bool> settingsReady{false};
  std::atomic<mk::win::SyncApp*> syncApp{nullptr};
  mk::win::PipeServer server(engine, pipeName, handler, [&] {
    if (!settingsReady.load()) return false;
    return SetEvent(settingsEvent) != FALSE;
  }, [&] {
    mk::win::Prefs prefs;
    mk::win::SyncApp* app = syncApp.load();
    if (app != nullptr) prefs.englishPunct = app->englishPunct();
    return prefs;
  });
  if (!server.start()) {
    CloseHandle(settingsEvent);
    if (serverAlreadyRunning(pipeName)) {
      if (openSettingsArg) {
        mk::win::PipeSource client(pipeName, 2000);
        client.openSettings();
      }
      return 2;
    }
    return 1;
  }

  HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, L"Local\\more_keyboard.stop");
  if (!stopEvent) {
    server.stop();
    CloseHandle(settingsEvent);
    return 1;
  }

  std::unique_ptr<mk::win::SyncApp> sync;
  if (startedWithoutDictArg) {
    try {
      const std::wstring data = localAppFolder();
      if (!data.empty()) {
        sync = std::make_unique<mk::win::SyncApp>(data, words.get(),
                                                 [&engine](const mk::Languages& l) { engine.setLanguages(l); },
                                                 [&engine](mk::PinyinScheme s) { engine.setPinyinScheme(s); });
      }
    } catch (...) {
    }
  }
  settingsReady.store(sync != nullptr);
  syncApp.store(sync.get());
  if (openSettingsArg && sync) sync->showSettings();

  HANDLE waits[2] = {stopEvent, settingsEvent};
  for (;;) {
    const DWORD wait = MsgWaitForMultipleObjectsEx(2, waits, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) break;
    if (wait == WAIT_OBJECT_0 + 1 && sync) sync->showSettings();
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (sync && sync->dialogMessage(msg)) continue;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  settingsReady.store(false);
  syncApp.store(nullptr);
  server.stop();
  sync.reset();
  CloseHandle(stopEvent);
  CloseHandle(settingsEvent);
  return 0;
}
