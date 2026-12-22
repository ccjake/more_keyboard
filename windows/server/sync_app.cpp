#include "sync_app.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>

#include "clipboard.h"
#include "crypto_cng.h"
#include "device_store.h"
#include "discovery.h"
#include "mk/sync.h"
#include "sync_node.h"
#include "word_store.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ws2_32.lib")
// Buttons in the style of the system.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' \
version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace mk::win {
namespace {

constexpr wchar_t kWndClass[] = L"mk.win.syncapp";
constexpr wchar_t kPairClass[] = L"mk.win.pairing";
constexpr wchar_t kSettingsClass[] = L"mk.win.settings";
constexpr UINT kTrayId = 1;
constexpr UINT kTrayMsg = WM_APP + 1;
constexpr UINT kMsgFound = WM_APP + 2;
constexpr UINT kMsgText = WM_APP + 3;
constexpr UINT kMsgCode = WM_APP + 4;
constexpr UINT kMsgPairEnd = WM_APP + 5;
constexpr UINT kMsgDevices = WM_APP + 6;
constexpr UINT kMsgNet = WM_APP + 7;
constexpr UINT kTimerRefresh = 1;
constexpr UINT kTimerNet = 2;
constexpr UINT kTimerSettings = 3;
constexpr UINT kIdSync = 100;
constexpr UINT kIdAllow = 101;
constexpr UINT kIdLeave = 102;
constexpr UINT kIdSyncWords = 103;
constexpr UINT kIdSettings = 104;
constexpr UINT kIdPairBase = 200;
constexpr UINT kIdUnpairBase = 400;
constexpr UINT kPairSame = 501;
constexpr UINT kPairDiff = 502;
constexpr UINT kSetSync = 700;     // checkbox 剪贴板同步
constexpr UINT kSetWords = 701;    // checkbox 同步学到的词
constexpr UINT kSetMembers = 702;  // listbox: device group
constexpr UINT kSetRemove = 703;   // button 移出设备组
constexpr UINT kSetLeave = 704;    // button 离开设备组
constexpr UINT kSetFound = 705;    // listbox: devices nearby that are not in the group
constexpr UINT kSetPair = 706;     // button 添加
constexpr UINT kSetAllow = 707;    // button 允许加入（2 分钟）
constexpr UINT kSetStatus = 708;   // static: last message (joined, failed, allowing …)
constexpr UINT kSetHint = 709;     // static: help text
constexpr UINT kSetSyncHint = 710;
constexpr UINT kSetSelf = 711;
constexpr UINT kSetGroupBox = 712;
constexpr UINT kSetAddBox = 713;
constexpr UINT kSetTray = 714;    // checkbox: icon in the notification area
constexpr UINT kSetEnglishPunct = 715;  // checkbox: English punctuation only
constexpr UINT kSetLangLabel = 716;     // static: 候选语言
constexpr UINT kSetLangZh = 717;        // checkbox: 中文
constexpr UINT kSetLangDe = 718;        // checkbox: 德语
constexpr UINT kSetLangEn = 719;        // checkbox: 英语
constexpr UINT kSetAbout = 720;         // static: version and licence
constexpr DWORD kSettingsRefreshMs = 3000;
constexpr DWORD kRefreshMs = 60000;
constexpr DWORD kNetGapMs = 5000;
constexpr ULONGLONG kForgetMs = 5 * 60000;  // devices not heard of any more
constexpr std::size_t kMaxFound = 64;

std::wstring joinPath(const std::wstring& dir, const wchar_t* file) {
  if (dir.empty()) return file;
  if (dir.back() == L'\\' || dir.back() == L'/') return dir + file;
  return dir + L'\\' + file;
}

void wipeString(std::string& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size());
  text.clear();
}

bool utf8ToWide(const std::string& text, std::wstring& out) {
  out.clear();
  if (text.empty()) return true;
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0);
  if (n <= 0) return false;
  out.resize(static_cast<std::size_t>(n));
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                             out.data(), n) == n;
}

std::wstring escapeMenu(const std::wstring& name) {
  std::wstring out;
  out.reserve(name.size());
  for (wchar_t c : name) {
    if (c == L'&') out += L"&&";
    else out.push_back(c);
  }
  return out;
}

std::wstring displayName(const std::string& utf8, const std::string& id) {
  std::wstring wide;
  if (!utf8.empty() && utf8ToWide(utf8, wide) && !wide.empty()) return wide;
  std::wstring fallback;
  utf8ToWide(id, fallback);
  if (fallback.size() > 8) fallback.resize(8);
  return fallback.empty() ? L"设备" : fallback;
}

bool fileExists(const std::wstring& path) {
  const DWORD attr = GetFileAttributesW(path.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

int scale(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi == 0 ? 96 : dpi), 96); }

UINT dpiOf(HWND hwnd) {
  if (hwnd != nullptr) {
    const UINT dpi = GetDpiForWindow(hwnd);
    if (dpi != 0) return dpi;
  }
  const UINT sys = GetDpiForSystem();
  return sys == 0 ? 96 : sys;
}

struct FoundMsg {
  FoundDevice device;
  ULONGLONG at = GetTickCount64();
};

struct TextMsg {
  std::string text;
  ~TextMsg() { wipeString(text); }
};

struct CodeMsg {
  std::uint64_t pairing = 0;
  std::string code;
  mk::sync::Device peer;
};

struct PairEndMsg {
  std::uint64_t pairing = 0;
  bool success = false;
};

bool postOwned(HWND hwnd, UINT msg, void* payload) {
  if (hwnd != nullptr && PostMessageW(hwnd, msg, 0, reinterpret_cast<LPARAM>(payload)) != FALSE) {
    return true;
  }
  return false;
}

HICON appIcon() {
  HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  if (icon == nullptr) icon = LoadIconW(nullptr, IDI_APPLICATION);
  return icon;
}

int listSel(HWND hwnd, UINT id) {
  return static_cast<int>(SendDlgItemMessageW(hwnd, static_cast<int>(id), LB_GETCURSEL, 0, 0));
}

#ifndef MK_VERSION
#define MK_VERSION "dev"
#endif
#define MK_WIDEN2(x) L##x
#define MK_WIDEN(x) MK_WIDEN2(x)

std::wstring aboutText() {
  std::wstring text = L"关于：版本 ";
  text += MK_WIDEN(MK_VERSION);
  text += L" · GPL-3.0 · github.com/ccjake/more_keyboard";
  return text;
}

}  // namespace

struct SyncApp::Impl {
  std::wstring folder;
  std::wstring settingsPath;
  std::wstring storePath;
  WordStore* words = nullptr;
  std::function<void(const mk::Languages&)> onLanguages;
  mk::Languages languagesOn;
  std::mutex wordsMu;
  HWND hwnd = nullptr;
  HWND pairHwnd = nullptr;
  HWND settingsHwnd = nullptr;
  UINT taskbarCreated = 0;
  bool iconAdded = false;
  bool trayOn = false;
  std::atomic<bool> englishPunctOn{false};
  bool syncOn = false;
  bool syncWordsOn = true;
  bool classRegistered = false;
  bool pairClassRegistered = false;
  bool settingsClassRegistered = false;
  HANDLE ipNotify = nullptr;
  ULONGLONG lastRefresh = 0;

