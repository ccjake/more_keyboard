#include "sync_app.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <imm.h>

#include "../ui/theme.h"
#include "clipboard.h"
#include "crypto_cng.h"
#include "device_store.h"
#include "discovery.h"
#include "image_codec.h"
#include "mk/image_transfer.h"
#include "mk/sync.h"
#include "sync_node.h"
#include "update.h"
#include "word_store.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "imm32.lib")
// Buttons in the style of the system.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' \
version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace mk::win {
namespace {

constexpr wchar_t kWndClass[] = L"mk.win.syncapp";
constexpr wchar_t kPairClass[] = L"mk.win.pairing";
constexpr wchar_t kSettingsClass[] = L"mk.win.settings";
constexpr wchar_t kPhrasesClass[] = L"mk.win.phrases";
constexpr UINT kTrayId = 1;
constexpr UINT kTrayMsg = WM_APP + 1;
constexpr UINT kMsgFound = WM_APP + 2;
constexpr UINT kMsgText = WM_APP + 3;
constexpr UINT kMsgCode = WM_APP + 4;
constexpr UINT kMsgPairEnd = WM_APP + 5;
constexpr UINT kMsgDevices = WM_APP + 6;
constexpr UINT kMsgNet = WM_APP + 7;
constexpr UINT kMsgUpdate = WM_APP + 8;
constexpr UINT kMsgImage = WM_APP + 9;
constexpr UINT kTimerRefresh = 1;
constexpr UINT kTimerNet = 2;
constexpr UINT kTimerSettings = 3;
constexpr UINT kIdSync = 100;
constexpr UINT kIdAllow = 101;
constexpr UINT kIdLeave = 102;
constexpr UINT kIdSyncWords = 103;
constexpr UINT kIdSettings = 104;
constexpr UINT kIdSyncImages = 105;
constexpr UINT kIdPairBase = 200;
constexpr UINT kIdUnpairBase = 400;
constexpr UINT kPairSame = 501;
constexpr UINT kPairDiff = 502;
constexpr UINT kSetSync = 700;     // checkbox 剪贴板同步
constexpr UINT kSetWords = 701;    // checkbox 同步词库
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
constexpr UINT kSetGroupBox = 712;  // static: 设备组
constexpr UINT kSetAddBox = 713;    // static: 附近的设备
constexpr UINT kSetTray = 714;    // checkbox: icon in the notification area
constexpr UINT kSetEnglishPunct = 715;  // checkbox: English punctuation only
constexpr UINT kSetLangLabel = 716;     // static: 候选语言
constexpr UINT kSetLangZh = 717;        // checkbox: 中文
constexpr UINT kSetLangDe = 718;        // checkbox: 德语
constexpr UINT kSetLangEn = 719;        // checkbox: 英语
constexpr UINT kSetAbout = 720;         // static: version and licence
constexpr UINT kSetUpdate = 721;        // button: look for a new version, download it, install it
constexpr UINT kSetTitleInput = 722;    // static: titles of the cards
constexpr UINT kSetTitleSync = 723;
constexpr UINT kSetTitleDevices = 724;
constexpr UINT kSetImages = 725;        // checkbox: images on the clipboard too
constexpr UINT kSetPhrasesLabel = 726;  // static: 自造词
constexpr UINT kSetPhrases = 727;       // button: opens the window with the phrases
constexpr UINT kSetLearnedLabel = 728;  // static: 学到的词
constexpr UINT kSetForget = 729;        // button: back to the words of the dictionaries
constexpr UINT kSetShuangpin = 730;     // checkbox: 小鹤双拼
constexpr UINT kPhraseHint = 740;       // the window with the phrases
constexpr UINT kPhraseCodeLabel = 741;
constexpr UINT kPhraseCode = 742;       // edit: letters to type
constexpr UINT kPhraseTextLabel = 743;
constexpr UINT kPhraseText = 744;       // edit: what they give
constexpr UINT kPhraseAdd = 745;
constexpr UINT kPhraseList = 746;
constexpr UINT kPhraseRemove = 747;
constexpr UINT kPhraseStatus = 748;
constexpr UINT kPhraseClear = 749;
constexpr int kCardRadius = 8;
constexpr int kButtonRadius = 6;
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

std::string wideToUtf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                    nullptr, nullptr);
  if (n <= 0) return {};
  std::string out(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
  return out;
}

// Text of a control without the blanks around it.
std::wstring trimmedText(HWND control) {
  std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
  text.resize(static_cast<std::size_t>(GetWindowTextW(control, text.data(), static_cast<int>(text.size()))));
  const wchar_t* blank = L" \t\u3000";
  const std::size_t from = text.find_first_not_of(blank);
  if (from == std::wstring::npos) return {};
  return text.substr(from, text.find_last_not_of(blank) - from + 1);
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

// An image on its way between the clipboard and the node.
struct ImageMsg {
  enum class Step {
    Encode,  // copied here: becomes `image`
    Encoded,
    Decode,  // arrived as `image`: becomes `dib` too
    Decoded,
  };
  Step step = Step::Encode;
  std::uint64_t copy = 0;  // Impl::copies when it started; anything copied later is newer
  mk::sync::Bytes image;
  mk::sync::Bytes dib;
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

// Converts images away from the window's thread: a large one takes half a second.
class ImageWorker {
 public:
  explicit ImageWorker(HWND target) : target_(target), thread_([this] { run(); }) {}
  ~ImageWorker() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
  }
  void add(std::unique_ptr<ImageMsg> job) {  // replaces one that waits: it is older
    {
      std::lock_guard<std::mutex> lock(mutex_);
      job_ = std::move(job);
    }
    wake_.notify_one();
  }

 private:
  void run() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    for (;;) {
      std::unique_ptr<ImageMsg> job;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock, [this] { return stop_ || job_; });
        if (stop_) break;
        job = std::move(job_);
      }
      bool ok = false;
      if (job->step == ImageMsg::Step::Encode) {
        ok = job->dib.empty() || encodeDib(job->dib.data(), job->dib.size(), mk::sync::kMaxImage, job->image);
        job->dib = {};
        job->step = ImageMsg::Step::Encoded;
      } else if (job->step == ImageMsg::Step::Decode) {
        ok = decodeToDib(job->image, job->dib);
        job->step = ImageMsg::Step::Decoded;
      }
      if (ok && postOwned(target_, kMsgImage, job.get())) job.release();
    }
    if (com) CoUninitialize();
  }

  HWND target_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::unique_ptr<ImageMsg> job_;
  bool stop_ = false;
  std::thread thread_;  // last: it uses the others
};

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
  std::wstring text = L"版本 ";
  text += MK_WIDEN(MK_VERSION);
  text += L" · GPL-3.0 · github.com/ccjake/multi_keyboard";
  return text;
}

// How a button is drawn. All of them are ordinary buttons for the keyboard and for screen readers.
enum class Look : DWORD_PTR {
  Button,
  Primary,  // the main action, in the accent colour
  Switch,   // a check box: text on the left, switch on the right
  Chip,     // a check box: filled when chosen
};

