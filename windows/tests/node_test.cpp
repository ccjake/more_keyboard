// Device store, clipboard and connections. Uses 127.0.0.1 only, files in a
// folder of its own, and never the clipboard of the user.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dpapi.h>
#include <objbase.h>

#include "clipboard.h"
#include "crypto_cng.h"
#include "device_store.h"
#include "image_codec.h"
#include "mk/image_transfer.h"
#include "sync_node.h"
#include "word_store.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
  mk::sync::Group b = *mk::sync::Group::create(c, {std::string(32, 'b'), "Händy"});
  const std::string idB = b.self().device.id;
  const auto kind = mk::sync::KeyKind::Identity;
  mk::sync::Self self;
  {
    DeviceStore s(path, c);
    check(s.ok() && s.self().device.id.size() == 32 && !s.self().device.name.empty() && s.self().identity.size() == 65,
          "new identity");
    self = s.self();
    check(s.members().empty() && !s.isMember(idB) && s.key(idB, kind).empty(), "no members");
    check(s.joined(b.self().device, b.self().identity) && s.joined(b.self().device, b.self().identity) && s.isMember(idB),
          "device joins, also twice");
    b.joined(self.device, self.identity);
    check(s.key(idB, kind).size() == 32 && s.key(idB, kind) == b.key(c, self.device.id, kind) && s.keyKind(idB) == kind,
          "same key on both sides");
    check(!s.joined({"x", "bad"}, b.self().identity) && !s.joined(b.self().device, Bytes(64)) &&
              !s.joined(self.device, self.identity), "bad devices");
  }
  {
    DeviceStore s(path, c);
    check(s.ok() && s.self().device.id == self.device.id && s.self().identity == self.identity && s.members().size() == 1 &&
              s.members()[0].name == "Händy" && s.key(idB, kind) == b.key(c, self.device.id, kind), "everything is kept");
    const std::string raw = content(path);
    check(raw.find(idB) == std::string::npos && raw.find("mk") == std::string::npos, "nothing readable in the file");
    mk::sync::Group d = *mk::sync::Group::create(c, {std::string(32, 'd'), "D"});
    b.joined(d.self().device, d.self().identity);
    check(s.merge(idB, b.list()).changed && s.members().size() == 2 && s.list() == b.list(), "list of another member");
    check(!s.merge(idB, Bytes(5)).valid && !s.merge(std::string(32, 'e'), b.list()).valid, "bad lists");
    check(s.remove(idB) && !s.remove(idB) && !s.isMember(idB), "device is removed");
  }
  {
    DeviceStore s(path, c);
    check(s.members().size() == 1 && !s.isMember(idB) && !s.leave().empty() && s.members().empty() && s.leave().empty(),
          "leaving");
  }
  {
    DeviceStore s(path, c);
    check(s.ok() && s.members().empty() && s.joined(b.self().device, b.self().identity), "left for good, but can join again");
    // While the file cannot be written, nothing changes.
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const Bytes before = s.list();
    check(!s.remove(idB) && s.leave().empty() && s.isMember(idB) && s.list() == before, "file cannot be written");
    CloseHandle(h);
  }
  std::string raw = content(path);
  for (std::size_t at : {std::size_t{0}, raw.size() / 2, raw.size() - 1}) {
    std::string bad = raw;
    bad[at] = static_cast<char>(bad[at] ^ 1);
    std::ofstream(path.c_str(), std::ios::binary) << bad;
    DeviceStore s(path, c);
    check(!s.ok() && !s.joined(b.self().device, b.self().identity) && content(path) == bad, "damaged file is refused and kept");
  }
  std::ofstream(path.c_str(), std::ios::binary | std::ios::trunc).close();
  DeviceStore s(path, c);
  check(!s.ok() && content(path).empty(), "empty file is damaged, not missing");
}

