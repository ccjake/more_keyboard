// Device store, clipboard and connections. Uses 127.0.0.1 only, files in a
// folder of its own, and never the clipboard of the user.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "clipboard.h"
#include "crypto_cng.h"
#include "device_store.h"
#include "sync_node.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace mk::win;
using mk::sync::Bytes;
using mk::sync::Device;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

bool waitFor(const std::function<bool()>& done, int ms = 5000) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() > end) return false;
    Sleep(5);
  }
  return true;
}

std::wstring folder;

std::wstring file(const std::wstring& name) { return folder + L"\\" + name; }

std::string content(const std::wstring& path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

void store(mk::sync::Crypto& c) {
  const std::wstring path = folder + L"\\sub\\devices";
  const std::string idB(32, 'b');
  Bytes key(32);
  for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(i + 'A');
  std::string self;
  {
    DeviceStore s(path, c);
    check(s.ok() && s.self().id.size() == 32 && !s.self().name.empty(), "new identity");
    self = s.self().id;
    check(s.paired().empty() && s.key(idB).empty(), "nothing is paired");
    check(s.add({idB, "Händy"}, key) && s.key(idB) == key, "device is added");
    check(!s.add({"x", "bad"}, key) && !s.add({idB, "bad"}, Bytes(31)) && !s.add({self, "me"}, key), "bad devices");
  }
  {
    DeviceStore s(path, c);
    check(s.ok() && s.self().id == self && s.key(idB) == key && s.paired().size() == 1 &&
              s.paired()[0].name == "Händy", "everything is kept");
    const std::string raw = content(path);
    check(raw.find(std::string(key.begin(), key.end())) == std::string::npos && raw.find(idB) == std::string::npos,
          "nothing readable in the file");
    Bytes other(32, 7);
    check(s.add({idB, "Neu"}, other) && s.paired().size() == 1 && s.key(idB) == other, "entry is replaced");
    check(s.remove(idB) && !s.remove(idB) && s.key(idB).empty(), "device is removed");
    int added = 0;
    for (int i = 0; i < 40; ++i) {
      std::string id(32, '0');
      id[0] = static_cast<char>('a' + i / 10);
      id[1] = static_cast<char>('0' + i % 10);
      added += s.add({id, "n"}, key);
    }
    check(added == 32, "at most 32 devices");
  }
  std::string raw = content(path);
  for (std::size_t at : {std::size_t{0}, raw.size() / 2, raw.size() - 1}) {
    std::string bad = raw;
    bad[at] = static_cast<char>(bad[at] ^ 1);
    std::ofstream(path.c_str(), std::ios::binary) << bad;
    DeviceStore s(path, c);
    check(!s.ok() && !s.add({idB, "x"}, key) && content(path) == bad, "damaged file is refused and kept");
  }
  std::ofstream(path.c_str(), std::ios::binary | std::ios::trunc).close();
  DeviceStore s(path, c);
  check(!s.ok() && content(path).empty(), "empty file is damaged, not missing");
}

struct Side {
  std::unique_ptr<DeviceStore> devices;
  std::unique_ptr<SyncNode> node;
  mutable std::mutex m;
  std::vector<std::string> texts;
  std::map<std::uint64_t, std::string> codes;
  std::map<std::uint64_t, std::vector<bool>> ended;
  std::function<void()> onText;

  Side(mk::sync::Crypto& c, const std::wstring& name) : devices(std::make_unique<DeviceStore>(file(name), c)) {
    SyncCallbacks cb;
    cb.text = [this](const std::string& t) {
      {
        std::lock_guard<std::mutex> l(m);
        texts.push_back(t);
      }
      if (onText) onText();
      else node->localText(t, false);  // as the clipboard does when something is written
    };
    cb.code = [this](std::uint64_t id, const std::string& code, const Device&) {
      std::lock_guard<std::mutex> l(m);
      codes[id] = code;
    };
    cb.pairingEnded = [this](std::uint64_t id, bool ok) {
      std::lock_guard<std::mutex> l(m);
      ended[id].push_back(ok);
    };
    cb.devicesChanged = [] {};
    node = std::make_unique<SyncNode>(c, *devices, cb);
  }
  bool start(std::uint16_t port = 0) { return node->start("127.0.0.1", port); }
  std::string id() const { return devices->self().id; }
  std::size_t textCount() const {
    std::lock_guard<std::mutex> l(m);
    return texts.size();
  }
  std::string lastText() const {
    std::lock_guard<std::mutex> l(m);
    return texts.empty() ? "" : texts.back();
  }
  std::pair<std::uint64_t, std::string> code() const {
    std::lock_guard<std::mutex> l(m);
    if (codes.empty()) return {};
    return {codes.rbegin()->first, codes.rbegin()->second};
  }
  std::vector<bool> result(std::uint64_t id) const {
    std::lock_guard<std::mutex> l(m);
    auto it = ended.find(id);
    return it == ended.end() ? std::vector<bool>{} : it->second;
  }
  bool connectedTo(const Side& other) const {
    const auto c = node->connected();
    return std::count(c.begin(), c.end(), other.id()) == 1;
  }
  void forget() {
    std::lock_guard<std::mutex> l(m);
    codes.clear();
    ended.clear();
    texts.clear();
  }
};

bool pair(Side& a, Side& b, bool answerA, bool answerB) {
  a.forget();
  b.forget();
  b.node->allowPairing(true);
  const std::uint64_t id = a.node->pair("127.0.0.1", b.node->port());
  check(id != 0, "pairing starts");
  check(a.node->pair("127.0.0.1", b.node->port()) == 0, "one pairing at a time");
  if (!waitFor([&] { return a.code().first && b.code().first; })) {
    check(false, "both show a code");
    return false;
  }
  check(a.code().second == b.code().second && a.code().first == id, "same code on both");
  const std::uint64_t other = b.code().first;
  a.node->answer(id, answerA);
  b.node->answer(other, answerB);
  check(waitFor([&] { return !a.result(id).empty() && !b.result(other).empty(); }), "pairing ends on both");
  Sleep(50);
  const bool good = answerA && answerB;
  check(a.result(id) == std::vector<bool>{good} && b.result(other) == std::vector<bool>{good}, "result is reported once");
  return good;
}

SOCKET rawClient(std::uint16_t port) {
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
  if (connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
    closesocket(s);
    return INVALID_SOCKET;
  }
  return s;
}

void nodes(mk::sync::Crypto& c) {
  Side a(c, L"a"), b(c, L"b"), d(c, L"d");
  check(a.start() && b.start() && d.start() && a.node->port() && b.node->port(), "nodes start");
  check(!std::make_unique<Side>(c, L"e")->start(a.node->port()), "port in use");

  const std::uint64_t refused = a.node->pair("127.0.0.1", b.node->port());
  check(refused && waitFor([&] { return a.result(refused) == std::vector<bool>{false}; }) && b.code().first == 0,
        "pairing is off by default");
  pair(a, b, true, false);
  check(a.node->connected().empty() && b.node->connected().empty(), "no connection after a refusal");
  pair(a, b, true, true);
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }), "connected after pairing");

  a.node->localText("Grüße 你好", false);
  check(waitFor([&] { return b.lastText() == "Grüße 你好"; }), "text arrives");
  b.node->localText("zurück", false);
  check(waitFor([&] { return a.lastText() == "zurück"; }), "text arrives in the other direction");
  const std::string big(mk::sync::kMaxText, 'x');
  a.node->localText(big, false);
  check(waitFor([&] { return b.lastText() == big; }), "largest text");
  a.node->localText("geheim", true);
  a.node->localText(big + "x", false);
  Sleep(200);
  check(a.textCount() == 1 && b.textCount() == 2, "no echo, nothing sensitive, nothing too long");

  // A third device, paired with b only.
  pair(d, b, true, true);
  check(waitFor([&] { return d.connectedTo(b) && b.connectedTo(a); }), "two devices at once");
  a.node->localText("nur für b", false);
  check(waitFor([&] { return b.lastText() == "nur für b"; }), "text for b");
  Sleep(200);
  check(d.textCount() == 0, "text is not passed on");
  b.node->localText("für beide", false);
  check(waitFor([&] { return a.lastText() == "für beide" && d.lastText() == "für beide"; }), "text for both");

  // Strangers.
  std::vector<SOCKET> raw;
  for (int i = 0; i < 30; ++i) {
    SOCKET s = rawClient(b.node->port());
    if (s == INVALID_SOCKET) continue;
    if (i % 2) send(s, "\x7F\xFF\xFF\xFFgarbage", 11, 0);
    raw.push_back(s);
  }
  a.node->localText("trotzdem", false);
  check(waitFor([&] { return b.lastText() == "trotzdem"; }), "works beside strangers");
  for (SOCKET s : raw) closesocket(s);

  // b goes away and comes back on another port; both find each other.
  b.node->stop();
  b.node->stop();
  check(waitFor([&] { return a.node->connected().empty(); }), "loss is noticed");
  check(b.start(), "node starts again");
  a.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  b.node->deviceFound(a.id(), "127.0.0.1", a.node->port());
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }), "connected again with the stored key");
  Sleep(3500);
  check(a.connectedTo(b) && b.connectedTo(a) && a.node->connected().size() == 1, "one connection stays");
  a.forget();
  b.forget();
  a.node->localText("wieder da", false);
  check(waitFor([&] { return b.lastText() == "wieder da"; }), "text after the new connection");
  Sleep(100);
  check(b.textCount() == 1, "text arrives once");
  a.node->deviceFound(std::string(32, 'c'), "127.0.0.1", b.node->port());
  a.node->deviceFound("x", "nonsense", 0);

  b.node->unpair(a.id());
  check(waitFor([&] { return !a.connectedTo(b) && !b.connectedTo(a); }), "unpairing closes the connection");
  a.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  Sleep(500);
  check(!a.connectedTo(b) && !b.connectedTo(a), "an unpaired device stays out");

  // Stop while a code is shown.
  a.forget();
  b.forget();
  b.node->allowPairing(true);
  const std::uint64_t open = a.node->pair("127.0.0.1", b.node->port());
  waitFor([&] { return a.code().first && b.code().first; });
  a.node->stop();
  check(a.result(open) == std::vector<bool>{false}, "stop ends the pairing");
  check(waitFor([&] { return b.result(b.code().first) == std::vector<bool>{false}; }), "the other side notices");
  check(a.start(), "start after stop");

  // Stop from a callback.
  pair(a, b, true, true);
  waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); });
  b.onText = [&] { b.node->stop(); };
  a.node->localText("stopp", false);
  check(waitFor([&] { return a.node->connected().empty(); }), "stop inside a callback");
  b.node->stop();
  a.node->stop();
  check(!a.devices->key(b.id()).empty() && a.devices->key(b.id()) == b.devices->key(a.id()), "same stored key");
}