HFONT makeUiFont(int pt, UINT dpi, int weight = FW_NORMAL) {
  return CreateFontW(-MulDiv(pt, static_cast<int>(dpi), 72), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                     L"Microsoft YaHei UI");
}

void drawButton(HWND hwnd, HDC dc, Look look, const Theme& theme, COLORREF behind) {
  RECT all{};
  GetClientRect(hwnd, &all);
  const UINT dpi = dpiOf(hwnd);
  const bool enabled = IsWindowEnabled(hwnd) != FALSE;
  const LRESULT state = SendMessageW(hwnd, BM_GETSTATE, 0, 0);
  const bool checked = (state & BST_CHECKED) != 0;
  const bool pressed = (state & BST_PUSHED) != 0;
  const bool hot = enabled && GetPropW(hwnd, L"mk.hot") != nullptr;
  const bool focus = GetFocus() == hwnd && (SendMessageW(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0;
  wchar_t text[128] = {};
  GetWindowTextW(hwnd, text, 128);

  fillRect(dc, all, behind);
  SetBkMode(dc, TRANSPARENT);
  const HGDIOBJ oldFont = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)));
  const COLORREF off = mixColors(theme.dim, behind, 0.4);

  if (look == Look::Switch) {
    const int height = scale(20, dpi), width = scale(38, dpi), line = scale(2, dpi);
    RECT track{all.right - width - line, (all.bottom - height) / 2, all.right - line, 0};
    track.bottom = track.top + height;
    if (focus) {
      RECT ring = track;
      InflateRect(&ring, line, line);
      fillRoundFrame(dc, ring, height / 2 + line, behind, theme.accent, (std::max)(1, scale(1, dpi)));
    }
    COLORREF color = checked ? theme.accent : theme.dim;
    if (!enabled) color = mixColors(color, behind, 0.6);
    else if (hot) color = mixColors(color, theme.text, 0.12);
    fillRound(dc, track, height / 2, color);
    const int margin = scale(3, dpi);
    RECT knob = track;
    InflateRect(&knob, -margin, -margin);
    if (checked) knob.left = knob.right - (knob.bottom - knob.top);
    else knob.right = knob.left + (knob.bottom - knob.top);
    fillRound(dc, knob, (knob.bottom - knob.top) / 2, theme.onAccent);
    RECT label{0, 0, track.left - scale(8, dpi), all.bottom};
    SetTextColor(dc, enabled ? theme.text : off);
    DrawTextW(dc, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  } else {
    const bool filled = look == Look::Primary || (look == Look::Chip && checked);
    COLORREF color = filled ? theme.accent : hot || pressed ? theme.hover : theme.control;
    COLORREF border = filled ? theme.accent : theme.border;
    COLORREF label = filled ? theme.onAccent : theme.text;
    if (!enabled) {
      color = theme.control;
      border = mixColors(theme.border, behind, 0.4);
      label = off;
    } else if (filled && (hot || pressed)) {
      color = border = mixColors(theme.accent, RGB(0, 0, 0), pressed ? 0.2 : 0.1);
    }
    const int radius = scale(kButtonRadius, dpi);
    if (focus) {
      const int line = (std::max)(2, scale(2, dpi));
      fillRoundFrame(dc, all, radius, filled ? theme.onAccent : color, theme.accent, line);
      RECT inner = all;
      InflateRect(&inner, -2 * line, -2 * line);
      if (filled) fillRound(dc, inner, radius - line, color);
    } else {
      fillRoundFrame(dc, all, radius, color, border);
    }
    SetTextColor(dc, label);
    DrawTextW(dc, text, -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  }
  SelectObject(dc, oldFont);
}

}  // namespace

struct SyncApp::Impl {
  std::wstring folder;
  std::wstring settingsPath;
  std::wstring storePath;
  WordStore* words = nullptr;
  std::function<void(const mk::Languages&)> onLanguages;
  mk::Languages languagesOn;
  std::function<void(mk::PinyinScheme)> onScheme;
  mk::PinyinScheme schemeOn = mk::PinyinScheme::Full;
  std::mutex wordsMu;
  HWND hwnd = nullptr;
  HWND pairHwnd = nullptr;
  HWND settingsHwnd = nullptr;
  HWND phrasesHwnd = nullptr;
  UINT taskbarCreated = 0;
  bool iconAdded = false;
  bool trayOn = false;
  std::atomic<bool> englishPunctOn{false};
  bool syncOn = false;
  bool syncWordsOn = true;
  bool syncImagesOn = true;
  bool classRegistered = false;
  bool pairClassRegistered = false;
  bool settingsClassRegistered = false;
  bool phrasesClassRegistered = false;
  HANDLE ipNotify = nullptr;
  ULONGLONG lastRefresh = 0;

  std::unique_ptr<mk::sync::Crypto> crypto;
  std::unique_ptr<DeviceStore> store;
  std::unique_ptr<SyncNode> node;
  std::unique_ptr<Discovery> discovery;
  std::unique_ptr<Clipboard> clipboard;
  std::unique_ptr<ImageWorker> imageWorker;
  std::uint64_t copies = 0;  // counts what was copied here or arrived

  enum class UpdateStep { Check, Busy, Download, Install };
  std::unique_ptr<Updater> updater;
  UpdateStep updateStep = UpdateStep::Check;
  Release updateRelease;
  std::wstring updateInstaller;

  std::map<std::string, FoundMsg> found;
  std::vector<FoundDevice> menuFound;
  std::vector<mk::sync::Device> menuPaired;
  std::vector<FoundDevice> settingsFound;
  std::vector<mk::sync::Device> settingsPaired;
  std::vector<std::wstring> settingsFoundLabels;  // as shown now
  std::vector<std::wstring> settingsMemberLabels;
  std::vector<UserWords::Phrase> phrases;  // as listed now
  std::vector<std::wstring> phraseLabels;
  std::string settingsFoundSel;
  std::string settingsMemberSel;

  std::uint64_t pairingId = 0;
  std::wstring pairPeer;
  std::wstring pairCode;
  HFONT pairFont = nullptr;
  HFONT pairBigFont = nullptr;
  HFONT settingsFont = nullptr;
  HFONT titleFont = nullptr;
  HFONT phrasesFont = nullptr;
  Theme theme;
  HBRUSH pageBrush = nullptr;
  HBRUSH surfaceBrush = nullptr;
  std::vector<RECT> cards;   // of the settings window
  std::vector<RECT> frames;  // around its lists
  std::vector<RECT> lines;   // between the rows of a card
  std::vector<RECT> phraseFrames;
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

