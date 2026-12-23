#include "../../core/tests/make_model.h"
#include "ipc.h"
#include "mk/user_words.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <mutex>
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
        a[i].score != b[i].score || a[i].code != b[i].code) {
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
  std::vector<Candidate> list{{"你好", Lang::Chinese, 5, -1.5, "ni hao"}, {"", Lang::Raw, 0, 0.0, ""},
                              {"Straße", Lang::German, 6, 4000.25, "straße"}};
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

void wordsProtocol() {
  WordsRequest learn{WordsRequest::Kind::Learn, {{Lang::Chinese, "tang ping", "躺平"}, {Lang::German, "grüß", "Grüß"}}};
  WordsRequest back;
  Bytes data = encodeWords(learn);
  check(decodeWords(data, back) && back.kind == learn.kind && back.keys == learn.keys, "learn round trip");
  WordsRequest remove{WordsRequest::Kind::Remove, {{Lang::Chinese, "dan", "单"}}};
  Bytes rdata = encodeWords(remove);
  check(decodeWords(rdata, back) && back.kind == remove.kind && back.keys == remove.keys, "remove round trip");
  WordsRequest pin{WordsRequest::Kind::Pin, {{Lang::German, "=dz", std::string(kMaxPhraseBytes, 'x')}}};
  check(decodeWords(encodeWords(pin), back) && back.kind == pin.kind && back.keys == pin.keys, "pin round trip");
  pin.keys[0].text += "x";
  check(!decodeWords(encodeWords(pin), back), "text of a phrase too long");
  pin.keys = {{Lang::German, "dz", "x"}};
  check(!decodeWords(encodeWords(pin), back), "pin takes a phrase key");
  for (std::size_t n = 0; n < data.size(); ++n) {
    check(!decodeWords(Bytes(data.begin(), data.begin() + n), back), "truncated words request");
  }
  Request q;
  check(!decodeRequest(data, q) && !decodeWords(encodeRequest(Request{Lang::None, 9, "a"}), back),
        "query and words are not mixed up");
  check(!decodeWords(encodeWords({WordsRequest::Kind::Remove, {}}), back) &&
            !decodeWords(encodeWords({WordsRequest::Kind::Remove, {{Lang::Chinese, "a", "a"}, {Lang::Chinese, "b", "b"}}}),
                         back) &&
            !decodeWords(encodeWords({WordsRequest::Kind::Learn, {}}), back) &&
            !decodeWords(encodeWords({WordsRequest::Kind::Learn, {{Lang::Raw, "a", "a"}}}), back),
        "remove takes one key, learn at least one, no raw");
}

void wordsThroughThePipe() {
  const std::wstring name = testName(L"w");
  Engine e;
  load(e);
  std::vector<WordKey> learned;
  std::vector<WordKey> removed;
  std::mutex m;
  WordsHandler handler;
  handler.learn = [&](const std::vector<WordKey>& keys) {
    std::lock_guard<std::mutex> l(m);
    learned.insert(learned.end(), keys.begin(), keys.end());
    return true;
  };
  handler.remove = [&](const WordKey& key) {
    std::lock_guard<std::mutex> l(m);
    removed.push_back(key);
    return key.text != "nein";
  };
  std::vector<WordKey> pinned;
  handler.pin = [&](const WordKey& key) {
    std::lock_guard<std::mutex> l(m);
    pinned.push_back(key);
    return true;
  };
  PipeServer server(e, name, handler);
  check(server.start(), "server with words starts");
  PipeSource client(name, 2000);
  auto r = client.query("nihao", 9, Lang::None);
  check(!r.empty() && r[0].code == "ni hao", "candidates carry their code");
  client.learn({{Lang::Chinese, "tang ping", "躺平"}});
  check(client.remove({Lang::Chinese, "dan", "单"}), "remove answers true");
  check(!client.remove({Lang::Chinese, "nein", "nein"}), "remove answers false");
  check(client.pin(UserWords::phraseKey("dan", "单")), "pin answers true");
  check(!client.pin({Lang::Chinese, "dan", "单"}), "pin refuses a word key");
  for (int i = 0; i < 100; ++i) {
    {
      std::lock_guard<std::mutex> l(m);
      if (!learned.empty()) break;
    }
    Sleep(20);
  }
  std::lock_guard<std::mutex> l(m);
  check(learned.size() == 1 && learned[0].text == "躺平" && learned[0].code == "tang ping", "learn reaches the server");
  check(removed.size() == 2 && removed[0].text == "单", "remove reaches the server");
  check(pinned.size() == 1 && pinned[0].code == "=dan", "pin reaches the server");
  PipeSource none(testName(L"nothing"), 100);
  none.learn({{Lang::Chinese, "a", "a"}});
  check(!none.remove({Lang::Chinese, "a", "a"}), "no server: nothing removed, no hang");
}

void settingsThroughThePipe() {
  Request q;
  q.limit = 9;
  q.input = "nihao";
  const Bytes s = encodeSettingsRequest();
  Request r;
  WordsRequest w;
  check(decodeSettingsRequest(s), "settings round trip");
  check(!decodeRequest(s, r) && !decodeWords(s, w), "settings is not a query or a word");
  check(!decodeSettingsRequest(encodeRequest(q)) && !decodeSettingsRequest({}), "a query is not settings");
  Bytes longer = s;
  longer.push_back(0);
  Bytes shorter(s.begin(), s.end() - 1);
  check(!decodeSettingsRequest(longer) && !decodeSettingsRequest(shorter), "settings is strict");

  const std::wstring name = testName(L"s");
  Engine e;
  load(e);
  std::atomic<int> opened{0};
  PipeServer server(e, name, {}, [&] {
    ++opened;
    return true;
  });
  check(server.start(), "server with settings starts");
  PipeSource client(name, 2000);
  check(client.openSettings(), "settings answers true");
  check(opened == 1, "settings reach the server");
  check(!client.query("nihao", 9, Lang::None).empty(), "queries go on after settings");
  check(client.openSettings() && opened == 2, "settings twice");

  const std::wstring plainName = testName(L"s2");
  Engine e2;
  load(e2);
  PipeServer plain(e2, plainName);
  check(plain.start(), "server without settings starts");
  PipeSource c2(plainName, 2000);
  check(!c2.openSettings(), "no settings handler: false");
  check(!c2.query("nihao", 9, Lang::None).empty(), "connection survives a refused settings request");

  PipeSource none(testName(L"nothing2"), 100);
  const ULONGLONG t = GetTickCount64();
  check(!none.openSettings() && GetTickCount64() - t < 1500, "no server: false, no hang");
}

void prefsThroughThePipe() {
  const Bytes q = encodePrefsRequest();
  Request r;
  check(decodePrefsRequest(q) && !decodeSettingsRequest(q) && !decodeRequest(q, r), "prefs request is its own kind");
  check(!decodePrefsRequest(encodeSettingsRequest()) && !decodePrefsRequest({}), "settings is not prefs");
  for (bool on : {false, true}) {
    Prefs in;
    in.englishPunct = on;
    Prefs out;
    out.englishPunct = !on;
    check(decodePrefs(encodePrefs(in), out) && out.englishPunct == on, "prefs round trip");
  }
  Bytes bad = encodePrefs(Prefs{});
  bad.push_back(0);
  Prefs ignored;
  check(!decodePrefs(bad, ignored) && !decodePrefs(encodePrefsRequest(), ignored), "prefs answer is strict");

  const std::wstring name = testName(L"p");
  Engine e;
  load(e);
  std::atomic<bool> english{true};
  PipeServer server(e, name, {}, {}, [&] {
    Prefs p;
    p.englishPunct = english.load();
    return p;
  });
  check(server.start(), "server with prefs starts");
  PipeSource client(name, 2000);
  Prefs got;
  check(client.prefs(got) && got.englishPunct, "prefs arrive");
  english = false;
  check(client.prefs(got) && !got.englishPunct, "prefs change");
  check(!client.query("nihao", 9, Lang::None).empty(), "queries go on after prefs");

  const std::wstring plainName = testName(L"p2");
  Engine e2;
  load(e2);
  PipeServer plain(e2, plainName);
  check(plain.start(), "server without prefs starts");
  PipeSource c2(plainName, 2000);
  got.englishPunct = true;
  check(c2.prefs(got) && !got.englishPunct, "no prefs handler: defaults");
  PipeSource none(testName(L"nothing3"), 100);
  check(!none.prefs(got), "no server: false");
}

void previousWordThroughThePipe() {
  Request q{Lang::Chinese, 9, "geichu", "问题"};
  Bytes data = encodeRequest(q);
  Request back;
  check(decodeRequest(data, back) && back.previous == "问题" && back.input == "geichu" &&
            back.last == Lang::Chinese && back.limit == 9,
        "previous word round trip");
  bool cut = false;
  for (std::size_t n = 0; n < data.size(); ++n) cut |= decodeRequest(Bytes(data.begin(), data.begin() + n), back);
  check(!cut, "truncated request with a previous word");
  Bytes longer = data;
  longer.push_back(0);
  check(!decodeRequest(longer, back), "extra byte after the previous word");
  q.previous = std::string(65, 'x');
  check(decodeRequest(encodeRequest(q), back) && back.previous.empty(), "a previous word over 64 bytes is dropped");

  // Input methods still running with the old DLL send the old request.
  Request old{Lang::German, 7, "haus", "ignored"};
  back = Request{};
  check(decodeRequest(encodeOldRequest(old), back) && back.input == "haus" && back.limit == 7 &&
            back.last == Lang::German && back.previous.empty(),
        "the old request still decodes, without a previous word");

  const std::wstring name = testName(L"previous");
  Engine e, reference;
  for (Engine* x : {&e, &reference}) {
    std::istringstream zh("给出\tgei chu\t100\n给处\tgei chu\t90\n问题\twen ti\t100\n衣服\tyi fu\t100\n");
    std::istringstream model(makeModel({{{"衣服", "给处"}, 0.5}}));
    check(x->loadPinyin(zh) && x->loadLanguageModel(model), "engine with a language model loads");
  }
  PipeServer server(e, name);
  check(server.start(), "server starts");
  PipeSource client(name, 2000);
  const Context after{Lang::Chinese, "衣服"};
  auto r = client.query("geichu", 9, after);
  check(!r.empty() && r[0].text == "给处", "the previous word reaches the engine");
  check(equal(r, reference.query("geichu", 9, after)), "same answer as the engine itself");
  r = client.query("geichu", 9, Lang::Chinese);
  check(!r.empty() && r[0].text == "给出", "without a previous word as before");
  server.stop();
}

void englishThroughThePipe() {
  Request q{Lang::English, 9, "don't", ""};
  q.knowsEnglish = true;
  Request back;
  check(decodeRequest(encodeRequest(q), back) && back.knowsEnglish && back.last == Lang::English && back.input == "don't",
        "a client that knows English");
  q.knowsEnglish = false;
  check(!decodeRequest(encodeRequest(q), back), "English from a client that does not know it");
  q.last = Lang::German;
  check(decodeRequest(encodeRequest(q), back) && !back.knowsEnglish, "the request of the last versions");
  check(decodeRequest(encodeOldRequest(q), back) && !back.knowsEnglish, "the oldest request");

  const std::wstring name = testName(L"english");
  Engine e;
  std::istringstream zh("你好\tni hao\t100\n"), de("Haus\t50\n"), en("house\t50\n");
  check(e.loadPinyin(zh) && e.loadGerman(de) && e.loadEnglish(en), "engine with English loads");
  e.setLanguages({true, true, true});
  PipeServer server(e, name);
  check(server.start(), "server starts");
  PipeSource client(name, 2000);
  auto r = client.query("house", 9, Lang::English);
  check(!r.empty() && r[0].text == "house" && r[0].lang == Lang::English, "English arrives");

  // A program that still runs the old DLL.
  HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  DWORD mode = PIPE_READMODE_MESSAGE, n = 0;
  Bytes answer(kMaxMessage);
  const Bytes old = encodeRequest(Request{Lang::None, 9, "house", ""});
  std::vector<Candidate> list;
  const bool sent = pipe != INVALID_HANDLE_VALUE && SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) &&
                    TransactNamedPipe(pipe, const_cast<std::uint8_t*>(old.data()), static_cast<DWORD>(old.size()),
                                      answer.data(), static_cast<DWORD>(answer.size()), &n, nullptr);
  answer.resize(n);
  check(sent && decodeResponse(answer, list) && !list.empty() && list[0].text == "house" && list[0].lang == Lang::German,
        "an old client gets English words as German ones");
  if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
  server.stop();
}