struct Side {
  std::unique_ptr<DeviceStore> devices;
  std::unique_ptr<WordStore> words;
  std::unique_ptr<SyncNode> node;
  mutable std::mutex m;
  std::vector<std::string> texts;
  std::vector<Bytes> images;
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
    cb.image = [this](Bytes image) {
      std::lock_guard<std::mutex> l(m);
      images.push_back(std::move(image));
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
    words = std::make_unique<WordStore>(file(name + L".words"), devices->self().device.id, c);
    node = std::make_unique<SyncNode>(c, *devices, cb, words.get());
  }
  bool start(std::uint16_t port = 0) { return node->start("127.0.0.1", port); }
  std::string id() const { return devices->self().device.id; }
  std::size_t textCount() const {
    std::lock_guard<std::mutex> l(m);
    return texts.size();
  }
  std::size_t imageCount() const {
    std::lock_guard<std::mutex> l(m);
    return images.size();
  }
  bool lastImageIs(const Bytes& image) const {
    std::lock_guard<std::mutex> l(m);
    return !images.empty() && images.back() == image;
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

// The way to a node through a network that can go dead: nothing arrives any more, and
// neither side is told, as when a phone leaves the WLAN. For one connection.
class DeadEnd {
 public:
  explicit DeadEnd(std::uint16_t to) : to_(to) {
    listen_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &at.sin_addr);
    int len = sizeof(at);
    bind(listen_, reinterpret_cast<sockaddr*>(&at), sizeof(at));
    listen(listen_, 1);
    getsockname(listen_, reinterpret_cast<sockaddr*>(&at), &len);
    port = ntohs(at.sin_port);
    thread_ = std::thread([this] { run(); });
  }
  ~DeadEnd() {
    end_ = true;
    thread_.join();
    closesocket(listen_);
  }
  std::uint16_t port = 0;
  std::atomic<bool> dead{false};

 private:
  static bool readable(SOCKET s) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval wait{0, 5000};
    return select(0, &set, nullptr, nullptr, &wait) == 1;
  }
  void run() {
    while (!end_ && !readable(listen_)) {
    }
    if (end_) return;
    SOCKET ends[2] = {accept(listen_, nullptr, nullptr), rawClient(to_)};
    bool open = true;
    while (!end_) {
      for (int i = 0; i < 2; ++i) {
        if (!open || dead || !readable(ends[i])) continue;
        char buf[4096];
        const int n = recv(ends[i], buf, sizeof(buf), 0);
        if (dead) break;  // it went dead while we waited
        if (n > 0) send(ends[1 - i], buf, n, 0);
        else open = false;
      }
      if (!open || dead) Sleep(5);
    }
    for (SOCKET s : ends) closesocket(s);
  }
  std::uint16_t to_;
  SOCKET listen_ = INVALID_SOCKET;
  std::atomic<bool> end_{false};
  std::thread thread_;
};

// A file as it was written before there were groups.
void writeOld(const std::wstring& path, char self, const std::vector<std::pair<char, int>>& peers) {
  std::string plain = std::string(1, 32) + std::string(32, self) + std::string("\x03\0Alt", 5) +
                      static_cast<char>(peers.size());
  for (const auto& [id, key] : peers) {
    plain += std::string(1, 32) + std::string(32, id) + std::string("\x03\0Alt", 5) + std::string(1, 32) +
             std::string(32, static_cast<char>(key));
  }
  DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data())}, out{};
  check(CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) != FALSE, "old file");
  std::string data("MKDS\x01\0\0\0", 8);
  data.append(reinterpret_cast<const char*>(&out.cbData), 4);
  data.append(reinterpret_cast<const char*>(out.pbData), out.cbData);
  LocalFree(out.pbData);
  std::ofstream(path.c_str(), std::ios::binary) << data;
}