void sensitive() {
  auto test = [](std::map<std::wstring, DWORD> formats) {
    return Clipboard::isSensitive([&](const wchar_t* f) { return formats.count(f) != 0; },
                                  [&](const wchar_t* f) { return formats[f]; });
  };
  check(!test({}) && !test({{L"CanIncludeInClipboardHistory", 1}, {L"CanUploadToCloudClipboard", 1}}), "normal text");
  check(test({{L"ExcludeClipboardContentFromMonitorProcessing", 1}}) && test({{L"CanIncludeInClipboardHistory", 0}}) &&
            test({{L"CanUploadToCloudClipboard", 0}}), "sensitive text");
}

void copyAs(const std::wstring& text, const wchar_t* extra, DWORD value) {
  HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  if (OpenClipboard(w)) {
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    CopyMemory(GlobalLock(g), text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(g);
    SetClipboardData(CF_UNICODETEXT, g);
    if (extra) {
      g = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
      CopyMemory(GlobalLock(g), &value, sizeof(DWORD));
      GlobalUnlock(g);
      SetClipboardData(RegisterClipboardFormatW(extra), g);
    }
    CloseClipboard();
  }
  DestroyWindow(w);
}

// Must run in a window station of its own, which has its own clipboard.
void clipboard() {
  std::vector<ClipboardText> seen;
  Clipboard c([&](const ClipboardText& t) { seen.push_back(t); });
  check(c.ok(), "clipboard is watched");
  auto pump = [&](std::size_t want) {
    return waitFor([&] {
      MSG m;
      while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
      return seen.size() >= want;
    }, 1500);
  };
  copyAs(L"Grüße 你好", nullptr, 0);
  check(pump(1) && seen.back().text == "Grüße 你好" && !seen.back().sensitive, "copied text is seen");
  copyAs(L"geheim", L"CanIncludeInClipboardHistory", 0);
  check(pump(2) && seen.back().text.empty() && seen.back().sensitive, "sensitive text is not read");
  const std::size_t before = seen.size();
  check(c.write("von außen"), "text is written");
  pump(before + 1);
  check(seen.size() == before, "own text is not reported");
  std::wstring now;
  if (OpenClipboard(nullptr)) {
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) now = static_cast<const wchar_t*>(GlobalLock(h));
    CloseClipboard();
  }
  check(now == L"von außen", "written text is there");
  copyAs(L"danach", nullptr, 0);
  check(pump(before + 1) && seen.back().text == "danach", "still watching");
  copyAs(L"danach", nullptr, 0);
  pump(before + 2);
  check(seen.size() == before + 1, "the same text is reported once");
  check(c.write("von außen"), "text is written again");
  copyAs(L"danach", nullptr, 0);
  check(pump(before + 2) && seen.back().text == "danach", "an older text is reported again after another one");
}

