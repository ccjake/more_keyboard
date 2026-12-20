#include "ipc.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace mk;
using namespace mk::win;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << "\n";
}

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// A name of its own, so that a server in real use is never touched.
std::wstring testName(const wchar_t* suffix) {
  return L"\\\\.\\pipe\\more_keyboard.test." + std::to_wstring(GetCurrentProcessId()) + L"." + suffix;
}

void load(Engine& e) {
  std::istringstream zh("你好\tni hao\t100\n好\thao\t50\n");
  std::istringstream de("danke\t100\nHaus\t50\n");
  check(e.loadPinyin(zh) && e.loadGerman(de), "engine loads");
}

bool equal(const std::vector<Candidate>& a, const std::vector<Candidate>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].text != b[i].text || a[i].lang != b[i].lang || a[i].consumed != b[i].consumed ||
        a[i].score != b[i].score) {
      return false;
    }
  }
  return true;
}

void protocol() {
  Request q{Lang::German, 45, std::string("h\0ü'", 5)};
  Request back;
  Bytes data = encodeRequest(q);
  check(decodeRequest(data, back) && back.last == q.last && back.limit == 45 && back.input == q.input,
        "request round trip");
  std::vector<Candidate> list{{"你好", Lang::Chinese, 5, -1.5}, {"", Lang::Raw, 0, 0.0},
                              {"Straße", Lang::German, 6, 4000.25}};
  std::vector<Candidate> listBack;
  Bytes answer = encodeResponse(list);
  check(decodeResponse(answer, listBack) && equal(list, listBack), "response round trip");
  check(decodeResponse(encodeResponse({}), listBack) && listBack.empty(), "empty response");

  for (std::size_t n = 0; n < data.size(); ++n) {
    check(!decodeRequest(Bytes(data.begin(), data.begin() + n), back), "truncated request");
  }
  for (std::size_t n = 0; n < answer.size(); ++n) {
    check(!decodeResponse(Bytes(answer.begin(), answer.begin() + n), listBack), "truncated response");
  }
  Bytes longer = data;
  longer.push_back(0);
  check(!decodeRequest(longer, back), "extra byte in request");
  longer = answer;
  longer.push_back(0);
  check(!decodeResponse(longer, listBack), "extra byte in response");
  check(!decodeRequest(answer, back) && !decodeResponse(data, listBack), "kinds are not mixed up");

  q.input = std::string(1025, 'a');
  check(!decodeRequest(encodeRequest(q), back), "input too long");
  q.input = "a";
  q.limit = 101;
  check(!decodeRequest(encodeRequest(q), back), "limit too large");
  q.limit = 1;
  q.last = static_cast<Lang>(77);
  check(!decodeRequest(encodeRequest(q), back), "unknown language");
  list[0].score = std::numeric_limits<double>::quiet_NaN();
  check(!decodeResponse(encodeResponse(list), listBack), "score is not a number");

  std::vector<Candidate> big(50, Candidate{std::string(3000, 'x'), Lang::German, 1, 1.0});
  answer = encodeResponse(big);
  check(answer.size() <= kMaxMessage && decodeResponse(answer, listBack) && !listBack.empty() &&
            listBack.size() < 50, "large response is shortened");

  std::mt19937 rng(5);
  answer = encodeResponse({{"你好", Lang::Chinese, 5, 1.0}, {"Haus", Lang::German, 4, 0.5}});
  for (int i = 0; i < 20000; ++i) {
    Bytes a = data, b = answer;
    a[rng() % a.size()] = static_cast<std::uint8_t>(rng());
    b[rng() % b.size()] = static_cast<std::uint8_t>(rng());
    decodeRequest(a, back);
    if (decodeResponse(b, listBack)) {
      for (const auto& c : listBack) check(std::isfinite(c.score), "accepted score is finite");
    }
  }
}