  std::unique_ptr<mk::sync::Crypto> crypto;
  std::unique_ptr<DeviceStore> store;
  std::unique_ptr<SyncNode> node;
  std::unique_ptr<Discovery> discovery;
  std::unique_ptr<Clipboard> clipboard;

  std::map<std::string, FoundMsg> found;
  std::vector<FoundDevice> menuFound;
  std::vector<mk::sync::Device> menuPaired;
  std::vector<FoundDevice> settingsFound;
  std::vector<mk::sync::Device> settingsPaired;
  std::string settingsFoundSel;
  std::string settingsMemberSel;

  std::uint64_t pairingId = 0;
  std::wstring pairPeer;
  std::wstring pairCode;
  HFONT pairFont = nullptr;
  HFONT pairBigFont = nullptr;
  HFONT settingsFont = nullptr;
  UINT pairDpi = 96;
  UINT settingsDpi = 96;
  bool pairAnswered = false;
  bool busy = false;  // a menu or question is open

  static Impl* from(HWND hwnd) {
    return reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }

  bool readSyncSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"sync", 0, settingsPath.c_str()) != 0;
  }

  void writeSyncSetting(bool on) const {
    WritePrivateProfileStringW(L"more_keyboard", L"sync", on ? L"1" : L"0", settingsPath.c_str());
  }

  bool readTraySetting() const {  // off at first: the candidate bar has a settings button
    return GetPrivateProfileIntW(L"more_keyboard", L"tray", 0, settingsPath.c_str()) != 0;
  }

  void setTray(bool on) {
    trayOn = on;
    WritePrivateProfileStringW(L"more_keyboard", L"tray", on ? L"1" : L"0", settingsPath.c_str());
    if (on) {
      if (!iconAdded) addIcon();
    } else {
      removeIcon();
    }
  }

  bool readEnglishPunctSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"english_punct", 0, settingsPath.c_str()) != 0;
  }

  void setEnglishPunct(bool on) {
    englishPunctOn.store(on);
    WritePrivateProfileStringW(L"more_keyboard", L"english_punct", on ? L"1" : L"0", settingsPath.c_str());
  }

  mk::Languages readLanguagesSetting() const {
    mk::Languages languages;
    languages.chinese = GetPrivateProfileIntW(L"more_keyboard", L"lang_zh", 1, settingsPath.c_str()) != 0;
    languages.german = GetPrivateProfileIntW(L"more_keyboard", L"lang_de", 1, settingsPath.c_str()) != 0;
    languages.english = GetPrivateProfileIntW(L"more_keyboard", L"lang_en", 0, settingsPath.c_str()) != 0;
    if (!languages.chinese && !languages.german && !languages.english) return mk::Languages{};
    return languages;
  }

  void setLanguages(const mk::Languages& languages) {
    languagesOn = languages;
    WritePrivateProfileStringW(L"more_keyboard", L"lang_zh", languages.chinese ? L"1" : L"0", settingsPath.c_str());
    WritePrivateProfileStringW(L"more_keyboard", L"lang_de", languages.german ? L"1" : L"0", settingsPath.c_str());
    WritePrivateProfileStringW(L"more_keyboard", L"lang_en", languages.english ? L"1" : L"0", settingsPath.c_str());
    if (onLanguages) onLanguages(languagesOn);
  }

  bool readSyncWordsSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"sync_words", 1, settingsPath.c_str()) != 0;
  }

  void writeSyncWordsSetting(bool on) const {
    WritePrivateProfileStringW(L"more_keyboard", L"sync_words", on ? L"1" : L"0", settingsPath.c_str());
  }

  HWND dialogOwner() const {
    if (settingsHwnd != nullptr && (GetWindowLongW(settingsHwnd, GWL_STYLE) & WS_VISIBLE) != 0) {
      return settingsHwnd;
    }
    return hwnd;
  }

  void setStatus(const wchar_t* text) {
    if (settingsHwnd != nullptr) SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetStatus), text);
  }

  void balloon(const wchar_t* text, DWORD flags = NIIF_INFO) {
    setStatus(text);
    if (!iconAdded || hwnd == nullptr) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = flags;
    wcsncpy_s(nid.szInfoTitle, L"more_keyboard", _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
  }

  bool addIcon() {
    if (hwnd == nullptr || !trayOn) return false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayMsg;
    nid.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                              GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                              LR_DEFAULTCOLOR | LR_SHARED));
    if (nid.hIcon == nullptr) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(nid.szTip, L"more_keyboard", _TRUNCATE);
    if (Shell_NotifyIconW(NIM_ADD, &nid) == FALSE) {
      iconAdded = false;
      return false;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    iconAdded = true;
    return true;
  }

  void removeIcon() {
    if (!iconAdded || hwnd == nullptr) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    iconAdded = false;
  }

  void destroyPairFonts() {
    if (pairFont != nullptr) {
      DeleteObject(pairFont);
      pairFont = nullptr;
    }
    if (pairBigFont != nullptr) {
      DeleteObject(pairBigFont);
      pairBigFont = nullptr;
    }
  }

  void destroySettingsFont() {
    if (settingsFont != nullptr) {
      DeleteObject(settingsFont);
      settingsFont = nullptr;
    }
  }

  void closeSettingsWindow() {
    if (settingsHwnd != nullptr) {
      HWND w = settingsHwnd;
      settingsHwnd = nullptr;
      DestroyWindow(w);
    }
    destroySettingsFont();
  }

  void closePairWindow() {
    if (pairHwnd != nullptr) {
      HWND w = pairHwnd;
      pairHwnd = nullptr;
      DestroyWindow(w);
    }
    destroyPairFonts();
    pairAnswered = false;
  }

  void stopSync() {
    if (words) words->setListener(nullptr);
    {
      std::lock_guard<std::mutex> lock(wordsMu);
      if (node) {
        node->stop();
        node.reset();
      }
    }
    clipboard.reset();
    if (discovery) {
      discovery->stop();
      discovery.reset();
    }
    store.reset();
    crypto.reset();
    found.clear();
    freePending();  // nothing from this node may reach the next one
    closePairWindow();
    pairingId = 0;
    syncOn = false;
    refreshSettings();
  }

  void failStart(const wchar_t* reason) {
    stopSync();  // the setting stays, the next start tries again
    balloon(reason, NIIF_WARNING);
  }

  bool startSync() {
    stopSync();
    crypto = makeCrypto();
    if (!crypto) {
      failStart(L"无法启动同步：加密不可用");
      return false;
    }
    store = std::make_unique<DeviceStore>(storePath, *crypto);
    if (!store->ok()) {
      const bool damaged = fileExists(storePath);
      store.reset();
      crypto.reset();
      failStart(damaged ? L"设备文件已损坏，请手动删除 devices 后再打开同步"
                        : L"无法打开设备文件");
      return false;
    }
    SyncCallbacks cb;
    Impl* self = this;
    cb.text = [self](const std::string& text) {
      auto* msg = new (std::nothrow) TextMsg;
      if (msg == nullptr) return;
      try {
        msg->text = text;
      } catch (...) {
        delete msg;
        return;
      }
      if (!postOwned(self->hwnd, kMsgText, msg)) delete msg;
    };
    cb.code = [self](std::uint64_t pairing, const std::string& code, const mk::sync::Device& peer) {
      auto* msg = new (std::nothrow) CodeMsg;
      if (msg == nullptr) return;
      try {
        msg->pairing = pairing;
        msg->code = code;
        msg->peer = peer;
      } catch (...) {
        delete msg;
        return;
      }
      if (!postOwned(self->hwnd, kMsgCode, msg)) delete msg;
    };
    cb.pairingEnded = [self](std::uint64_t pairing, bool success) {
      auto* msg = new (std::nothrow) PairEndMsg;
      if (msg == nullptr) return;
      msg->pairing = pairing;
      msg->success = success;
      if (!postOwned(self->hwnd, kMsgPairEnd, msg)) delete msg;
    };
    cb.devicesChanged = [self]() { postOwned(self->hwnd, kMsgDevices, nullptr); };
    node = std::make_unique<SyncNode>(*crypto, *store, std::move(cb), words);
    syncWordsOn = readSyncWordsSetting();
    node->syncWords(syncWordsOn);
    if (words) {
      Impl* app = this;
      words->setListener([app] {
        std::lock_guard<std::mutex> lock(app->wordsMu);
        if (app->node) app->node->wordsChanged();
      });
    }
    if (!node->start("0.0.0.0", 0) || node->port() == 0) {
      failStart(L"无法启动同步：端口不可用");
      return false;
    }
    discovery = std::make_unique<Discovery>([self](const FoundDevice& device) {
      auto* msg = new (std::nothrow) FoundMsg;
      if (msg == nullptr) return;
      try {
        msg->device = device;
      } catch (...) {
        delete msg;
        return;
      }
      if (!postOwned(self->hwnd, kMsgFound, msg)) delete msg;
    });
    if (!discovery->start(store->self().device.id, store->self().device.name, node->port())) {
      failStart(L"无法启动同步：发现服务失败");
      return false;
    }
    clipboard = std::make_unique<Clipboard>([self](const ClipboardText& clip) {
      if (!self->node) return;
      self->node->localText(clip.text, clip.sensitive);
    });
    if (!clipboard->ok()) {
      failStart(L"无法启动同步：剪贴板不可用");
      return false;
    }
    syncOn = true;
    writeSyncSetting(true);
    lastRefresh = GetTickCount64();
    refreshSettings();
    return true;
  }

  void requestRefresh(bool force) {
    if (!syncOn || !discovery) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && lastRefresh != 0 && now - lastRefresh < kNetGapMs) {
      const DWORD wait = static_cast<DWORD>(kNetGapMs - (now - lastRefresh));
      SetTimer(hwnd, kTimerNet, wait == 0 ? 1 : wait, nullptr);
      return;
    }
    lastRefresh = now;
    KillTimer(hwnd, kTimerNet);
    discovery->refresh();
  }

  bool isPaired(const std::string& id) const { return store && store->isMember(id); }

  bool isConnected(const std::string& id) const {
    if (!node) return false;
    const auto ids = node->connected();
    for (const auto& item : ids) {
      if (item == id) return true;
    }
    return false;
  }

  void forgetOld() {
    const ULONGLONG now = GetTickCount64();
    for (auto it = found.begin(); it != found.end();) {
      if (now - it->second.at > kForgetMs) it = found.erase(it);
      else ++it;
    }
  }

  void showMenu() {
    if (hwnd == nullptr || busy) return;
    busy = true;
    struct Done {
      bool& flag;
      ~Done() { flag = false; }
    } done{busy};
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) return;
    AppendMenuW(menu, MF_STRING, kIdSettings, L"设置…");
    SetMenuDefaultItem(menu, kIdSettings, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (syncOn ? MF_CHECKED : MF_UNCHECKED), kIdSync, L"剪贴板同步");
    AppendMenuW(menu,
                MF_STRING | (syncWordsOn ? MF_CHECKED : MF_UNCHECKED) | (syncOn ? 0 : MF_GRAYED), kIdSyncWords,
                L"同步学到的词");

    HMENU pairMenu = CreatePopupMenu();
    menuFound.clear();
    forgetOld();
    if (syncOn) {
      for (const auto& item : found) {
        if (isPaired(item.first)) continue;
        if (store && item.first == store->self().device.id) continue;
        menuFound.push_back(item.second.device);
      }
    }
    if (pairMenu != nullptr) {
      for (std::size_t i = 0; i < menuFound.size(); ++i) {
        const std::wstring label = escapeMenu(displayName(menuFound[i].name, menuFound[i].id));
        AppendMenuW(pairMenu, MF_STRING, kIdPairBase + static_cast<UINT>(i), label.c_str());
      }
      if (!menuFound.empty()) AppendMenuW(pairMenu, MF_SEPARATOR, 0, nullptr);
      AppendMenuW(pairMenu, MF_STRING | (syncOn ? 0 : MF_GRAYED), kIdAllow, L"允许加入（2 分钟）");
      AppendMenuW(menu, MF_POPUP | (syncOn ? 0 : MF_GRAYED), reinterpret_cast<UINT_PTR>(pairMenu),
                  L"添加设备");
    }

    menuPaired.clear();
    if (syncOn && store) menuPaired = store->members();
    if (!menuPaired.empty()) {
      AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"设备组");
    }
    for (std::size_t i = 0; i < menuPaired.size(); ++i) {
      HMENU sub = CreatePopupMenu();
      if (sub == nullptr) continue;
      AppendMenuW(sub, MF_STRING, kIdUnpairBase + static_cast<UINT>(i), L"移出设备组");
      std::wstring label = escapeMenu(displayName(menuPaired[i].name, menuPaired[i].id));
      label += isConnected(menuPaired[i].id) ? L"（已连接）" : L"（未连接）";
      AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), label.c_str());
    }
    if (!menuPaired.empty()) {
      AppendMenuW(menu, MF_STRING, kIdLeave, L"离开设备组");
    }

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    const UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0,
                                    hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd != 0) handleCommand(cmd);
  }

  void confirmUnpair(const mk::sync::Device& device) {
    if (!syncOn || !node) return;
    std::wstring name = displayName(device.name, device.id);
    std::wstring text = L"要把“";
    text += name;
    text += L"”移出设备组吗？组里的所有设备都会停止与它同步。";
    const int answer = MessageBoxW(dialogOwner(), text.c_str(), L"more_keyboard",
                                   MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (answer == IDYES && node) node->remove(device.id);
  }

  void confirmLeave() {
    if (!syncOn || !node) return;
    const int answer =
        MessageBoxW(dialogOwner(), L"要让这台设备离开设备组吗？其他设备之间继续同步。", L"more_keyboard",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (answer == IDYES && node) node->leave();
  }

  void setSync(bool on) {
    if (on) {
      startSync();
    } else if (syncOn) {
      stopSync();
      writeSyncSetting(false);
    }
  }

  void setSyncWords(bool on) {
    if (!syncOn || !node) return;
    syncWordsOn = on;
    writeSyncWordsSetting(syncWordsOn);
    node->syncWords(syncWordsOn);
  }

  void allowJoin() {
    if (!syncOn || !node) return;
    node->allowPairing(true);
    balloon(L"2 分钟内，其他设备可以加入");
  }

  void pairFound(const FoundDevice& device) {
    if (!syncOn || !node) return;
    if (node->pair(device.address, device.port) == 0) balloon(L"已有添加正在进行", NIIF_WARNING);
  }

  void collectFound(std::vector<FoundDevice>& out) {
    out.clear();
    forgetOld();
    if (!syncOn) return;
    for (const auto& item : found) {
      if (isPaired(item.first)) continue;
      if (store && item.first == store->self().device.id) continue;
      out.push_back(item.second.device);
    }
  }

  void handleCommand(UINT cmd) {
    if (cmd == kIdSettings) {
      showSettings();
      return;
    }
    if (cmd == kIdSync) {
      setSync(!syncOn);
      refreshSettings();
      return;
    }
    if (cmd == kIdSyncWords) {
      setSyncWords(!syncWordsOn);
      refreshSettings();
      return;
    }
    if (cmd == kIdAllow) {
      allowJoin();
      refreshSettings();
      return;
    }
    if (cmd == kIdLeave) {
      confirmLeave();
      refreshSettings();
      return;
    }
    if (cmd >= kIdPairBase && cmd < kIdPairBase + 100) {
      const std::size_t index = cmd - kIdPairBase;
      if (index < menuFound.size()) pairFound(menuFound[index]);
      refreshSettings();
      return;
    }
    if (cmd >= kIdUnpairBase && cmd < kIdUnpairBase + 100) {
      const std::size_t index = cmd - kIdUnpairBase;
      if (index < menuPaired.size()) confirmUnpair(menuPaired[index]);
      refreshSettings();
    }
  }

  void applySettingsFont(HWND child) {
    if (child != nullptr && settingsFont != nullptr) {
      SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(settingsFont), TRUE);
    }
  }

  HWND makeChild(const wchar_t* cls, const wchar_t* text, DWORD style, UINT id) {
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, settingsHwnd,
                                 reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    applySettingsFont(child);
    return child;
  }

  void layoutSettings(const RECT* place) {
    if (settingsHwnd == nullptr) return;
    settingsDpi = dpiOf(settingsHwnd);
    destroySettingsFont();
    settingsFont = CreateFontW(-MulDiv(9, static_cast<int>(settingsDpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    const int w = scale(420, settingsDpi);
    const int h = scale(628, settingsDpi);
    RECT rc{0, 0, w, h};
    AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(GetWindowLongPtrW(settingsHwnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(settingsHwnd, GWL_EXSTYLE)), settingsDpi);
    const int ww = rc.right - rc.left;
    const int hh = rc.bottom - rc.top;
    int x = 0;
    int y = 0;
    if (place != nullptr) {
      x = place->left;
      y = place->top;
    } else {
      POINT cursor{};
      GetCursorPos(&cursor);
      HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
      MONITORINFO info{};
      info.cbSize = sizeof(info);
      RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
      if (GetMonitorInfoW(monitor, &info)) work = info.rcWork;
      x = work.left + ((work.right - work.left) - ww) / 2;
      y = work.top + ((work.bottom - work.top) - hh) / 2;
    }
    SetWindowPos(settingsHwnd, HWND_TOP, x, y, ww, hh, SWP_NOACTIVATE);

    const int pad = scale(16, settingsDpi);
    const int inner = w - pad * 2;
    auto move = [&](UINT id, int cx, int cy, int cw, int ch) {
      HWND child = GetDlgItem(settingsHwnd, static_cast<int>(id));
      if (child != nullptr) {
        MoveWindow(child, cx, cy, cw, ch, TRUE);
        applySettingsFont(child);
      }
    };
    move(kSetSync, pad, scale(12, settingsDpi), inner, scale(22, settingsDpi));
    move(kSetSyncHint, pad, scale(36, settingsDpi), inner, scale(32, settingsDpi));
    move(kSetWords, pad, scale(72, settingsDpi), scale(200, settingsDpi), scale(22, settingsDpi));
    move(kSetSelf, pad + scale(200, settingsDpi), scale(72, settingsDpi), inner - scale(200, settingsDpi),
         scale(22, settingsDpi));
    move(kSetTray, pad, scale(100, settingsDpi), inner, scale(22, settingsDpi));
    move(kSetEnglishPunct, pad, scale(128, settingsDpi), inner, scale(22, settingsDpi));
    move(kSetLangLabel, pad, scale(156, settingsDpi), scale(80, settingsDpi), scale(22, settingsDpi));
    move(kSetLangZh, pad + scale(84, settingsDpi), scale(156, settingsDpi), scale(64, settingsDpi),
         scale(22, settingsDpi));
    move(kSetLangDe, pad + scale(152, settingsDpi), scale(156, settingsDpi), scale(64, settingsDpi),
         scale(22, settingsDpi));
    move(kSetLangEn, pad + scale(220, settingsDpi), scale(156, settingsDpi), scale(64, settingsDpi),
         scale(22, settingsDpi));
    move(kSetGroupBox, scale(12, settingsDpi), scale(186, settingsDpi), w - scale(24, settingsDpi),
         scale(168, settingsDpi));
    move(kSetMembers, pad + scale(8, settingsDpi), scale(208, settingsDpi), inner - scale(16, settingsDpi),
         scale(96, settingsDpi));
    move(kSetRemove, pad + scale(8, settingsDpi), scale(312, settingsDpi), scale(120, settingsDpi),
         scale(28, settingsDpi));
    move(kSetLeave, pad + scale(136, settingsDpi), scale(312, settingsDpi), scale(120, settingsDpi),
         scale(28, settingsDpi));
    move(kSetAddBox, scale(12, settingsDpi), scale(362, settingsDpi), w - scale(24, settingsDpi),
         scale(176, settingsDpi));
    move(kSetFound, pad + scale(8, settingsDpi), scale(384, settingsDpi), inner - scale(16, settingsDpi),
         scale(72, settingsDpi));
    move(kSetPair, pad + scale(8, settingsDpi), scale(464, settingsDpi), scale(80, settingsDpi),
         scale(28, settingsDpi));
    move(kSetAllow, pad + scale(96, settingsDpi), scale(464, settingsDpi), scale(160, settingsDpi),
         scale(28, settingsDpi));
    move(kSetHint, pad + scale(8, settingsDpi), scale(498, settingsDpi), inner - scale(16, settingsDpi),
         scale(32, settingsDpi));
    move(kSetStatus, pad, scale(548, settingsDpi), inner - scale(96, settingsDpi), scale(36, settingsDpi));
    move(IDCANCEL, w - pad - scale(80, settingsDpi), scale(552, settingsDpi), scale(80, settingsDpi),
         scale(28, settingsDpi));
    move(kSetAbout, pad, scale(592, settingsDpi), inner, scale(20, settingsDpi));
  }

  void updateSettingsButtons() {
    if (settingsHwnd == nullptr) return;
    const int foundSel = listSel(settingsHwnd, kSetFound);
    const int memberSel = listSel(settingsHwnd, kSetMembers);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetPair)),
                 (syncOn && foundSel >= 0 && static_cast<std::size_t>(foundSel) < settingsFound.size()) ? TRUE
                                                                                                       : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetRemove)),
                 (syncOn && memberSel >= 0 && static_cast<std::size_t>(memberSel) < settingsPaired.size()) ? TRUE
                                                                                                          : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetLeave)),
                 (syncOn && !settingsPaired.empty()) ? TRUE : FALSE);
  }

  void refreshSettings() {
    if (settingsHwnd == nullptr) return;
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetSync), syncOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetWords), syncWordsOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetTray), trayOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetEnglishPunct),
                   englishPunctOn.load() ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangZh), languagesOn.chinese ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangDe), languagesOn.german ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangEn), languagesOn.english ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetWords)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetAllow)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetFound)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetMembers)), syncOn ? TRUE : FALSE);

    collectFound(settingsFound);
    settingsPaired.clear();
    if (syncOn && store) settingsPaired = store->members();

    HWND foundList = GetDlgItem(settingsHwnd, static_cast<int>(kSetFound));
    HWND memberList = GetDlgItem(settingsHwnd, static_cast<int>(kSetMembers));
    if (foundList != nullptr) SendMessageW(foundList, LB_RESETCONTENT, 0, 0);
    if (memberList != nullptr) SendMessageW(memberList, LB_RESETCONTENT, 0, 0);

    int foundSel = -1;
    int memberSel = -1;
    if (syncOn) {
      for (std::size_t i = 0; i < settingsFound.size(); ++i) {
        const std::wstring label = displayName(settingsFound[i].name, settingsFound[i].id);
        if (foundList != nullptr) {
          SendMessageW(foundList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!settingsFoundSel.empty() && settingsFound[i].id == settingsFoundSel) foundSel = static_cast<int>(i);
      }
      for (std::size_t i = 0; i < settingsPaired.size(); ++i) {
        std::wstring label = displayName(settingsPaired[i].name, settingsPaired[i].id);
        label += isConnected(settingsPaired[i].id) ? L"（已连接）" : L"（未连接）";
        if (memberList != nullptr) {
          SendMessageW(memberList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!settingsMemberSel.empty() && settingsPaired[i].id == settingsMemberSel) memberSel = static_cast<int>(i);
      }
    } else {
      settingsFoundSel.clear();
      settingsMemberSel.clear();
    }
    if (foundList != nullptr) SendMessageW(foundList, LB_SETCURSEL, static_cast<WPARAM>(foundSel), 0);
    if (memberList != nullptr) SendMessageW(memberList, LB_SETCURSEL, static_cast<WPARAM>(memberSel), 0);
    if (foundSel < 0) settingsFoundSel.clear();
    if (memberSel < 0) settingsMemberSel.clear();

    SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetHint),
                    syncOn ? L"两台设备都打开同步。在另一台设备上选“允许加入”，再在这里选中它并点“添加”；或者反过来。"
                           : L"打开剪贴板同步后，才能添加设备。");
    if (syncOn && store) {
      std::wstring self = L"本机：";
      self += displayName(store->self().device.name, store->self().device.id);
      SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetSelf), self.c_str());
    } else {
      SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetSelf), L"");
    }
    updateSettingsButtons();
  }

  void showSettings() {
    if (!settingsClassRegistered) return;
    if (settingsHwnd != nullptr) {
      if (IsIconic(settingsHwnd)) ShowWindow(settingsHwnd, SW_RESTORE);
      SetWindowPos(settingsHwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
      layoutSettings(nullptr);
      SetForegroundWindow(settingsHwnd);
      SetTimer(settingsHwnd, kTimerSettings, kSettingsRefreshMs, nullptr);
      refreshSettings();
      return;
    }
    settingsHwnd = CreateWindowExW(WS_EX_APPWINDOW, kSettingsClass, L"more_keyboard 设置",
                                   WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT,
                                   CW_USEDEFAULT, 420, 628, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (settingsHwnd == nullptr) return;
    HICON icon = appIcon();
    if (icon != nullptr) {
      SendMessageW(settingsHwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
      SendMessageW(settingsHwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    }
    makeChild(L"BUTTON", L"", BS_GROUPBOX, kSetGroupBox);
    makeChild(L"BUTTON", L"", BS_GROUPBOX, kSetAddBox);
    SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetGroupBox), L"设备组");
    SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetAddBox), L"添加设备");
    makeChild(L"BUTTON", L"剪贴板同步", WS_TABSTOP | BS_AUTOCHECKBOX, kSetSync);
    makeChild(L"STATIC", L"同一 Wi-Fi 下，设备组里的设备互相同步复制的文字。", SS_LEFT | SS_NOPREFIX, kSetSyncHint);
    makeChild(L"BUTTON", L"同步学到的词", WS_TABSTOP | BS_AUTOCHECKBOX, kSetWords);
    makeChild(L"STATIC", L"", SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS, kSetSelf);
    makeChild(L"BUTTON", L"在任务栏右下角显示图标", WS_TABSTOP | BS_AUTOCHECKBOX, kSetTray);
    makeChild(L"BUTTON", L"只用英语标点（不转成中文标点）", WS_TABSTOP | BS_AUTOCHECKBOX, kSetEnglishPunct);
    makeChild(L"STATIC", L"候选语言：", SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, kSetLangLabel);
    makeChild(L"BUTTON", L"中文", WS_TABSTOP | BS_AUTOCHECKBOX, kSetLangZh);
    makeChild(L"BUTTON", L"德语", WS_TABSTOP | BS_AUTOCHECKBOX, kSetLangDe);
    makeChild(L"BUTTON", L"英语", WS_TABSTOP | BS_AUTOCHECKBOX, kSetLangEn);
    makeChild(L"LISTBOX", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, kSetMembers);
    makeChild(L"BUTTON", L"移出设备组", WS_TABSTOP | BS_PUSHBUTTON, kSetRemove);
    makeChild(L"BUTTON", L"离开设备组", WS_TABSTOP | BS_PUSHBUTTON, kSetLeave);
    makeChild(L"LISTBOX", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, kSetFound);
    makeChild(L"BUTTON", L"添加", WS_TABSTOP | BS_PUSHBUTTON, kSetPair);
    makeChild(L"BUTTON", L"允许加入（2 分钟）", WS_TABSTOP | BS_PUSHBUTTON, kSetAllow);
    makeChild(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, kSetHint);
    makeChild(L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, kSetStatus);
    makeChild(L"BUTTON", L"关闭", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
    const std::wstring about = aboutText();
    makeChild(L"STATIC", about.c_str(), SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, kSetAbout);
    layoutSettings(nullptr);
    SetWindowPos(settingsHwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    SetForegroundWindow(settingsHwnd);
    SetTimer(settingsHwnd, kTimerSettings, kSettingsRefreshMs, nullptr);
    refreshSettings();
  }

  void hideSettings() {
    if (settingsHwnd == nullptr) return;
    KillTimer(settingsHwnd, kTimerSettings);
    ShowWindow(settingsHwnd, SW_HIDE);
  }

  void onSettingsCommand(UINT id, UINT code) {
    if (id == kSetSync && code == BN_CLICKED) {
      const bool want = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetSync), BM_GETCHECK, 0, 0) == BST_CHECKED;
      setSync(want);
      refreshSettings();
      return;
    }
    if (id == kSetTray && code == BN_CLICKED) {
      setTray(SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetTray), BM_GETCHECK, 0, 0) == BST_CHECKED);
      refreshSettings();
      return;
    }
    if (id == kSetEnglishPunct && code == BN_CLICKED) {
      setEnglishPunct(SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetEnglishPunct), BM_GETCHECK, 0, 0) ==
                      BST_CHECKED);
      refreshSettings();
      return;
    }
    if ((id == kSetLangZh || id == kSetLangDe || id == kSetLangEn) && code == BN_CLICKED) {
      mk::Languages next;
      next.chinese = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetLangZh), BM_GETCHECK, 0, 0) == BST_CHECKED;
      next.german = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetLangDe), BM_GETCHECK, 0, 0) == BST_CHECKED;
      next.english = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetLangEn), BM_GETCHECK, 0, 0) == BST_CHECKED;
      if (!next.chinese && !next.german && !next.english) {
        CheckDlgButton(settingsHwnd, static_cast<int>(id), BST_CHECKED);
        setStatus(L"至少选择一种语言。");
        return;
      }
      setLanguages(next);
      refreshSettings();
      return;
    }
    if (id == kSetWords && code == BN_CLICKED) {
      const bool want = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetWords), BM_GETCHECK, 0, 0) == BST_CHECKED;
      setSyncWords(want);
      refreshSettings();
      return;
    }
    if (id == kSetFound && code == LBN_SELCHANGE) {
      const int sel = listSel(settingsHwnd, kSetFound);
      settingsFoundSel = (sel >= 0 && static_cast<std::size_t>(sel) < settingsFound.size())
                             ? settingsFound[static_cast<std::size_t>(sel)].id
                             : std::string();
      updateSettingsButtons();
      return;
    }
    if (id == kSetMembers && code == LBN_SELCHANGE) {
      const int sel = listSel(settingsHwnd, kSetMembers);
      settingsMemberSel = (sel >= 0 && static_cast<std::size_t>(sel) < settingsPaired.size())
                              ? settingsPaired[static_cast<std::size_t>(sel)].id
                              : std::string();
      updateSettingsButtons();
      return;
    }
    if (id == kSetPair && code == BN_CLICKED) {
      const int sel = listSel(settingsHwnd, kSetFound);
      if (sel >= 0 && static_cast<std::size_t>(sel) < settingsFound.size()) {
        pairFound(settingsFound[static_cast<std::size_t>(sel)]);
      }
      refreshSettings();
      return;
    }
    if (id == kSetAllow && code == BN_CLICKED) {
      allowJoin();
      refreshSettings();
      return;
    }
    if (id == kSetRemove && code == BN_CLICKED) {
      const int sel = listSel(settingsHwnd, kSetMembers);
      if (sel >= 0 && static_cast<std::size_t>(sel) < settingsPaired.size()) {
        confirmUnpair(settingsPaired[static_cast<std::size_t>(sel)]);
      }
      refreshSettings();
      return;
    }
    if (id == kSetLeave && code == BN_CLICKED) {
      confirmLeave();
      refreshSettings();
      return;
    }
    if (id == IDCANCEL) hideSettings();
  }

  void layoutPair(const RECT* place) {  // null: middle of the main screen
    if (pairHwnd == nullptr) return;
    pairDpi = dpiOf(pairHwnd);
    destroyPairFonts();
    pairFont = CreateFontW(-scale(16, pairDpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    pairBigFont = CreateFontW(-scale(36, pairDpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    const int w = scale(320, pairDpi);
    const int h = scale(244, pairDpi);
    RECT rc{0, 0, w, h};
    AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(GetWindowLongPtrW(pairHwnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(pairHwnd, GWL_EXSTYLE)), pairDpi);
    const int ww = rc.right - rc.left;
    const int hh = rc.bottom - rc.top;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = work.left + ((work.right - work.left) - ww) / 2;
    const int y = work.top + ((work.bottom - work.top) - hh) / 2;
    SetWindowPos(pairHwnd, HWND_TOPMOST, place ? place->left : x, place ? place->top : y, ww, hh,
                 SWP_NOACTIVATE);

    HWND peer = GetDlgItem(pairHwnd, 601);
    HWND code = GetDlgItem(pairHwnd, 602);
    HWND ask = GetDlgItem(pairHwnd, 603);
    HWND note = GetDlgItem(pairHwnd, 604);
    HWND same = GetDlgItem(pairHwnd, kPairSame);
    HWND diff = GetDlgItem(pairHwnd, kPairDiff);
    const int pad = scale(16, pairDpi);
    const int inner = w - pad * 2;
    if (peer) {
      MoveWindow(peer, pad, scale(12, pairDpi), inner, scale(24, pairDpi), TRUE);
      if (pairFont) SendMessageW(peer, WM_SETFONT, reinterpret_cast<WPARAM>(pairFont), TRUE);
    }
    if (code) {
      MoveWindow(code, pad, scale(44, pairDpi), inner, scale(52, pairDpi), TRUE);
      if (pairBigFont) SendMessageW(code, WM_SETFONT, reinterpret_cast<WPARAM>(pairBigFont), TRUE);
    }
    if (ask) {
      MoveWindow(ask, pad, scale(104, pairDpi), inner, scale(24, pairDpi), TRUE);
      if (pairFont) SendMessageW(ask, WM_SETFONT, reinterpret_cast<WPARAM>(pairFont), TRUE);
    }
    if (note) {
      MoveWindow(note, pad, scale(130, pairDpi), inner, scale(46, pairDpi), TRUE);
      if (pairFont) SendMessageW(note, WM_SETFONT, reinterpret_cast<WPARAM>(pairFont), TRUE);
    }
    const int bw = scale(100, pairDpi);
    const int bh = scale(32, pairDpi);
    const int by = scale(192, pairDpi);
    if (same) {
      MoveWindow(same, pad, by, bw, bh, TRUE);
      if (pairFont) SendMessageW(same, WM_SETFONT, reinterpret_cast<WPARAM>(pairFont), TRUE);
    }
    if (diff) {
      MoveWindow(diff, w - pad - bw, by, bw, bh, TRUE);
      if (pairFont) SendMessageW(diff, WM_SETFONT, reinterpret_cast<WPARAM>(pairFont), TRUE);
    }
  }

  void showPairing(std::uint64_t pairing, const std::string& code, const mk::sync::Device& peer) {
    closePairWindow();
    pairingId = pairing;
    pairAnswered = false;
    pairPeer = displayName(peer.name, peer.id);
    pairCode.clear();
    if (code.size() == 6) {
      pairCode.push_back(static_cast<wchar_t>(code[0]));
      pairCode.push_back(static_cast<wchar_t>(code[1]));
      pairCode.push_back(static_cast<wchar_t>(code[2]));
      pairCode.push_back(L' ');
      pairCode.push_back(static_cast<wchar_t>(code[3]));
      pairCode.push_back(static_cast<wchar_t>(code[4]));
      pairCode.push_back(static_cast<wchar_t>(code[5]));
    } else {
      utf8ToWide(code, pairCode);
    }
    if (!pairClassRegistered) return;
    pairHwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, kPairClass, L"添加设备",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 320, 260,
                               hwnd, nullptr, GetModuleHandleW(nullptr), this);
    if (pairHwnd == nullptr) return;
    std::wstring peerText = L"设备：";
    peerText += pairPeer;
    CreateWindowExW(0, L"STATIC", peerText.c_str(), WS_CHILD | WS_VISIBLE | SS_CENTER | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 0,
                    0, 0, pairHwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(601)), GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"STATIC", pairCode.c_str(), WS_CHILD | WS_VISIBLE | SS_CENTER, 0, 0, 0, 0, pairHwnd,
                    reinterpret_cast<HMENU>(static_cast<UINT_PTR>(602)), GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"STATIC", L"两台设备显示的数字相同吗？", WS_CHILD | WS_VISIBLE | SS_CENTER, 0, 0, 0,
                    0, pairHwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(603)),
                    GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"STATIC", L"确认后，双方的设备都会互相同步。", WS_CHILD | WS_VISIBLE | SS_CENTER, 0, 0,
                    0, 0, pairHwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(604)),
                    GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"BUTTON", L"相同", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0,
                    pairHwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPairSame)),
                    GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"BUTTON", L"不同", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0,
                    0, pairHwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPairDiff)),
                    GetModuleHandleW(nullptr), nullptr);
    layoutPair(nullptr);
    // Not ShowWindow: its first call obeys how the process was started, maybe hidden.
    SetWindowPos(pairHwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    SetForegroundWindow(pairHwnd);
    HWND diff = GetDlgItem(pairHwnd, kPairDiff);
    if (diff) SetFocus(diff);
  }

  void answerPair(bool same) {
    if (pairAnswered || pairingId == 0 || !node) return;
    pairAnswered = true;
    node->answer(pairingId, same);
    if (pairHwnd == nullptr) return;
    EnableWindow(GetDlgItem(pairHwnd, kPairSame), FALSE);
    EnableWindow(GetDlgItem(pairHwnd, kPairDiff), FALSE);
    if (same) SetDlgItemTextW(pairHwnd, 603, L"请在另一台设备上也确认");
  }

  void onPairEnded(std::uint64_t pairing, bool success) {
    if (pairingId != 0 && pairing != pairingId) return;
    closePairWindow();
    pairingId = 0;
    balloon(success ? L"设备已加入" : L"添加失败。另一台设备需要先选择“允许加入”，并确认数字相同",
            success ? NIIF_INFO : NIIF_WARNING);
    refreshSettings();
  }

  void freePending() {
    if (hwnd == nullptr) return;
    MSG msg;
    while (PeekMessageW(&msg, hwnd, kMsgFound, kMsgNet, PM_REMOVE)) {
      if (msg.message == kMsgFound) delete reinterpret_cast<FoundMsg*>(msg.lParam);
      else if (msg.message == kMsgText) delete reinterpret_cast<TextMsg*>(msg.lParam);
      else if (msg.message == kMsgCode) delete reinterpret_cast<CodeMsg*>(msg.lParam);
      else if (msg.message == kMsgPairEnd) delete reinterpret_cast<PairEndMsg*>(msg.lParam);
    }
  }

  static LRESULT CALLBACK pairProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Impl* impl = nullptr;
    try {
      if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        impl = static_cast<Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
      } else {
        impl = from(hwnd);
      }
      if (impl == nullptr) return DefWindowProcW(hwnd, msg, wParam, lParam);
      switch (msg) {
        case WM_COMMAND: {
          const UINT id = LOWORD(wParam);
          if (id == kPairSame) {
            impl->answerPair(true);
            return 0;
          }
          if (id == kPairDiff || id == IDCANCEL) {
            impl->answerPair(false);
            return 0;
          }
          break;
        }
        case WM_CTLCOLORSTATIC:
          SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
          return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case DM_GETDEFID:  // Enter presses the button that has the focus
          return MAKELONG(GetFocus() == GetDlgItem(hwnd, kPairSame) ? kPairSame : kPairDiff, DC_HASDEFID);
        case WM_CLOSE:
          impl->answerPair(false);
          ShowWindow(hwnd, SW_HIDE);
          return 0;
        case WM_DPICHANGED: {
          impl->layoutPair(reinterpret_cast<const RECT*>(lParam));
          return 0;
        }
        case WM_NCDESTROY:
          if (impl->pairHwnd == hwnd) impl->pairHwnd = nullptr;
          SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
          break;
        default:
          break;
      }
    } catch (...) {
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  static LRESULT CALLBACK settingsProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Impl* impl = nullptr;
    try {
      if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        impl = static_cast<Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
      } else {
        impl = from(hwnd);
      }
      if (impl == nullptr) return DefWindowProcW(hwnd, msg, wParam, lParam);
      switch (msg) {
        case WM_COMMAND:
          impl->onSettingsCommand(LOWORD(wParam), HIWORD(wParam));
          return 0;
        case WM_CTLCOLORSTATIC: {
          const HWND child = reinterpret_cast<HWND>(lParam);
          SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
          if (child == GetDlgItem(hwnd, static_cast<int>(kSetSyncHint)) ||
              child == GetDlgItem(hwnd, static_cast<int>(kSetHint)) ||
              child == GetDlgItem(hwnd, static_cast<int>(kSetSelf)) ||
              child == GetDlgItem(hwnd, static_cast<int>(kSetAbout))) {
            SetTextColor(reinterpret_cast<HDC>(wParam), RGB(0x80, 0x80, 0x80));
          }
          return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_TIMER:
          if (wParam == kTimerSettings) impl->refreshSettings();
          return 0;
        case WM_CLOSE:
          impl->hideSettings();
          return 0;
        case WM_DPICHANGED:
          impl->layoutSettings(reinterpret_cast<const RECT*>(lParam));
          return 0;
        case WM_NCDESTROY:
          if (impl->settingsHwnd == hwnd) impl->settingsHwnd = nullptr;
          impl->destroySettingsFont();
          SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
          break;
        default:
          break;
      }
    } catch (...) {
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Impl* impl = nullptr;
    try {
      if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        impl = static_cast<Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
      } else {
        impl = from(hwnd);
      }
      if (impl == nullptr) return DefWindowProcW(hwnd, msg, wParam, lParam);
      if (impl->taskbarCreated != 0 && msg == impl->taskbarCreated) {
        impl->iconAdded = false;
        impl->addIcon();
        return 0;
      }
      switch (msg) {
        case kTrayMsg: {
          const UINT event = LOWORD(lParam);
          // Version 4 sends these after the plain mouse messages.
          if (event == WM_LBUTTONDBLCLK) {
            impl->showSettings();
          } else if (event == WM_CONTEXTMENU || event == NIN_SELECT || event == NIN_KEYSELECT) {
            impl->showMenu();
          }
          return 0;
        }
        case kMsgFound: {
          std::unique_ptr<FoundMsg> owned(reinterpret_cast<FoundMsg*>(lParam));
          if (!owned || !impl->syncOn || !impl->node) return 0;
          if (impl->store && owned->device.id == impl->store->self().device.id) return 0;
          impl->forgetOld();
          if (impl->found.size() < kMaxFound || impl->found.count(owned->device.id) != 0) {
            impl->found[owned->device.id] = *owned;
          }
          impl->node->deviceFound(owned->device.id, owned->device.address, owned->device.port);
          impl->refreshSettings();
          return 0;
        }
        case kMsgText: {
          std::unique_ptr<TextMsg> owned(reinterpret_cast<TextMsg*>(lParam));
          if (owned && impl->clipboard) impl->clipboard->write(owned->text);
          return 0;
        }
        case kMsgCode: {
          std::unique_ptr<CodeMsg> owned(reinterpret_cast<CodeMsg*>(lParam));
          if (owned && impl->syncOn) impl->showPairing(owned->pairing, owned->code, owned->peer);
          return 0;
        }
        case kMsgPairEnd: {
          std::unique_ptr<PairEndMsg> owned(reinterpret_cast<PairEndMsg*>(lParam));
          if (owned) impl->onPairEnded(owned->pairing, owned->success);
          return 0;
        }
        case kMsgDevices:
          impl->refreshSettings();
          return 0;
        case kMsgNet:
          impl->requestRefresh(false);
          return 0;
        case WM_TIMER:
          if (wParam == kTimerRefresh) impl->requestRefresh(false);
          else if (wParam == kTimerNet) impl->requestRefresh(false);
          return 0;
        case WM_POWERBROADCAST:
          if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND ||
              wParam == PBT_APMRESUMECRITICAL) {
            impl->requestRefresh(false);
          }
          return TRUE;
        case WM_NCDESTROY:
          SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
          break;
        default:
          break;
      }
    } catch (...) {  // the message has been freed by its owner
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  static void CALLBACK ipChanged(PVOID context, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) {
    auto* impl = static_cast<Impl*>(context);
    try {
      if (impl != nullptr) postOwned(impl->hwnd, kMsgNet, nullptr);
    } catch (...) {
    }
  }
};