// After the update, devices that were paired one by one find each other and become a group.
void update(mk::sync::Crypto& c) {
  writeOld(file(L"f"), 'a', {{'b', 1}});
  writeOld(file(L"g"), 'b', {{'a', 1}, {'d', 2}});
  writeOld(file(L"h"), 'd', {{'b', 2}});
  Side a(c, L"f"), b(c, L"g"), d(c, L"h");
  check(a.devices->ok() && b.devices->members().size() == 2 && a.id() == std::string(32, 'a'), "old files are read");
  check(a.start() && b.start() && d.start(), "start after the update");
  for (Side* from : {&a, &b, &d}) {
    for (Side* to : {&a, &b, &d}) {
      if (from != to) from->node->deviceFound(to->id(), "127.0.0.1", to->node->port());
    }
  }
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(d) && a.connectedTo(d) && d.connectedTo(a); }, 10000),
        "old pairs become a group without a new code");
  check(waitFor([&] { return a.devices->list() == b.devices->list() && b.devices->list() == d.devices->list(); }),
        "the same list after the update");
  const auto kind = mk::sync::KeyKind::Old;
  check(waitFor([&] { return a.devices->key(b.id(), kind).empty() && b.devices->key(a.id(), kind).empty(); }),
        "old keys are given up");
  a.node->localText("nach dem Update", false);
  check(waitFor([&] { return b.lastText() == "nach dem Update" && d.lastText() == "nach dem Update"; }),
        "text after the update");
  const DeviceStore again(file(L"f"), c);
  check(again.ok() && again.list() == a.devices->list(), "converted file is read again");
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

  // A third device joins at b. Found before, a connects to it by itself.
  a.node->deviceFound(d.id(), "127.0.0.1", d.node->port());
  d.node->deviceFound(a.id(), "127.0.0.1", a.node->port());
  Sleep(100);
  check(!a.connectedTo(d), "not a member yet");
  pair(d, b, true, true);
  check(waitFor([&] { return a.connectedTo(d) && d.connectedTo(a) && b.connectedTo(d) && b.connectedTo(a); }, 8000),
        "all three are connected after one pairing");
  check(a.devices->list() == b.devices->list() && b.devices->list() == d.devices->list(), "same list everywhere");
  for (Side* from : {&a, &b, &d}) {
    for (Side* side : {&a, &b, &d}) side->forget();
    const std::string text = "von " + from->id();
    from->node->localText(text, false);
    check(waitFor([&] {
            return (from == &a || a.lastText() == text) && (from == &b || b.lastText() == text) &&
                   (from == &d || d.lastText() == text);
          }), "one copy reaches all");
    Sleep(150);
    check(a.textCount() + b.textCount() + d.textCount() == 2, "and only once");
  }
  a.forget();
  d.forget();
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
  d.node->stop();
  b.node->stop();
  b.node->stop();
  check(waitFor([&] { return a.node->connected().empty(); }), "loss is noticed");
  b.forget();
  a.node->localText("verpasst", false);  // b gets it when it is back
  check(b.start(), "node starts again");
  a.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  b.node->deviceFound(a.id(), "127.0.0.1", a.node->port());
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }), "connected again with the stored key");
  Sleep(3500);
  check(a.connectedTo(b) && b.connectedTo(a) && a.node->connected().size() == 1, "one connection stays");
  check(b.lastText() == "verpasst" && b.textCount() == 1, "a copy made while b was away arrives once");
  a.forget();
  b.forget();
  a.node->localText("wieder da", false);
  check(waitFor([&] { return b.lastText() == "wieder da"; }), "text after the new connection");
  Sleep(100);
  check(b.textCount() == 1, "text arrives once");

  // The network of b goes dead and a does not know yet. The copy goes nowhere.
  b.node->stop();
  waitFor([&] { return a.node->connected().empty(); });
  check(b.start(), "node starts once more");
  {
    DeadEnd way(b.node->port());
    a.node->deviceFound(b.id(), "127.0.0.1", way.port);
    check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }, 8000), "connected through the other way");
    Sleep(200);
    b.forget();
    way.dead = true;
    a.node->localText("ins Leere", false);
    Sleep(300);
    check(a.connectedTo(b) && b.textCount() == 0, "a believes b is still there");
    b.node->stop();
    check(b.start(), "b is back");
    b.node->deviceFound(a.id(), "127.0.0.1", a.node->port());
    check(waitFor([&] { return b.lastText() == "ins Leere"; }, 8000), "the lost copy is sent again");
    Sleep(200);
    check(b.textCount() == 1 && a.connectedTo(b), "and only once");
  }
  a.node->deviceFound(std::string(32, 'c'), "127.0.0.1", b.node->port());
  a.node->deviceFound("x", "nonsense", 0);

  // Removed while d is away. d learns of it from b.
  b.node->remove(a.id());
  check(waitFor([&] { return !a.connectedTo(b) && !b.connectedTo(a); }), "removing closes the connection");
  check(waitFor([&] { return a.devices->members().empty(); }), "the removed device learns of it");
  a.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  Sleep(500);
  check(!a.connectedTo(b) && !b.connectedTo(a), "a removed device stays out");
  check(d.devices->isMember(a.id()) && d.start(), "d does not know yet");
  d.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  b.node->deviceFound(d.id(), "127.0.0.1", d.node->port());
  check(waitFor([&] { return d.connectedTo(b) && !d.devices->isMember(a.id()); }, 8000), "d is told later");
  a.node->deviceFound(d.id(), "127.0.0.1", d.node->port());
  d.node->deviceFound(a.id(), "127.0.0.1", a.node->port());

  pair(a, d, true, true);  // the other member than before
  check(waitFor([&] { return a.connectedTo(b) && a.connectedTo(d) && b.connectedTo(d); }, 8000), "back in the group");
  d.node->leave();
  check(waitFor([&] { return !a.devices->isMember(d.id()) && !b.devices->isMember(d.id()) && d.devices->members().empty(); }),
        "one device leaves, all know");
  check(waitFor([&] { return d.node->connected().empty() && a.node->connected().size() == 1; }) && a.connectedTo(b),
        "the others stay connected");
  a.forget();
  a.node->localText("ohne d", false);
  check(waitFor([&] { return b.lastText() == "ohne d"; }) && d.lastText() != "ohne d", "no text for a device that left");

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
  const auto kind = mk::sync::KeyKind::Identity;
  check(!a.devices->key(b.id(), kind).empty() && a.devices->key(b.id(), kind) == b.devices->key(a.id(), kind), "same key");
}