  mk::PinyinScheme readSchemeSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"shuangpin", 0, settingsPath.c_str()) != 0 ? mk::PinyinScheme::Xiaohe
                                                                                               : mk::PinyinScheme::Full;
  }

  void setScheme(mk::PinyinScheme scheme) {
    schemeOn = scheme;
    WritePrivateProfileStringW(L"more_keyboard", L"shuangpin", scheme == mk::PinyinScheme::Xiaohe ? L"1" : L"0",
                               settingsPath.c_str());
    if (onScheme) onScheme(scheme);
  }

  bool readSyncWordsSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"sync_words", 1, settingsPath.c_str()) != 0;
  }

  void writeSyncWordsSetting(bool on) const {
    WritePrivateProfileStringW(L"more_keyboard", L"sync_words", on ? L"1" : L"0", settingsPath.c_str());
  }

  bool readSyncImagesSetting() const {
    return GetPrivateProfileIntW(L"more_keyboard", L"sync_images", 1, settingsPath.c_str()) != 0;
  }

  void writeSyncImagesSetting(bool on) const {
    WritePrivateProfileStringW(L"more_keyboard", L"sync_images", on ? L"1" : L"0", settingsPath.c_str());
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
    wcsncpy_s(nid.szInfoTitle, L"多元输入法", _TRUNCATE);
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
    wcsncpy_s(nid.szTip, L"多元输入法", _TRUNCATE);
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
    for (HFONT* font : {&settingsFont, &titleFont}) {
      if (*font != nullptr) DeleteObject(*font);
      *font = nullptr;
    }
  }

  // Light or dark, as the rest of Windows.
  void applyTheme(HWND window) {
    theme = makeTheme(systemDark());
    for (HBRUSH* brush : {&pageBrush, &surfaceBrush}) {
      if (*brush != nullptr) DeleteObject(*brush);
    }
    pageBrush = CreateSolidBrush(theme.page);
    surfaceBrush = CreateSolidBrush(theme.surface);
    if (window == nullptr) return;
    const BOOL dark = theme.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    for (UINT id : {kSetFound, kSetMembers, kPhraseList}) {
      const HWND list = GetDlgItem(window, static_cast<int>(id));
      if (list != nullptr) SetWindowTheme(list, theme.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  }

  void onThemeChange(HWND window, LPARAM what) {
    if (what != 0 && lstrcmpiW(reinterpret_cast<const wchar_t*>(what), L"ImmersiveColorSet") == 0) applyTheme(window);
  }

  static LRESULT CALLBACK buttonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR look) {
    const HWND parent = GetParent(hwnd);
    Impl* impl = from(parent);
    switch (msg) {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      case WM_PRINTCLIENT: {
        if (impl == nullptr) break;
        PAINTSTRUCT ps{};
        HDC target = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(wParam);
        RECT size{};
        GetClientRect(hwnd, &size);
        HDC dc = CreateCompatibleDC(target);
        HBITMAP bitmap = CreateCompatibleBitmap(target, (std::max)(1L, size.right), (std::max)(1L, size.bottom));
        const HGDIOBJ old = SelectObject(dc, bitmap);
        drawButton(hwnd, dc, static_cast<Look>(look), impl->theme, impl->theme.surface);
        BitBlt(target, 0, 0, size.right, size.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_MOUSEMOVE:
        if (GetPropW(hwnd, L"mk.hot") == nullptr) {
          SetPropW(hwnd, L"mk.hot", reinterpret_cast<HANDLE>(1));
          TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
          TrackMouseEvent(&track);
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
      case WM_MOUSELEAVE:
        RemovePropW(hwnd, L"mk.hot");
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
      case WM_SETTEXT:
      case WM_ENABLE:
      case WM_SETFOCUS:
      case WM_KILLFOCUS:
      case WM_UPDATEUISTATE:
      case BM_SETCHECK:
      case BM_SETSTATE:
      case BM_SETSTYLE: {  // the system draws its own button here
        const LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        return result;
      }
      case WM_NCDESTROY:
        RemovePropW(hwnd, L"mk.hot");
        RemoveWindowSubclass(hwnd, buttonProc, id);
        break;
      default:
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
  }

  static void setLook(HWND button, Look look) {
    if (button == nullptr) return;
    SetWindowSubclass(button, buttonProc, 1, static_cast<DWORD_PTR>(look));  // again: changes the look
    InvalidateRect(button, nullptr, FALSE);
  }

  void drawListItem(const DRAWITEMSTRUCT& item) const {
    fillRect(item.hDC, item.rcItem, theme.surface);
    if (item.itemID == static_cast<UINT>(-1)) return;
    const UINT dpi = dpiOf(item.hwndItem);
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    if (selected) {
      RECT r = item.rcItem;
      InflateRect(&r, 0, -scale(1, dpi));
      fillRound(item.hDC, r, scale(kButtonRadius, dpi), theme.accent);
    }
    const LRESULT length = SendMessageW(item.hwndItem, LB_GETTEXTLEN, item.itemID, 0);
    if (length <= 0) return;
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    SendMessageW(item.hwndItem, LB_GETTEXT, item.itemID, reinterpret_cast<LPARAM>(text.data()));
    RECT r = item.rcItem;
    InflateRect(&r, -scale(8, dpi), 0);
    const HGDIOBJ old = SelectObject(item.hDC, reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0)));
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, selected ? theme.onAccent : theme.text);
    DrawTextW(item.hDC, text.c_str(), static_cast<int>(length), &r,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(item.hDC, old);
  }

  void drawSettingsPage(HDC dc) const {
    RECT all{};
    GetClientRect(settingsHwnd, &all);
    fillRect(dc, all, theme.page);
    for (const RECT& r : cards) fillRoundFrame(dc, r, scale(kCardRadius, settingsDpi), theme.surface, theme.border);
    for (const RECT& r : frames) fillRoundFrame(dc, r, scale(kButtonRadius, settingsDpi), theme.surface, theme.border);
    for (const RECT& r : lines) fillRect(dc, r, theme.border);
  }

  void closeSettingsWindow() {
    if (phrasesHwnd != nullptr) DestroyWindow(phrasesHwnd);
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
    imageWorker.reset();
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
    cb.image = [self](mk::sync::Bytes image) {
      auto msg = std::make_unique<ImageMsg>();
      msg->step = ImageMsg::Step::Decode;
      msg->image = std::move(image);
      if (postOwned(self->hwnd, kMsgImage, msg.get())) msg.release();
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
    syncImagesOn = readSyncImagesSetting();
    node->syncImages(syncImagesOn);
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
      ++self->copies;
      if (clip.image.empty()) {
        self->node->localText(clip.text, clip.sensitive);
        return;
      }
      auto job = std::make_unique<ImageMsg>();
      (clip.dib ? job->dib : job->image) = clip.image;
      self->convert(std::move(job));
    });
    clipboard->readImages(syncImagesOn);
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

  void convert(std::unique_ptr<ImageMsg> job) {
    job->copy = copies;
    if (!imageWorker) imageWorker = std::make_unique<ImageWorker>(hwnd);
    imageWorker->add(std::move(job));
  }

  void onImage(std::unique_ptr<ImageMsg> msg) {
    if (!node || !clipboard || !syncImagesOn) return;
    if (msg->step == ImageMsg::Step::Decode) {
      ++copies;
      convert(std::move(msg));
      return;
    }
    if (msg->copy != copies) return;  // something newer was copied meanwhile
    if (msg->step == ImageMsg::Step::Encoded) {
      node->localImage(std::make_shared<const mk::sync::Bytes>(std::move(msg->image)));
    } else if (msg->step == ImageMsg::Step::Decoded) {
      clipboard->writeImage(msg->image, msg->dib);
    }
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
                L"同步词库");
    AppendMenuW(menu, MF_STRING | (syncImagesOn ? MF_CHECKED : MF_UNCHECKED) | (syncOn ? 0 : MF_GRAYED), kIdSyncImages,
                L"同步图片");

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
    const int answer = MessageBoxW(dialogOwner(), text.c_str(), L"多元输入法",
                                   MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (answer == IDYES && node) node->remove(device.id);
  }

  void confirmLeave() {
    if (!syncOn || !node) return;
    const int answer =
        MessageBoxW(dialogOwner(), L"要让这台设备离开设备组吗？其他设备之间继续同步。", L"多元输入法",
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

  void setSyncImages(bool on) {
    if (!syncOn || !node) return;
    syncImagesOn = on;
    writeSyncImagesSetting(on);
    node->syncImages(on);
    if (clipboard) clipboard->readImages(on);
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
    if (cmd == kIdSyncImages) {
      setSyncImages(!syncImagesOn);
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

  HWND makeChild(const wchar_t* cls, const wchar_t* text, DWORD style, UINT id) {
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, settingsHwnd,
                                 reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    return child;
  }

  void makeButton(const wchar_t* text, UINT id, Look look) {
    const DWORD style = look == Look::Switch || look == Look::Chip ? BS_AUTOCHECKBOX : BS_PUSHBUTTON;
    setLook(makeChild(L"BUTTON", text, WS_TABSTOP | style, id), look);
  }

  void layoutSettings(const RECT* place) {
    if (settingsHwnd == nullptr) return;
    settingsDpi = dpiOf(settingsHwnd);
    destroySettingsFont();
    settingsFont = makeUiFont(9, settingsDpi);
    titleFont = makeUiFont(9, settingsDpi, FW_SEMIBOLD);
    const int w = scale(520, settingsDpi);
    const int h = scale(666, settingsDpi);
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

    auto px = [&](int value) { return scale(value, settingsDpi); };
    auto move = [&](UINT id, int x0, int y0, int width, int height) {  // in units of 1/96 inch
      HWND child = GetDlgItem(settingsHwnd, static_cast<int>(id));
      if (child == nullptr) return;
      MoveWindow(child, px(x0), px(y0), px(x0 + width) - px(x0), px(y0 + height) - px(y0), TRUE);
      const bool title = id == kSetTitleInput || id == kSetTitleSync || id == kSetTitleDevices;
      SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(title ? titleFont : settingsFont), TRUE);
    };
    auto rect = [&](int left, int top, int right, int bottom) { return RECT{px(left), px(top), px(right), px(bottom)}; };
    cards.clear();
    frames.clear();
    lines.clear();
    auto line = [&](int top) { lines.push_back({px(28), px(top), px(492), px(top) + 1}); };

    move(kSetTitleInput, 20, 12, 200, 18);
    cards.push_back(rect(16, 34, 504, 206));
    move(kSetLangLabel, 28, 38, 160, 28);
    move(kSetLangZh, 292, 38, 62, 28);
    move(kSetLangDe, 361, 38, 62, 28);
    move(kSetLangEn, 430, 38, 62, 28);
    line(69);
    move(kSetShuangpin, 28, 71, 216, 30);
    move(kSetEnglishPunct, 276, 71, 216, 30);
    line(103);
    move(kSetTray, 28, 105, 464, 30);
    line(137);
    move(kSetPhrasesLabel, 28, 141, 330, 28);
    move(kSetPhrases, 372, 141, 120, 28);
    line(171);
    move(kSetLearnedLabel, 28, 175, 330, 28);
    move(kSetForget, 372, 175, 120, 28);

    move(kSetTitleSync, 20, 214, 200, 18);
    cards.push_back(rect(16, 235, 504, 356));
    move(kSetSync, 28, 239, 464, 26);
    move(kSetSyncHint, 28, 266, 400, 18);
    line(287);
    move(kSetImages, 28, 289, 464, 30);
    line(321);
    move(kSetWords, 28, 323, 464, 30);

    move(kSetTitleDevices, 20, 364, 160, 18);
    move(kSetSelf, 200, 364, 300, 18);
    cards.push_back(rect(16, 386, 504, 582));
    move(kSetGroupBox, 28, 394, 220, 18);
    move(kSetAddBox, 272, 394, 220, 18);
    frames.push_back(rect(28, 416, 248, 498));
    frames.push_back(rect(272, 416, 492, 498));
    move(kSetMembers, 32, 420, 212, 74);
    move(kSetFound, 276, 420, 212, 74);
    move(kSetRemove, 28, 506, 106, 28);
    move(kSetLeave, 142, 506, 106, 28);
    move(kSetPair, 272, 506, 76, 28);
    move(kSetAllow, 356, 506, 136, 28);
    move(kSetHint, 28, 540, 464, 32);

    cards.push_back(rect(16, 592, 504, 632));
    move(kSetAbout, 28, 603, 330, 18);
    move(kSetUpdate, 372, 598, 120, 28);
    move(kSetStatus, 20, 640, 480, 18);
    for (UINT id : {kSetMembers, kSetFound}) {
      SendDlgItemMessageW(settingsHwnd, static_cast<int>(id), LB_SETITEMHEIGHT, 0, px(24));
    }
    InvalidateRect(settingsHwnd, nullptr, TRUE);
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

  // Called every few seconds: leaves a list alone that has not changed, so that it does not flicker.
  static void fillList(HWND list, const std::vector<std::wstring>& labels, std::vector<std::wstring>& shown) {
    if (list == nullptr) return;
    if (labels == shown && SendMessageW(list, LB_GETCOUNT, 0, 0) == static_cast<LRESULT>(labels.size())) return;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const std::wstring& label : labels) SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    shown = labels;
  }

  void refreshSettings() {
    if (settingsHwnd == nullptr) return;
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetSync), syncOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetWords), syncWordsOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetImages), syncImagesOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetTray), trayOn ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetEnglishPunct),
                   englishPunctOn.load() ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetShuangpin),
                   schemeOn == mk::PinyinScheme::Xiaohe ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangZh), languagesOn.chinese ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangDe), languagesOn.german ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(settingsHwnd, static_cast<int>(kSetLangEn), languagesOn.english ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetWords)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetImages)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetAllow)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetFound)), syncOn ? TRUE : FALSE);
    EnableWindow(GetDlgItem(settingsHwnd, static_cast<int>(kSetMembers)), syncOn ? TRUE : FALSE);

    collectFound(settingsFound);
    settingsPaired.clear();
    if (syncOn && store) settingsPaired = store->members();

    HWND foundList = GetDlgItem(settingsHwnd, static_cast<int>(kSetFound));
    HWND memberList = GetDlgItem(settingsHwnd, static_cast<int>(kSetMembers));
    std::vector<std::wstring> foundLabels, memberLabels;

    int foundSel = -1;
    int memberSel = -1;
    if (syncOn) {
      for (std::size_t i = 0; i < settingsFound.size(); ++i) {
        const std::wstring label = displayName(settingsFound[i].name, settingsFound[i].id);
        foundLabels.push_back(label);
        if (!settingsFoundSel.empty() && settingsFound[i].id == settingsFoundSel) foundSel = static_cast<int>(i);
      }
      for (std::size_t i = 0; i < settingsPaired.size(); ++i) {
        std::wstring label = displayName(settingsPaired[i].name, settingsPaired[i].id);
        label += isConnected(settingsPaired[i].id) ? L"（已连接）" : L"（未连接）";
        memberLabels.push_back(label);
        if (!settingsMemberSel.empty() && settingsPaired[i].id == settingsMemberSel) memberSel = static_cast<int>(i);
      }
    } else {
      settingsFoundSel.clear();
      settingsMemberSel.clear();
    }
    fillList(foundList, foundLabels, settingsFoundLabels);
    fillList(memberList, memberLabels, settingsMemberLabels);
    if (foundList != nullptr) SendMessageW(foundList, LB_SETCURSEL, static_cast<WPARAM>(foundSel), 0);
    if (memberList != nullptr) SendMessageW(memberList, LB_SETCURSEL, static_cast<WPARAM>(memberSel), 0);
    if (foundSel < 0) settingsFoundSel.clear();
    if (memberSel < 0) settingsMemberSel.clear();

    SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetHint),
                    syncOn ? L"两台设备都打开同步。在另一台设备上选“允许加入”，再在这里选中它并点“添加”；\n或者反过来。"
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
    settingsHwnd = CreateWindowExW(WS_EX_APPWINDOW, kSettingsClass, L"多元输入法 设置",
                                   WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT,
                                   CW_USEDEFAULT, 520, 666, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (settingsHwnd == nullptr) return;
    HICON icon = appIcon();
    if (icon != nullptr) {
      SendMessageW(settingsHwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
      SendMessageW(settingsHwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    }
    const DWORD label = SS_LEFT | SS_NOPREFIX;
    const DWORD list = WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS;
    makeChild(L"STATIC", L"输入", label, kSetTitleInput);
    makeChild(L"STATIC", L"候选语言", label | SS_CENTERIMAGE, kSetLangLabel);
    makeButton(L"中文", kSetLangZh, Look::Chip);
    makeButton(L"德语", kSetLangDe, Look::Chip);
    makeButton(L"英语", kSetLangEn, Look::Chip);
    makeButton(L"小鹤双拼", kSetShuangpin, Look::Switch);
    makeButton(L"只用英语标点", kSetEnglishPunct, Look::Switch);
    makeButton(L"在任务栏右下角显示图标", kSetTray, Look::Switch);
    makeChild(L"STATIC", L"自造词（输入匹配码，文字排第一）", label | SS_CENTERIMAGE, kSetPhrasesLabel);
    makeButton(L"管理…", kSetPhrases, Look::Button);
    makeChild(L"STATIC", L"词库（清除学到的词，保留自造词）", label | SS_CENTERIMAGE, kSetLearnedLabel);
    makeButton(L"初始化词库…", kSetForget, Look::Button);
    makeChild(L"STATIC", L"同步", label, kSetTitleSync);
    makeButton(L"剪贴板同步", kSetSync, Look::Switch);
    makeChild(L"STATIC", L"同一 Wi-Fi 下，设备组里的设备互相同步复制的内容。", label, kSetSyncHint);
    makeButton(L"同步图片（最大 10 MB）", kSetImages, Look::Switch);
    makeButton(L"同步词库", kSetWords, Look::Switch);
    makeChild(L"STATIC", L"设备", label, kSetTitleDevices);
    makeChild(L"STATIC", L"", SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS, kSetSelf);
    makeChild(L"STATIC", L"设备组", label, kSetGroupBox);
    makeChild(L"LISTBOX", L"", list, kSetMembers);
    makeButton(L"移出设备组", kSetRemove, Look::Button);
    makeButton(L"离开设备组", kSetLeave, Look::Button);
    makeChild(L"STATIC", L"附近的设备", label, kSetAddBox);
    makeChild(L"LISTBOX", L"", list, kSetFound);
    makeButton(L"添加", kSetPair, Look::Primary);
    makeButton(L"允许加入（2 分钟）", kSetAllow, Look::Button);
    makeChild(L"STATIC", L"", label, kSetHint);
    const std::wstring about = aboutText();
    makeChild(L"STATIC", about.c_str(), label | SS_ENDELLIPSIS, kSetAbout);
    makeButton(L"检查更新", kSetUpdate, Look::Button);
    makeChild(L"STATIC", L"", label | SS_ENDELLIPSIS, kSetStatus);
    showUpdateStep();
    applyTheme(settingsHwnd);
    layoutSettings(nullptr);
    SetWindowPos(settingsHwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    SetForegroundWindow(settingsHwnd);
    SetTimer(settingsHwnd, kTimerSettings, kSettingsRefreshMs, nullptr);
    refreshSettings();
  }

  void hideSettings() {
    if (settingsHwnd == nullptr) return;
    KillTimer(settingsHwnd, kTimerSettings);
    hidePhrases();
    ShowWindow(settingsHwnd, SW_HIDE);
  }

  // The window with the phrases, above the settings.

  void layoutPhrases(const RECT* place) {
    if (phrasesHwnd == nullptr) return;
    const UINT dpi = dpiOf(phrasesHwnd);
    if (phrasesFont != nullptr) DeleteObject(phrasesFont);
    phrasesFont = makeUiFont(9, dpi);
    RECT rc{0, 0, scale(440, dpi), scale(436, dpi)};
    AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(GetWindowLongPtrW(phrasesHwnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(phrasesHwnd, GWL_EXSTYLE)), dpi);
    const int width = rc.right - rc.left, height = rc.bottom - rc.top;
    POINT at{};
    if (place != nullptr) {
      at = {place->left, place->top};
    } else {
      RECT below{};
      GetWindowRect(settingsHwnd, &below);
      at = {below.left + (below.right - below.left - width) / 2, below.top + (below.bottom - below.top - height) / 2};
    }
    SetWindowPos(phrasesHwnd, HWND_TOP, at.x, at.y, width, height, SWP_NOACTIVATE);
    auto px = [&](int value) { return scale(value, dpi); };
    auto move = [&](UINT id, int x, int y, int w, int h) {
      const HWND child = GetDlgItem(phrasesHwnd, static_cast<int>(id));
      MoveWindow(child, px(x), px(y), px(x + w) - px(x), px(y + h) - px(y), TRUE);
      SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(phrasesFont), TRUE);
    };
    auto frame = [&](int x, int y, int w, int h) { phraseFrames.push_back({px(x), px(y), px(x + w), px(y + h)}); };
    phraseFrames.clear();
    move(kPhraseHint, 16, 12, 408, 36);
    move(kPhraseCodeLabel, 16, 56, 110, 18);
    move(kPhraseTextLabel, 136, 56, 196, 18);
    frame(16, 76, 110, 30);
    move(kPhraseCode, 24, 82, 94, 18);
    frame(136, 76, 196, 30);
    move(kPhraseText, 144, 82, 180, 18);
    move(kPhraseAdd, 342, 76, 82, 30);
    frame(16, 118, 408, 242);
    move(kPhraseList, 20, 122, 400, 234);
    move(kPhraseClear, 16, 370, 120, 30);
    move(kPhraseRemove, 342, 370, 82, 30);
    move(kPhraseStatus, 16, 410, 408, 18);
    SendDlgItemMessageW(phrasesHwnd, static_cast<int>(kPhraseList), LB_SETITEMHEIGHT, 0, px(26));
    InvalidateRect(phrasesHwnd, nullptr, TRUE);
  }

  void phraseStatus(const wchar_t* text) { SetDlgItemTextW(phrasesHwnd, static_cast<int>(kPhraseStatus), text); }

  void refreshPhrases() {
    if (phrasesHwnd == nullptr) return;
    const HWND list = GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseList));
    const int before = listSel(phrasesHwnd, kPhraseList);
    UserWords::Phrase chosen;
    if (before >= 0 && static_cast<std::size_t>(before) < phrases.size()) chosen = phrases[static_cast<std::size_t>(before)];
    phrases = words != nullptr ? words->phrases() : std::vector<UserWords::Phrase>{};
    std::vector<std::wstring> labels;
    int selected = -1;
    for (const UserWords::Phrase& p : phrases) {
      std::wstring code, text;
      utf8ToWide(p.code, code);
      utf8ToWide(p.text, text);
      if (p.code == chosen.code && p.text == chosen.text) selected = static_cast<int>(labels.size());
      labels.push_back(code + L"  →  " + text);
    }
    fillList(list, labels, phraseLabels);
    if (listSel(phrasesHwnd, kPhraseList) != selected) SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(selected), 0);
    EnableWindow(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseRemove)), selected >= 0);
    EnableWindow(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseClear)), !phrases.empty());
  }

  void showPhrases() {
    if (!phrasesClassRegistered || settingsHwnd == nullptr) return;
    if (phrasesHwnd == nullptr) {
      phrasesHwnd = CreateWindowExW(0, kPhrasesClass, L"自造词", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, 0, 0, 440,
                                    436, settingsHwnd, nullptr, GetModuleHandleW(nullptr), this);
      if (phrasesHwnd == nullptr) return;
      auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD style, UINT id) {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, phrasesHwnd,
                               reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
      };
      const DWORD label = SS_LEFT | SS_NOPREFIX;
      child(L"STATIC", L"输入匹配码时，对应的文字排在第一个候选。同一个匹配码可以有几条，后添加的在前。", label, kPhraseHint);
      child(L"STATIC", L"匹配码", label, kPhraseCodeLabel);
      const HWND code = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_LOWERCASE, kPhraseCode);
      child(L"STATIC", L"输出的文字", label, kPhraseTextLabel);
      const HWND text = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kPhraseText);
      setLook(child(L"BUTTON", L"添加", WS_TABSTOP, kPhraseAdd), Look::Primary);
      child(L"LISTBOX", L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS, kPhraseList);
      setLook(child(L"BUTTON", L"清空自造词…", WS_TABSTOP, kPhraseClear), Look::Button);
      setLook(child(L"BUTTON", L"删除", WS_TABSTOP, kPhraseRemove), Look::Button);
      child(L"STATIC", L"", label | SS_ENDELLIPSIS, kPhraseStatus);
      SendMessageW(code, EM_SETLIMITTEXT, kMaxPhraseCodeBytes, 0);
      SendMessageW(text, EM_SETLIMITTEXT, kMaxPhraseBytes, 0);
      ImmAssociateContext(code, nullptr);  // the letters themselves, without candidates
      phraseLabels.clear();
      applyTheme(phrasesHwnd);
    }
    layoutPhrases(nullptr);
    phraseStatus(words != nullptr ? L"" : L"现在不能保存自造词。");
    EnableWindow(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseAdd)), words != nullptr);
    refreshPhrases();
    SetWindowPos(phrasesHwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    SetForegroundWindow(phrasesHwnd);
    SetFocus(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseCode)));
    SetTimer(phrasesHwnd, kTimerSettings, kSettingsRefreshMs, nullptr);  // they arrive from other devices too
  }

  void hidePhrases() {
    if (phrasesHwnd == nullptr) return;
    KillTimer(phrasesHwnd, kTimerSettings);
    ShowWindow(phrasesHwnd, SW_HIDE);
  }

  void addPhrase() {
    if (words == nullptr) return;
    const HWND codeEdit = GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseCode));
    const HWND textEdit = GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseText));
    const std::string code = UserWords::phraseCode(wideToUtf8(trimmedText(codeEdit)));
    const std::string text = wideToUtf8(trimmedText(textEdit));
    if (code.empty()) {
      phraseStatus(L"匹配码只能用字母和数字，最多 48 个。");
      SetFocus(codeEdit);
      return;
    }
    if (!UserWords::validPhraseText(text)) {
      phraseStatus(text.empty() ? L"请填写输出的文字。" : L"文字太长或者不能用，最多约 200 个汉字。");
      SetFocus(textEdit);
      return;
    }
    if (!words->addPhrase(UserWords::phraseKey(code, text))) {
      phraseStatus(L"没有添加：自造词最多 1000 条。");
      return;
    }
    std::wstring shown;
    utf8ToWide(code, shown);
    SetWindowTextW(codeEdit, L"");
    SetWindowTextW(textEdit, L"");
    refreshPhrases();
    phraseStatus((L"已添加。输入 " + shown + L" 就能看到它。").c_str());
    SetFocus(codeEdit);
  }

  void removePhrase() {
    const int sel = listSel(phrasesHwnd, kPhraseList);
    if (words == nullptr || sel < 0 || static_cast<std::size_t>(sel) >= phrases.size()) return;
    const UserWords::Phrase p = phrases[static_cast<std::size_t>(sel)];
    words->remove(UserWords::phraseKey(p.code, p.text));
    refreshPhrases();
    phraseStatus(L"已删除。");
    if (GetFocus() == nullptr || !IsWindowEnabled(GetFocus())) SetFocus(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseList)));
  }

  void clearPhrases() {
    if (words == nullptr || phrases.empty()) return;
    if (!confirm(phrasesHwnd, L"要清空全部自造词吗？“放到首位”的候选也会取消。\n\n"
                              L"打开了“同步词库”时，设备组里的其他设备也会一起清空。清空后不能恢复。")) {
      return;
    }
    words->removeAllPhrases();
    refreshPhrases();
    phraseStatus(L"已清空。");
    SetFocus(GetDlgItem(phrasesHwnd, static_cast<int>(kPhraseCode)));
  }

  void forgetLearned() {
    if (words == nullptr) {
      setStatus(L"现在不能初始化词库。");
      return;
    }
    if (!confirm(settingsHwnd, L"要把词库恢复成原来的样子吗？学到的词和它们的排序会清除，自造词和“放到首位”的候选会保留。\n\n"
                               L"打开了“同步词库”时，设备组里的其他设备也会一起初始化。清除后不能恢复。")) {
      return;
    }
    setStatus(words->forgetLearned() ? L"词库已初始化，自造词没有变。" : L"没有学到的词，词库已经是原来的样子。");
  }

  // Tests answer for the user.
  std::function<bool(const wchar_t*)> answerForTests;
  bool confirm(HWND owner, const wchar_t* text) {
    if (answerForTests) return answerForTests(text);
    return MessageBoxW(owner, text, L"多元输入法", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES;
  }

  static LRESULT CALLBACK phrasesProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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
          const UINT code = HIWORD(wParam);
          if (id == kPhraseAdd && code == BN_CLICKED) impl->addPhrase();
          if (id == kPhraseRemove && code == BN_CLICKED) impl->removePhrase();
          if (id == kPhraseClear && code == BN_CLICKED) impl->clearPhrases();
          if (id == kPhraseList && code == LBN_SELCHANGE) {
            EnableWindow(GetDlgItem(hwnd, static_cast<int>(kPhraseRemove)), listSel(hwnd, kPhraseList) >= 0);
          }
          if (id == IDCANCEL) impl->hidePhrases();
          return 0;
        }
        case DM_GETDEFID: {  // Enter in one of the fields adds the phrase
          const int focus = GetDlgCtrlID(GetFocus());
          const bool other = focus == static_cast<int>(kPhraseRemove) || focus == static_cast<int>(kPhraseClear);
          return MAKELONG(other ? focus : static_cast<int>(kPhraseAdd), DC_HASDEFID);
        }
        case WM_ERASEBKGND: {
          const HDC dc = reinterpret_cast<HDC>(wParam);
          RECT all{};
          GetClientRect(hwnd, &all);
          fillRect(dc, all, impl->theme.surface);
          for (const RECT& r : impl->phraseFrames) {
            fillRoundFrame(dc, r, scale(kButtonRadius, dpiOf(hwnd)), impl->theme.surface, impl->theme.border);
          }
          return 1;
        }
        case WM_CTLCOLORLISTBOX:
          return reinterpret_cast<LRESULT>(impl->surfaceBrush);
        case WM_CTLCOLOREDIT:
          SetBkColor(reinterpret_cast<HDC>(wParam), impl->theme.surface);
          SetTextColor(reinterpret_cast<HDC>(wParam), impl->theme.text);
          return reinterpret_cast<LRESULT>(impl->surfaceBrush);
        case WM_CTLCOLORSTATIC:
          SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
          SetTextColor(reinterpret_cast<HDC>(wParam),
                       GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == static_cast<int>(kPhraseStatus) ? impl->theme.text
                                                                                                       : impl->theme.secondary);
          return reinterpret_cast<LRESULT>(impl->surfaceBrush);
        case WM_DRAWITEM:
          impl->drawListItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
          return TRUE;
        case WM_SETTINGCHANGE:
          impl->onThemeChange(hwnd, lParam);
          break;
        case WM_TIMER:
          if (wParam == kTimerSettings) impl->refreshPhrases();
          return 0;
        case WM_CLOSE:
          impl->hidePhrases();
          return 0;
        case WM_DPICHANGED:
          impl->layoutPhrases(reinterpret_cast<const RECT*>(lParam));
          return 0;
        case WM_NCDESTROY:
          if (impl->phrasesHwnd == hwnd) impl->phrasesHwnd = nullptr;
          if (impl->phrasesFont != nullptr) DeleteObject(impl->phrasesFont);
          impl->phrasesFont = nullptr;
          SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
          break;
        default:
          break;
      }
    } catch (...) {
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  void showUpdateStep() {
    if (settingsHwnd == nullptr) return;
    const HWND button = GetDlgItem(settingsHwnd, static_cast<int>(kSetUpdate));
    if (updateStep == UpdateStep::Check) SetWindowTextW(button, L"检查更新");
    if (updateStep == UpdateStep::Download || updateStep == UpdateStep::Install) {
      std::wstring version;
      utf8ToWide(updateRelease.version, version);
      SetWindowTextW(button, ((updateStep == UpdateStep::Download ? L"下载 v" : L"安装 v") + version).c_str());
    }
    EnableWindow(button, updateStep != UpdateStep::Busy);
    setLook(button, updateStep == UpdateStep::Download || updateStep == UpdateStep::Install ? Look::Primary : Look::Button);
  }

  void onUpdateButton() {
    if (updateStep == UpdateStep::Busy) return;
    if (!updater) updater = std::make_unique<Updater>(hwnd, kMsgUpdate, MK_VERSION);
    const HWND button = GetDlgItem(settingsHwnd, static_cast<int>(kSetUpdate));
    if (updateStep == UpdateStep::Install) {
      // Windows asks for administrator rights. The installer ends this program; the next key press starts the new one.
      const auto result = reinterpret_cast<INT_PTR>(
          ShellExecuteW(settingsHwnd, L"runas", updateInstaller.c_str(), L"/SILENT /NORESTART", nullptr, SW_SHOWNORMAL));
      setStatus(result > 32 ? L"正在安装。装完后这个窗口会关闭，继续打字就是新版。" : L"没有安装，可以再点一次。");
      return;
    }
    const bool download = updateStep == UpdateStep::Download;
    updateStep = UpdateStep::Busy;
    showUpdateStep();
    SetWindowTextW(button, download ? L"下载中 0%" : L"正在检查…");
    setStatus(L"");
    if (download) updater->download(updateRelease, joinPath(folder, L"update"));
    else updater->check();
  }

  void onUpdate(const Updater::Message& m) {
    std::wstring version;
    utf8ToWide(m.release.version, version);
    switch (m.event) {
      case Updater::Event::Progress:
        if (settingsHwnd != nullptr) {
          SetDlgItemTextW(settingsHwnd, static_cast<int>(kSetUpdate),
                          (L"下载中 " + std::to_wstring(m.percent) + L"%").c_str());
        }
        return;
      case Updater::Event::UpToDate:
        updateStep = UpdateStep::Check;
        setStatus(L"已经是最新版。");
        break;
      case Updater::Event::Available:
        updateStep = UpdateStep::Download;
        updateRelease = m.release;
        setStatus((L"有新版 v" + version + L"，约 " + std::to_wstring((m.release.size + 999999) / 1000000) + L" MB。").c_str());
        break;
      case Updater::Event::Ready:
        updateStep = UpdateStep::Install;
        updateInstaller = m.installer;
        setStatus((L"v" + version + L" 已下载。点“安装”后，请在 Windows 的提示里选“是”。").c_str());
        break;
      case Updater::Event::DownloadFailed:
        updateStep = UpdateStep::Download;
        setStatus(L"下载失败，请检查网络后再试。");
        break;
      case Updater::Event::CheckFailed:
        updateStep = UpdateStep::Check;
        setStatus(L"无法检查更新，请检查网络后再试。");
        break;
    }
    showUpdateStep();
  }

  void onSettingsCommand(UINT id, UINT code) {
    if (id == kSetUpdate && code == BN_CLICKED) {
      onUpdateButton();
      return;
    }
    if (id == kSetPhrases && code == BN_CLICKED) {
      showPhrases();
      return;
    }
    if (id == kSetForget && code == BN_CLICKED) {
      forgetLearned();
      return;
    }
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
    if (id == kSetShuangpin && code == BN_CLICKED) {
      const bool on = SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetShuangpin), BM_GETCHECK, 0, 0) == BST_CHECKED;
      setScheme(on ? mk::PinyinScheme::Xiaohe : mk::PinyinScheme::Full);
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
    if (id == kSetImages && code == BN_CLICKED) {
      setSyncImages(SendDlgItemMessageW(settingsHwnd, static_cast<int>(kSetImages), BM_GETCHECK, 0, 0) == BST_CHECKED);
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
    pairFont = makeUiFont(11, pairDpi);
    pairBigFont = makeUiFont(27, pairDpi, FW_SEMIBOLD);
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
    const int bw = (inner - scale(12, pairDpi)) / 2;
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
    // Neither answer stands out: the numbers have to be compared.
    setLook(GetDlgItem(pairHwnd, kPairSame), Look::Button);
    setLook(GetDlgItem(pairHwnd, kPairDiff), Look::Button);
    applyTheme(pairHwnd);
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
    while (PeekMessageW(&msg, hwnd, kMsgImage, kMsgImage, PM_REMOVE)) delete reinterpret_cast<ImageMsg*>(msg.lParam);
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
        case WM_ERASEBKGND: {
          RECT all{};
          GetClientRect(hwnd, &all);
          fillRect(reinterpret_cast<HDC>(wParam), all, impl->theme.surface);
          return 1;
        }
        case WM_CTLCOLORSTATIC:
          SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
          SetTextColor(reinterpret_cast<HDC>(wParam),
                       GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == 604 ? impl->theme.secondary : impl->theme.text);
          return reinterpret_cast<LRESULT>(impl->surfaceBrush);
        case WM_SETTINGCHANGE:
          impl->onThemeChange(hwnd, lParam);
          break;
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
        case WM_ERASEBKGND:
          impl->drawSettingsPage(reinterpret_cast<HDC>(wParam));
          return 1;
        case WM_CTLCOLORLISTBOX:
          return reinterpret_cast<LRESULT>(impl->surfaceBrush);
        case WM_CTLCOLORSTATIC: {
          const HDC dc = reinterpret_cast<HDC>(wParam);
          const UINT id = static_cast<UINT>(GetDlgCtrlID(reinterpret_cast<HWND>(lParam)));
          SetBkMode(dc, TRANSPARENT);
          const bool plain = id == kSetLangLabel || id == kSetPhrasesLabel || id == kSetLearnedLabel || id == kSetStatus;
          SetTextColor(dc, plain ? impl->theme.text : impl->theme.secondary);
          const bool onPage = id == kSetTitleInput || id == kSetTitleSync || id == kSetTitleDevices || id == kSetSelf ||
                              id == kSetStatus;
          return reinterpret_cast<LRESULT>(onPage ? impl->pageBrush : impl->surfaceBrush);
        }
        case WM_DRAWITEM:
          impl->drawListItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
          return TRUE;
        case WM_SETTINGCHANGE:
          impl->onThemeChange(hwnd, lParam);
          break;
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
          if (owned && impl->clipboard) {
            ++impl->copies;
            impl->clipboard->write(owned->text);
          }
          return 0;
        }
        case kMsgImage: {
          std::unique_ptr<ImageMsg> owned(reinterpret_cast<ImageMsg*>(lParam));
          if (owned) impl->onImage(std::move(owned));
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
        case kMsgUpdate: {
          const std::unique_ptr<Updater::Message> owned(reinterpret_cast<Updater::Message*>(lParam));
          if (owned) impl->onUpdate(*owned);
          return 0;
        }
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

SyncApp::SyncApp(std::wstring folder, WordStore* words, std::function<void(const mk::Languages&)> onLanguages,
                 std::function<void(mk::PinyinScheme)> onScheme) {
  try {
    impl_ = std::make_unique<Impl>();
    impl_->folder = std::move(folder);
    impl_->settingsPath = joinPath(impl_->folder, L"settings.ini");
    impl_->storePath = joinPath(impl_->folder, L"devices");
    impl_->words = words;
    impl_->onLanguages = std::move(onLanguages);
    impl_->syncWordsOn = impl_->readSyncWordsSetting();
    impl_->syncImagesOn = impl_->readSyncImagesSetting();
    impl_->englishPunctOn.store(impl_->readEnglishPunctSetting());
    impl_->languagesOn = impl_->readLanguagesSetting();
    if (impl_->onLanguages) impl_->onLanguages(impl_->languagesOn);
    impl_->onScheme = std::move(onScheme);
    impl_->schemeOn = impl_->readSchemeSetting();
    if (impl_->onScheme) impl_->onScheme(impl_->schemeOn);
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
    sc.lpfnWndProc = Impl::phrasesProc;
    sc.lpszClassName = kPhrasesClass;
    impl_->phrasesClassRegistered = RegisterClassExW(&sc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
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
  if (impl_->phrasesHwnd != nullptr && IsDialogMessageW(impl_->phrasesHwnd, &msg) != FALSE) return true;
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
    impl_->imageWorker.reset();
    if (impl_->discovery) {
      impl_->discovery->stop();
      impl_->discovery.reset();
    }
    impl_->store.reset();
    impl_->crypto.reset();
    impl_->removeIcon();
    impl_->freePending();
    impl_->updater.reset();
    MSG left;
    while (impl_->hwnd != nullptr && PeekMessageW(&left, impl_->hwnd, kMsgUpdate, kMsgUpdate, PM_REMOVE)) {
      delete reinterpret_cast<Updater::Message*>(left.lParam);
    }
    impl_->closePairWindow();
    impl_->closeSettingsWindow();
    for (HBRUSH brush : {impl_->pageBrush, impl_->surfaceBrush}) {
      if (brush != nullptr) DeleteObject(brush);
    }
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