void roundTrip() {
  const std::wstring name = testName(L"a");
  Engine e, reference;
  load(e);
  load(reference);
  PipeServer server(e, name);
  check(server.start(), "server starts");
  {
    Engine other;
    PipeServer second(other, name);
    check(!second.start(), "second server is refused");
  }
  PipeSource client(name, 2000);
  for (const char* input : {"nihao", "danke", "h", "haus", "nihaodanke"}) {
    for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
      reference.setLastLang(last);
      check(equal(client.query(input, 45, last), reference.query(input, 45)), std::string("same answer: ") + input);
    }
  }
  check(client.query("", 45, Lang::None).empty(), "empty input");

  std::vector<std::thread> pool;
  std::atomic<int> bad{0};
  for (int t = 0; t < 16; ++t) {
    pool.emplace_back([&, t] {
      PipeSource c(name, 5000);
      const char* input = t % 2 ? "nihao" : "danke";
      const char* want = t % 2 ? "你好" : "danke";
      for (int i = 0; i < 200; ++i) {
        auto r = c.query(input, 45, Lang::None);
        if (r.empty() || r[0].text != want) ++bad;
      }
    });
  }
  for (auto& t : pool) t.join();
  check(bad == 0, "16 clients at once, wrong answers: " + std::to_string(bad));

  // Idle and misbehaving connections must not disturb others.
  std::vector<HANDLE> idle;
  for (int i = 0; i < 40; ++i) {
    HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(name.c_str(), 2000)) {
      h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    check(h != INVALID_HANDLE_VALUE, "idle connection");
    if (h == INVALID_HANDLE_VALUE) continue;
    if (i % 2) {
      DWORD n = 0;
      WriteFile(h, "garbage", 7, &n, nullptr);
    }
    idle.push_back(h);
  }
  auto r = client.query("nihao", 45, Lang::None);
  check(!r.empty() && r[0].text == "你好", "works beside idle and broken clients");

  auto t0 = Clock::now();
  server.stop();
  check(msSince(t0) < 2000, "stops promptly with clients connected");
  server.stop();
  for (HANDLE h : idle) CloseHandle(h);
  t0 = Clock::now();
  check(client.query("nihao", 45, Lang::None).empty(), "no answer after stop");
  check(msSince(t0) < 2500, "and no long wait");

  check(server.start(), "server starts again");
  bool back = false;
  for (t0 = Clock::now(); !back && msSince(t0) < 5000; Sleep(50)) {
    back = !client.query("nihao", 45, Lang::None).empty();
  }
  check(back, "client finds the new server by itself");
}

void missingServer() {
  PipeSource client(testName(L"missing"), 100);
  auto t0 = Clock::now();
  check(client.query("a", 9, Lang::None).empty(), "no server, no answer");
  check(msSince(t0) < 1000, "first failure is quick");
  t0 = Clock::now();
  for (int i = 0; i < 100; ++i) client.query("a", 9, Lang::None);
  check(msSince(t0) < 1000, "typing stays fast without a server");
}

// A server that accepts but never answers, and then answers too late.
void silentServer() {
  const std::wstring name = testName(L"silent");
  HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                 PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 1, 65536, 65536, 0, nullptr);
  check(pipe != INVALID_HANDLE_VALUE, "silent pipe");
  if (pipe == INVALID_HANDLE_VALUE) return;
  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  ConnectNamedPipe(pipe, &ov);
  {
    PipeSource client(name, 200);
    auto t0 = Clock::now();
    check(client.query("nihao", 9, Lang::None).empty(), "silent server gives nothing");
    const double ms = msSince(t0);
    check(ms < 1500, "time limit holds, ms: " + std::to_string(ms));
    Bytes late = encodeResponse({{"spät", Lang::German, 5, 1.0}});
    OVERLAPPED w{};
    w.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD n = 0;
    if (!WriteFile(pipe, late.data(), static_cast<DWORD>(late.size()), nullptr, &w) &&
        GetLastError() == ERROR_IO_PENDING) {
      WaitForSingleObject(w.hEvent, 500);
      CancelIoEx(pipe, &w);
      GetOverlappedResult(pipe, &w, &n, TRUE);
    }
    CloseHandle(w.hEvent);
    check(client.query("danke", 9, Lang::None).empty(), "late answer is never used");
  }
  CancelIoEx(pipe, nullptr);
  DWORD n = 0;
  GetOverlappedResult(pipe, &ov, &n, FALSE);
  CloseHandle(pipe);
  CloseHandle(ov.hEvent);
}

}  // namespace

int main() {
  protocol();
  roundTrip();
  missingServer();
  silentServer();
  check(defaultPipeName().rfind(L"\\\\.\\pipe\\more_keyboard.", 0) == 0, "default name");
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
