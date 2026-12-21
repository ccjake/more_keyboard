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
constexpr UINT kIdSync = 100;
constexpr UINT kIdAllow = 101;
constexpr UINT kIdLeave = 102;
constexpr UINT kIdSyncWords = 103;
constexpr UINT kIdPairBase = 200;
constexpr UINT kIdUnpairBase = 400;
constexpr UINT kPairSame = 501;
constexpr UINT kPairDiff = 502;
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

}  // namespace

struct SyncApp::Impl {
  std::wstring folder;
  std::wstring settingsPath;
  std::wstring storePath;
  WordStore* words = nullptr;
  std::mutex wordsMu;
  HWND hwnd = nullptr;
  HWND pairHwnd = nullptr;
  UINT taskbarCreated = 0;
  bool iconAdded = false;
  bool syncOn = false;
  bool syncWordsOn = true;
  bool classRegistered = false;
  bool pairClassRegistered = false;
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

  std::uint64_t pairingId = 0;
  std::wstring pairPeer;
  std::wstring pairCode;
  HFONT pairFont = nullptr;
  HFONT pairBigFont = nullptr;
  UINT pairDpi = 96;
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

  bool readSyncWordsSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"sync_words", 1, settingsPath.c_str()) != 0;
  }

  void writeSyncWordsSetting(bool on) const {
    WritePrivateProfileStringW(L"more_keyboard", L"sync_words", on ? L"1" : L"0", settingsPath.c_str());
  }

  void balloon(const wchar_t* text, DWORD flags = NIIF_INFO) {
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
    if (hwnd == nullptr) return false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayMsg;
    nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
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

  void confirmUnpair(std::size_t index) {
    if (!syncOn || !node || index >= menuPaired.size()) return;
    const mk::sync::Device device = menuPaired[index];
    std::wstring name = displayName(device.name, device.id);
    std::wstring text = L"要把“";
    text += name;
    text += L"”移出设备组吗？组里的所有设备都会停止与它同步。";
    const int answer = MessageBoxW(hwnd, text.c_str(), L"more_keyboard",
                                   MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (answer == IDYES && node) node->remove(device.id);
  }

  void confirmLeave() {
    if (!syncOn || !node) return;
    const int answer = MessageBoxW(hwnd, L"要让这台设备离开设备组吗？其他设备之间继续同步。", L"more_keyboard",
                                   MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (answer == IDYES && node) node->leave();
  }

  void handleCommand(UINT cmd) {
    if (cmd == kIdSync) {
      if (syncOn) {
        stopSync();
        writeSyncSetting(false);
      } else {
        startSync();
      }
      return;
    }
    if (cmd == kIdSyncWords) {
      if (!syncOn || !node) return;
      syncWordsOn = !syncWordsOn;
      writeSyncWordsSetting(syncWordsOn);
      node->syncWords(syncWordsOn);
      return;
    }
    if (cmd == kIdAllow) {
      if (!syncOn || !node) return;
      node->allowPairing(true);
      balloon(L"2 分钟内，其他设备可以加入");
      return;
    }
    if (cmd == kIdLeave) {
      confirmLeave();
      return;
    }
    if (cmd >= kIdPairBase && cmd < kIdPairBase + 100) {
      const std::size_t index = cmd - kIdPairBase;
      if (!syncOn || !node || index >= menuFound.size()) return;
      const FoundDevice device = menuFound[index];
      if (node->pair(device.address, device.port) == 0) balloon(L"已有添加正在进行", NIIF_WARNING);
      return;
    }
    if (cmd >= kIdUnpairBase && cmd < kIdUnpairBase + 100) {
      confirmUnpair(cmd - kIdUnpairBase);
    }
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
          if (event == WM_CONTEXTMENU || event == NIN_SELECT || event == NIN_KEYSELECT) {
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

SyncApp::SyncApp(std::wstring folder, WordStore* words) {
  try {
    impl_ = std::make_unique<Impl>();
    impl_->folder = std::move(folder);
    impl_->settingsPath = joinPath(impl_->folder, L"settings.ini");
    impl_->storePath = joinPath(impl_->folder, L"devices");
    impl_->words = words;
    impl_->syncWordsOn = impl_->readSyncWordsSetting();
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
    if (!impl_->classRegistered) return;

    impl_->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWndClass, L"more_keyboard", WS_POPUP, 0, 0, 0, 0,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), impl_.get());
    if (impl_->hwnd == nullptr) return;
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

bool SyncApp::dialogMessage(MSG& msg) {
  return impl_ && impl_->pairHwnd != nullptr && IsDialogMessageW(impl_->pairHwnd, &msg) != FALSE;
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