Bytes picture(std::size_t size, std::uint8_t fill) {
  Bytes out(size);
  std::uint32_t r = fill;
  for (auto& b : out) b = static_cast<std::uint8_t>((r = r * 1664525u + 1013904223u) >> 24);
  const std::uint8_t head[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::copy(std::begin(head), std::end(head), out.begin());
  return out;
}

void images(mk::sync::Crypto& c) {
  auto share = [](const Bytes& b) { return std::make_shared<const Bytes>(b); };
  Side a(c, L"ia"), b(c, L"ib");
  check(a.start() && b.start(), "image nodes start");
  if (!pair(a, b, true, true)) return;
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }), "image nodes connect");
  const Bytes big = picture(mk::sync::kMaxImage, 1);
  const auto begin = std::chrono::steady_clock::now();
  a.node->localImage(share(big));
  check(waitFor([&] { return b.lastImageIs(big); }, 20000), "largest image");
  std::cout << "10 MB on this computer: "
            << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count() << " ms\n";
  b.node->localImage(share(picture(500, 2)));
  check(waitFor([&] { return a.lastImageIs(picture(500, 2)); }), "image in the other direction");
  a.node->localImage(share(picture(500, 2)));  // as if the clipboard reported it
  a.node->localImage(share(Bytes(100, 1)));
  Sleep(200);
  check(a.imageCount() == 1 && b.imageCount() == 1, "no echo, nothing that is not an image");
  a.node->localImage(share(big));
  a.node->localText("neuer", false);
  check(waitFor([&] { return b.lastText() == "neuer"; }), "a text right after an image");
  a.node->localText("zuletzt", false);
  check(waitFor([&] { return b.lastText() == "zuletzt"; }), "and one more");
  a.node->syncImages(false);
  const std::size_t before = b.imageCount();
  a.node->localImage(share(picture(600, 3)));
  b.node->localImage(share(picture(600, 4)));
  Sleep(300);
  check(b.imageCount() == before && a.imageCount() == 1, "switched off: no image goes out or comes in");
  a.node->syncImages(true);
  // Copied while b is away.
  b.node->stop();
  check(waitFor([&] { return a.node->connected().empty(); }), "b is away");
  a.node->localImage(share(picture(700000, 5)));
  check(b.start(), "b starts again");
  a.node->deviceFound(b.id(), "127.0.0.1", b.node->port());
  b.node->deviceFound(a.id(), "127.0.0.1", a.node->port());
  check(waitFor([&] { return b.lastImageIs(picture(700000, 5)); }, 8000), "a missed image arrives later");
  a.node->stop();
  b.node->stop();
}