SyncApp::SyncApp(std::wstring folder, WordStore* words, std::function<void(const mk::Languages&)> onLanguages) {
  try {
    impl_ = std::make_unique<Impl>();
    impl_->folder = std::move(folder);
    impl_->settingsPath = joinPath(impl_->folder, L"settings.ini");
    impl_->storePath = joinPath(impl_->folder, L"devices");
    impl_->words = words;
    impl_->onLanguages = std::move(onLanguages);
    impl_->syncWordsOn = impl_->readSyncWordsSetting();
    impl_->englishPunctOn.store(impl_->readEnglishPunctSetting());
    impl_->languagesOn = impl_->readLanguagesSetting();
    if (impl_->onLanguages) impl_->onLanguages(impl_->languagesOn);
    impl_->taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWndClass;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      impl_->classRegistered = true;
    }
    WNDCLASSEXW pc{};
    pc.cbSize = sizeof(pc);
    pc.lpfnWndProc = Impl::pairProc;
    pc.hInstance = GetModuleHandleW(nullptr);
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    pc.lpszClassName = kPairClass;
    if (RegisterClassExW(&pc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      impl_->pairClassRegistered = true;
    }
    WNDCLASSEXW sc{};
    sc.cbSize = sizeof(sc);
    sc.lpfnWndProc = Impl::settingsProc;
    sc.hInstance = GetModuleHandleW(nullptr);
    sc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    sc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    sc.lpszClassName = kSettingsClass;
    sc.hIcon = appIcon();
    sc.hIconSm = appIcon();
    if (RegisterClassExW(&sc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      impl_->settingsClassRegistered = true;
    }
    if (!impl_->classRegistered) return;

    impl_->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWndClass, L"more_keyboard", WS_POPUP, 0, 0, 0, 0,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), impl_.get());
    if (impl_->hwnd == nullptr) return;
    impl_->trayOn = impl_->readTraySetting();
    impl_->addIcon();
    SetTimer(impl_->hwnd, kTimerRefresh, kRefreshMs, nullptr);
    NotifyIpInterfaceChange(AF_INET, Impl::ipChanged, impl_.get(), FALSE, &impl_->ipNotify);

    if (impl_->readSyncSetting()) impl_->startSync();
  } catch (...) {
    if (impl_) {
      try {
        impl_->stopSync();
      } catch (...) {
      }
    }
  }
}

