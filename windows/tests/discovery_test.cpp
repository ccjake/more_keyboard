// What other devices announce is checked here. Nothing is sent to the network:
// start() is only called with the argument --network.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>

#include "discovery.h"
#include "mk/sync.h"

#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <vector>

using mk::win::Discovery;
using mk::win::FoundDevice;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

constexpr std::uint32_t ip(unsigned a, unsigned b, unsigned c, unsigned d) {
  return (a << 24) | (b << 16) | (c << 8) | d;
}

const std::wstring kId(32, L'a');
const std::uint32_t kHome = ip(192, 168, 1, 20);

bool usable(const std::wstring& id, std::uint32_t address, std::uint16_t port = 5000) {
  FoundDevice d;
  return Discovery::parse(id, L"Handy", address, port, d);
}

std::string nameOf(const std::wstring& name) {
  FoundDevice d;
  return Discovery::parse(kId, name, kHome, 5000, d) ? d.name : "(refused)";
}

int threadsNow() {
  HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  int n = 0;
  for (BOOL ok = Thread32First(all, &entry); ok; ok = Thread32Next(all, &entry)) {
    if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++n;
  }
  CloseHandle(all);
  return n;
}

// Two devices with random ids and neutral names find each other. By hand only:
// the local network sees them for some seconds.
void network() {
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return check(false, "winsock");
  std::set<std::string> own;
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo* list = nullptr;
  if (getaddrinfo("", nullptr, &hints, &list) == 0) {
    for (addrinfo* a = list; a; a = a->ai_next) {
      char text[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr, text, sizeof(text));
      own.insert(text);
    }
    freeaddrinfo(list);
  }
  LARGE_INTEGER seed;
  QueryPerformanceCounter(&seed);
  const std::string digits = std::to_string(1000000000ull + seed.QuadPart % 1000000000ull);
  const std::string idA = digits + std::string(22, 'a'), idB = digits + std::string(22, 'b');
  std::mutex m;
  std::vector<FoundDevice> atA, atB;
  auto count = [&](std::vector<FoundDevice>& list2, const std::string& id) {
    std::lock_guard<std::mutex> l(m);
    int n = 0;
    for (const auto& f : list2) n += f.id == id;
    return n;
  };
  auto wait = [](const std::function<bool()>& done, ULONGLONG ms) {
    const ULONGLONG begin = GetTickCount64();
    while (!done() && GetTickCount64() - begin < ms) Sleep(20);
    std::cout << "  after " << GetTickCount64() - begin << " ms\n";
    return done();
  };
  auto timed = [](const char* what, const std::function<void()>& run) {
    const ULONGLONG begin = GetTickCount64();
    run();
    std::cout << "  " << what << ": " << GetTickCount64() - begin << " ms\n";
  };
  Discovery a([&](const FoundDevice& f) { std::lock_guard<std::mutex> l(m); atA.push_back(f); });
  Discovery b([&](const FoundDevice& f) { std::lock_guard<std::mutex> l(m); atB.push_back(f); });
  check(a.start(idA, "test a", 40001) && b.start(idB, "test b", 40002), "start");
  check(wait([&] { return count(atA, idB) && count(atB, idA); }, 15000), "both are found");
  check(count(atA, idA) == 0 && count(atB, idB) == 0, "own device is not reported");
  {
    std::lock_guard<std::mutex> l(m);
    for (const auto& f : atA) {
      if (f.id != idB) continue;
      check(f.name == "test b" && f.port == 40002, "name and port");
      check(own.count(f.address) == 1, "address of this computer");
    }
  }
  const int before = count(atA, idB);
  a.refresh();
  check(wait([&] { return count(atA, idB) > before; }, 15000), "reported again after refresh");
  timed("stop", [&] { b.stop(); });
  Sleep(1500);
  const int then = count(atA, idB);
  a.refresh();
  Sleep(4000);
  std::cout << "  reports after the other one left: " << count(atA, idB) - then << "\n";
  check(b.start(idB, "test b2", 40003), "start again");
  check(wait([&] {
    std::lock_guard<std::mutex> l(m);
    for (const auto& f : atA) if (f.id == idB && f.port == 40003 && f.name == "test b2") return true;
    return false;
  }, 15000), "found again with the new port");
  for (int i = 0; i < 20; ++i) {  // mk_server searches again every minute, for weeks
    a.refresh();
    Sleep(700);
  }
  Sleep(1000);
  const int threads = threadsNow();
  std::cout << "  threads after 20 searches: " << threads << "\n";
  check(threads < 100, "searching again leaves no threads behind");
  timed("stop", [&] { a.stop(); });
  timed("stop", [&] { b.stop(); });
  WSACleanup();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--network") {
    network();
    std::cout << checks - failures << "/" << checks << " checks passed\n";
    return failures == 0 ? 0 : 1;
  }
  FoundDevice d;
  check(Discovery::parse(L"0123456789abcdef0123456789abcdef", L"Jürgens 手机", kHome, 5000, d) &&
            d.id == "0123456789abcdef0123456789abcdef" && d.name == "Jürgens 手机" &&
            d.address == "192.168.1.20" && d.port == 5000, "usable device");

  check(!usable(L"", kHome) && !usable(std::wstring(31, L'a'), kHome) && !usable(std::wstring(33, L'a'), kHome),
        "length of the id");
  check(!usable(std::wstring(32, L'A'), kHome) && !usable(std::wstring(32, L'g'), kHome) &&
            !usable(std::wstring(31, L'a') + L'\x0161', kHome) && !usable(std::wstring(31, L'a') + L'\0', kHome),
        "characters of the id");
  check(!usable(kId, kHome, 0) && usable(kId, kHome, 65535), "port");

  for (std::uint32_t good : {ip(10, 0, 0, 1), ip(10, 255, 255, 254), ip(172, 16, 0, 1), ip(172, 31, 255, 254),
                             ip(192, 168, 0, 1), ip(169, 254, 3, 4)}) {
    check(usable(kId, good), "address in the local network");
  }
  for (std::uint32_t bad : {ip(0, 0, 0, 0), ip(8, 8, 8, 8), ip(9, 255, 255, 255), ip(11, 0, 0, 1), ip(127, 0, 0, 1),
                            ip(172, 15, 255, 255), ip(172, 32, 0, 1), ip(192, 167, 1, 1), ip(192, 169, 1, 1),
                            ip(169, 253, 1, 1), ip(224, 0, 0, 251), ip(255, 255, 255, 255)}) {
    check(!usable(kId, bad), "address outside");
  }

  check(nameOf(L"a\r\nb\tc\x7F") == "abc", "control characters are removed");
  const std::string cut = nameOf(std::wstring(500, L'手'));
  check(cut.size() == mk::sync::kMaxName / 3 * 3 && cut.substr(cut.size() - 3) == "手", "cut between characters");
  std::wstring smile;
  for (int i = 0; i < 200; ++i) smile += L"\xD83D\xDE00";
  check(nameOf(smile).size() == mk::sync::kMaxName / 4 * 4, "cut between surrogate pairs");
  const std::string broken = nameOf(L"a\xD83D");  // half a character: any answer but invalid UTF-8
  check(broken.find("\xED\xA0") == std::string::npos, "half a surrogate pair");

  int found = 0;
  {
    Discovery unused([&](const FoundDevice&) { ++found; });
    unused.refresh();
    unused.stop();
    unused.stop();
  }
  check(found == 0, "unused object");

  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