Bytes makeDib(LONG w, LONG h) {
  BITMAPINFOHEADER head{};
  head.biSize = sizeof(head);
  head.biWidth = w;
  head.biHeight = h;
  head.biPlanes = 1;
  head.biBitCount = 32;
  Bytes out(sizeof(head) + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  CopyMemory(out.data(), &head, sizeof(head));
  for (std::size_t i = sizeof(head); i < out.size(); ++i) out[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(i * 7);
  return out;
}

void codec() {
  const Bytes dib = makeDib(37, 21);
  Bytes png, back, jpeg;
  check(encodeDib(dib.data(), dib.size(), mk::sync::kMaxImage, png) && mk::sync::usableImage(png) && png[0] == 0x89, "DIB to PNG");
  check(decodeToDib(png, back) && back.size() == dib.size() && std::equal(dib.begin() + 40, dib.end(), back.begin() + 40),
        "PNG to the same DIB");
  Bytes noise = makeDib(400, 300);
  std::uint32_t r = 1;
  for (std::size_t i = 40; i < noise.size(); ++i) noise[i] = static_cast<std::uint8_t>((r = r * 1664525u + 1013904223u) >> 24);
  check(encodeDib(noise.data(), noise.size(), 340000, jpeg) && jpeg[0] == 0xFF, "JPEG when the PNG is too long");
  // The same JPEG with EXIF data that says: turn right by 90 degrees.
  const std::uint8_t exif[] = {0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
                               0, 1, 1, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0, 0, 0, 0};
  jpeg.insert(jpeg.begin() + 2, std::begin(exif), std::end(exif));
  BITMAPINFOHEADER head{};
  const bool turned = decodeToDib(jpeg, back);
  if (turned) CopyMemory(&head, back.data(), sizeof(head));
  check(turned && head.biWidth == 300 && head.biHeight == 400, "a photo is turned as its EXIF data says");
  for (std::size_t size : {std::size_t{0}, std::size_t{39}, std::size_t{40}}) {
    check(!encodeDib(dib.data(), size, mk::sync::kMaxImage, png), "broken DIB");
  }
  check(!decodeToDib(picture(5000, 9), back) && !decodeToDib({}, back), "broken image");
}

bool hasWord(const WordStore& w, const std::string& text) {
  auto t = w.liveTexts();
  return std::find(t.begin(), t.end(), text) != t.end();
}

void words(mk::sync::Crypto& c) {
  Side a(c, L"wa"), b(c, L"wb");
  check(a.start() && b.start(), "word nodes start");
  if (!pair(a, b, true, true)) return;
  check(waitFor([&] { return a.connectedTo(b) && b.connectedTo(a); }), "word nodes connect");
  const mk::WordKey tangping{mk::Lang::Chinese, "tang ping", "躺平"};
  check(a.words->learn({tangping}), "learn");
  a.node->wordsChanged();
  check(waitFor([&] { return hasWord(*b.words, "躺平"); }), "word reaches b");
  check(b.words->remove(tangping), "remove");
  b.node->wordsChanged();
  check(waitFor([&] { return !hasWord(*a.words, "躺平") && a.words->removed(tangping); }), "removal reaches a");
  {
    a.words->flush();
    WordStore again(file(L"wa.words"), a.id(), c);
    check(again.removed(tangping), "kept in the file");
    const std::string raw = content(file(L"wa.words"));
    check(raw.find("tang ping") == std::string::npos, "nothing readable in the file");
  }
  check(a.words->addPhrase(mk::UserWords::phraseKey("dz", "上海市")), "phrase");
  a.node->wordsChanged();
  check(waitFor([&] { return b.words->phrases().size() == 1 && b.words->phrases()[0].text == "上海市"; }), "phrase reaches b");
  check(!hasWord(*b.words, "上海市"), "not as a learned word");
  a.node->syncWords(false);
  a.words->learn({{mk::Lang::German, "privatwort", "Privatwort"}});
  a.node->wordsChanged();
  Sleep(800);
  check(!hasWord(*b.words, "Privatwort"), "switched off: nothing goes out");
  a.node->syncWords(true);
  check(waitFor([&] { return hasWord(*b.words, "Privatwort"); }), "switched on again");
  {  // what was learned last is written when the store goes away
    const mk::WordKey last{mk::Lang::German, "zuletzt", "Zuletzt"};
    { WordStore w(file(L"we.words"), std::string(32, 'e'), c); check(w.learn({last}) && hasWord(w, "Zuletzt"), "counts at once"); }
    WordStore again(file(L"we.words"), std::string(32, 'e'), c);
    check(hasWord(again, "Zuletzt"), "written at the end");
  }
  // A damaged file starts empty and is kept aside.
  a.node->stop();
  b.node->stop();
  std::ofstream(file(L"wc.words").c_str(), std::ios::binary) << "kaputt";
  WordStore d(file(L"wc.words"), std::string(32, 'c'), c);
  check(d.liveTexts().empty() && GetFileAttributesW(file(L"wc.words.damaged").c_str()) != INVALID_FILE_ATTRIBUTES,
        "damaged words file");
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

void copyDib(const Bytes& dib) {
  HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  if (OpenClipboard(w)) {
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, dib.size());
    CopyMemory(GlobalLock(g), dib.data(), dib.size());
    GlobalUnlock(g);
    SetClipboardData(CF_DIB, g);
    CloseClipboard();
  }
  DestroyWindow(w);
}

void clipboardImages() {
  std::vector<ClipboardText> seen;
  Clipboard c([&](const ClipboardText& t) { seen.push_back(t); });
  auto pump = [&](std::size_t want) {
    return waitFor([&] {
      MSG m;
      while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
      return seen.size() >= want;
    }, 1000);
  };
  const Bytes dib = makeDib(20, 10);
  copyDib(dib);
  check(pump(1) && seen.back().image.empty() && seen.back().text.empty(), "images are not read at first");
  c.readImages(true);
  copyDib(dib);
  check(pump(2) && seen.back().dib && seen.back().image == dib, "copied image is seen");
  copyDib(dib);
  pump(3);
  check(seen.size() == 2, "the same image is reported once");
  Bytes png, back;
  check(encodeDib(dib.data(), dib.size(), mk::sync::kMaxImage, png) && decodeToDib(png, back), "convert");
  check(c.writeImage(png, back), "image is written");
  pump(3);
  check(seen.size() == 2, "own image is not reported");
  bool there = false;
  if (OpenClipboard(nullptr)) {
    HANDLE h = GetClipboardData(RegisterClipboardFormatW(L"PNG"));
    there = h != nullptr && GlobalSize(h) == png.size() && GetClipboardData(CF_BITMAP) != nullptr;
    CloseClipboard();
  }
  check(there, "PNG and bitmap are there");
  copyAs(L"danach", nullptr, 0);
  check(pump(3) && seen.back().text == "danach" && seen.back().image.empty(), "text after an image");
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
  update(*crypto);
  words(*crypto);
  images(*crypto);
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  codec();
  sensitive();
  if (separate) {
    clipboard();
    clipboardImages();
  } else std::cout << "SKIPPED clipboard tests: no window station of its own\n";
  WSACleanup();
  for (const wchar_t* name : {L"a", L"b", L"d", L"e", L"f", L"g", L"h", L"sub\\devices", L"wa", L"wb", L"wa.words",
                              L"wb.words", L"wc.words", L"wc.words.damaged", L"wa.words.tmp", L"wb.words.tmp", L"we.words",
                              L"ia", L"ib", L"ia.words", L"ib.words", L"ia.words.tmp", L"ib.words.tmp"}) {
    DeleteFileW(file(name).c_str());
  }
  RemoveDirectoryW((folder + L"\\sub").c_str());
  check(RemoveDirectoryW(folder.c_str()) != FALSE, "no files are left behind");
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