void SyncApp::showSettings() {
  try {
    if (impl_) impl_->showSettings();
  } catch (...) {
  }
}

bool SyncApp::dialogMessage(MSG& msg) {
  if (!impl_) return false;
  if (impl_->pairHwnd != nullptr && IsDialogMessageW(impl_->pairHwnd, &msg) != FALSE) return true;
  if (impl_->settingsHwnd != nullptr && IsDialogMessageW(impl_->settingsHwnd, &msg) != FALSE) return true;
  return false;
}

bool SyncApp::englishPunct() const {
  if (!impl_) return false;
  return impl_->englishPunctOn.load();
}

mk::Languages SyncApp::languages() const {
  if (!impl_) return {};
  return impl_->languagesOn;
}

SyncApp::~SyncApp() {
  try {
    if (!impl_) return;
    if (impl_->words) impl_->words->setListener(nullptr);
    {
      std::lock_guard<std::mutex> lock(impl_->wordsMu);
      if (impl_->node) {
        impl_->node->stop();
        impl_->node.reset();
      }
    }
    impl_->clipboard.reset();
    if (impl_->discovery) {
      impl_->discovery->stop();
      impl_->discovery.reset();
    }
    impl_->store.reset();
    impl_->crypto.reset();
    impl_->removeIcon();
    impl_->freePending();
    impl_->closePairWindow();
    impl_->closeSettingsWindow();
    if (impl_->ipNotify != nullptr) {
      CancelMibChangeNotify2(impl_->ipNotify);
      impl_->ipNotify = nullptr;
    }
    if (impl_->hwnd != nullptr) {
      KillTimer(impl_->hwnd, kTimerRefresh);
      KillTimer(impl_->hwnd, kTimerNet);
      DestroyWindow(impl_->hwnd);
      impl_->hwnd = nullptr;
    }
  } catch (...) {
  }
}

}  // namespace mk::win