void textBeforeThroughThePipe() {
  Request q{Lang::English, 9, "man", "问题"};
  q.knowsEnglish = true;
  q.before = "das Haus 你 ";
  const Bytes data = encodeRequest(q);
  Request back;
  check(decodeRequest(data, back) && back.before == q.before && back.previous == "问题" && back.input == "man" &&
            back.knowsEnglish && back.last == Lang::English,
        "text before: round trip");
  bool cut = false;
  for (std::size_t n = 0; n < data.size(); ++n) cut |= decodeRequest(Bytes(data.begin(), data.begin() + n), back);
  Bytes longer = data;
  longer.push_back(0);
  check(!cut && !decodeRequest(longer, back), "text before: strict");
  q.before = std::string(kMaxBefore + 1, 'x');
  check(decodeRequest(encodeRequest(q), back) && back.before.empty(), "a text that is too long is dropped");

  const std::wstring name = testName(L"before");
  Engine e;
  std::istringstream zh("慢\tman\t100\n去\tqu\t100\n"), de("man\t100\nHaus\t100\n");
  check(e.loadPinyin(zh) && e.loadGerman(de), "engine loads");
  {
    PipeServer server(e, name);
    check(server.start(), "server starts");
    PipeSource client(name, 2000);
    Context c;
    c.before = "Haus ";
    auto r = client.query("man", 9, c);
    check(!r.empty() && r[0].text == "man", "German text before reaches the engine");
    c.before = "去去";
    r = client.query("man", 9, c);
    check(!r.empty() && r[0].text == "慢", "Chinese text before reaches the engine");
    server.stop();
  }

  // A server of an older version hangs up on the new request: asked again the old way.
  const std::wstring oldName = testName(L"oldserver");
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread old([&] {
    auto open = [&] {
      return CreateNamedPipeW(oldName.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 2, 65536,
                              65536, 0, nullptr);
    };
    HANDLE pipe = open();
    SetEvent(ready);
    for (int turn = 0; turn < 2; ++turn) {
      if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) break;
      Bytes in(kMaxMessage);
      DWORD n = 0;
      if (ReadFile(pipe, in.data(), static_cast<DWORD>(in.size()), &n, nullptr) && n > 6 && in[6] <= 9) {
        const Bytes out = encodeResponse({{"alt", Lang::German, 3, 1.0}});
        WriteFile(pipe, out.data(), static_cast<DWORD>(out.size()), &n, nullptr);
        FlushFileBuffers(pipe);
      }
      HANDLE next = turn == 0 ? open() : INVALID_HANDLE_VALUE;  // exists before the client comes back
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      pipe = next;
    }
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
  });
  WaitForSingleObject(ready, 5000);
  PipeSource client(oldName, 2000);
  Context c;
  c.before = "Haus ";
  const auto r = client.query("man", 9, c);
  check(!r.empty() && r[0].text == "alt", "an older server still answers");
  old.join();
  CloseHandle(ready);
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
    check(client.query("nihao", 9, Lang::None).empty() && !client.answered(), "silent server gives nothing");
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
  wordsProtocol();
  wordsThroughThePipe();
  settingsThroughThePipe();
  prefsThroughThePipe();
  previousWordThroughThePipe();
  englishThroughThePipe();
  textBeforeThroughThePipe();
  check(defaultPipeName().rfind(L"\\\\.\\pipe\\more_keyboard.", 0) == 0, "default name");
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