bool leaveUserClipboard() {
  HWINSTA own = GetProcessWindowStation();
  HWINSTA station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
  if (!station || station == own || !SetProcessWindowStation(station)) return false;
  HDESK desk = CreateDesktopW(L"mk_test", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (!desk || !SetThreadDesktop(desk)) return false;
  USEROBJECTFLAGS flags{};
  DWORD n = 0;
  // Only the visible station holds the clipboard of the user.
  return GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags), &n) &&
         (flags.dwFlags & WSF_VISIBLE) == 0;
}

}  // namespace

int main() {
  const bool separate = leaveUserClipboard();  // before any window exists
  wchar_t temp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, temp);
  folder = std::wstring(temp) + L"mk_node_test." + std::to_wstring(GetCurrentProcessId());
  if (!CreateDirectoryW(folder.c_str(), nullptr)) return 2;
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 2;
  auto crypto = makeCrypto();
  if (!crypto) return 2;
  store(*crypto);
  nodes(*crypto);
  sensitive();
  if (separate) clipboard();
  else std::cout << "SKIPPED clipboard tests: no window station of its own\n";
  WSACleanup();
  for (const wchar_t* name : {L"a", L"b", L"d", L"e", L"sub\\devices"}) DeleteFileW(file(name).c_str());
  RemoveDirectoryW((folder + L"\\sub").c_str());
  check(RemoveDirectoryW(folder.c_str()) != FALSE, "no files are left behind");
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
