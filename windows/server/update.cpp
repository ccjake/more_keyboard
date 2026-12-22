#include "update.h"

#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace mk::win {
namespace {

constexpr wchar_t kLatest[] = L"https://api.github.com/repos/ccjake/more_keyboard/releases/latest";
constexpr std::string_view kDownloads = "https://github.com/ccjake/more_keyboard/releases/download/";
constexpr std::uint64_t kMaxPackage = 300u << 20;
constexpr std::size_t kMaxAnswer = 4u << 20;

// Just enough JSON to walk through GitHub's answer.
class Json {
 public:
  explicit Json(std::string_view text) : text_(text) {}
  bool failed() const { return failed_; }

  bool take(char c) {
    space();
    if (at_ >= text_.size() || text_[at_] != c) return false;
    ++at_;
    return true;
  }

  // Calls `member` for each member of an object; it must read the value.
  template <class F>
  void object(F member) {
    if (!enter('{')) return;
    if (!take('}')) {
      do {
        const std::string name = string();
        if (!take(':')) failed_ = true;
        if (failed_) break;
        member(name);
      } while (!failed_ && take(','));
      if (!take('}')) failed_ = true;
    }
    --depth_;
  }

  template <class F>
  void array(F element) {
    if (!enter('[')) return;
    if (!take(']')) {
      do element();
      while (!failed_ && take(','));
      if (!take(']')) failed_ = true;
    }
    --depth_;
  }

  std::string string() {
    std::string out;
    if (!take('"')) return fail(out);
    while (at_ < text_.size()) {
      const char c = text_[at_++];
      if (c == '"') return out;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (at_ >= text_.size()) break;
      const char e = text_[at_++];
      if (e == 'u') {  // only in texts that are not used
        if (text_.size() - at_ < 4) break;
        at_ += 4;
        out.push_back('?');
      } else {
        out.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e);
      }
    }
    return fail(out);
  }

  std::string scalar() {  // a string, or the letters of a number, true, false or null
    space();
    if (at_ < text_.size() && text_[at_] == '"') return string();
    const std::size_t from = at_;
    while (at_ < text_.size() && std::string_view(",]} \t\r\n").find(text_[at_]) == std::string_view::npos) ++at_;
    std::string out(text_.substr(from, at_ - from));
    return out.empty() ? fail(out) : out;
  }

  void skip() {
    space();
    const char c = at_ < text_.size() ? text_[at_] : '\0';
    if (c == '{') object([&](const std::string&) { skip(); });
    else if (c == '[') array([&] { skip(); });
    else scalar();
  }

 private:
  void space() {
    while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) ++at_;
  }
  bool enter(char c) {
    if (depth_ >= 32 || !take(c)) {
      failed_ = true;
      return false;
    }
    ++depth_;
    return true;
  }
  std::string fail(const std::string& out) {
    failed_ = true;
    return out;
  }

  std::string_view text_;
  std::size_t at_ = 0;
  int depth_ = 0;
  bool failed_ = false;
};

std::optional<std::array<unsigned, 3>> parseVersion(std::string_view text) {
  std::array<unsigned, 3> out{};
  for (std::size_t i = 0; i < 3; ++i) {
    std::size_t digits = 0;
    while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9') {
      out[i] = out[i] * 10 + static_cast<unsigned>(text[digits++] - '0');
      if (digits > 6) return std::nullopt;
    }
    if (digits == 0) return std::nullopt;
    text.remove_prefix(digits);
    if (i < 2) {
      if (text.empty() || text.front() != '.') return std::nullopt;
      text.remove_prefix(1);
    }
  }
  if (!text.empty()) return std::nullopt;
  return out;
}

struct Handle {
  HINTERNET h = nullptr;
  explicit Handle(HINTERNET handle) : h(handle) {}
  ~Handle() {
    if (h != nullptr) WinHttpCloseHandle(h);
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
};

// GET over https. `data` gets the pieces and returns false to stop.
bool fetch(const std::wstring& url, const std::function<bool(const char*, DWORD)>& data) {
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  wchar_t host[256] = {}, path[2048] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = 256;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 2048;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
  // GitHub requires a name of the program. Redirects never leave https.
  const Handle session(WinHttpOpen(L"more_keyboard", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, 0));
  if (session.h == nullptr) return false;
  WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 30000);
  const Handle connection(WinHttpConnect(session.h, host, parts.nPort, 0));
  if (connection.h == nullptr) return false;
  const Handle request(WinHttpOpenRequest(connection.h, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
  if (request.h == nullptr ||
      !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.h, nullptr)) {
    return false;
  }
  DWORD status = 0, size = sizeof(status);
  if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                           &status, &size, WINHTTP_NO_HEADER_INDEX) ||
      status != 200) {
    return false;
  }
  std::vector<char> buffer(1 << 16);
  for (;;) {
    DWORD read = 0;
    if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) return false;
    if (read == 0) return true;
    if (!data(buffer.data(), read)) return false;
  }
}

class Sha256 {
 public:
  Sha256() { ok_ = BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0) == 0; }
  ~Sha256() {
    if (hash_ != nullptr) BCryptDestroyHash(hash_);
  }
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;
  void add(const char* data, DWORD size) {
    ok_ = ok_ && BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(data)), size, 0) == 0;
  }
  std::string hex() {
    UCHAR digest[32] = {};
    if (!ok_ || BCryptFinishHash(hash_, digest, sizeof(digest), 0) != 0) return {};
    std::string out;
    for (UCHAR b : digest) {
      out.push_back("0123456789abcdef"[b >> 4]);
      out.push_back("0123456789abcdef"[b & 15]);
    }
    return out;
  }

 private:
  BCRYPT_HASH_HANDLE hash_ = nullptr;
  bool ok_ = false;
};

// tar.exe is part of Windows and also unpacks zip files. It refuses paths that lead outside.
bool unpack(const std::filesystem::path& zip, const std::filesystem::path& folder) {
  wchar_t system[MAX_PATH] = {};
  const UINT n = GetSystemDirectoryW(system, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return false;
  const std::wstring tar = std::wstring(system) + L"\\tar.exe";
  std::wstring command = L"\"" + tar + L"\" -xf \"" + zip.wstring() + L"\" -C \"" + folder.wstring() + L"\"";
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(tar.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start,
                      &process)) {
    return false;
  }
  DWORD code = 1;
  if (WaitForSingleObject(process.hProcess, 120000) != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1);
  else GetExitCodeProcess(process.hProcess, &code);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return code == 0;
}

}  // namespace

bool parseRelease(std::string_view json, Release& out) {
  struct Asset {
    std::string name, url, digest, size;
  };
  std::string tag;
  std::vector<Asset> assets;
  Json in(json);
  in.object([&](const std::string& name) {
    if (name == "tag_name") {
      tag = in.scalar();
    } else if (name == "assets") {
      in.array([&] {
        Asset a;
        in.object([&](const std::string& key) {
          if (key == "name") a.name = in.scalar();
          else if (key == "browser_download_url") a.url = in.scalar();
          else if (key == "digest") a.digest = in.scalar();
          else if (key == "size") a.size = in.scalar();
          else in.skip();
        });
        assets.push_back(std::move(a));
      });
    } else {
      in.skip();
    }
  });
  if (in.failed() || tag.empty() || tag.front() != 'v') return false;
  Release r;
  r.version = tag.substr(1);
  if (!parseVersion(r.version)) return false;
  const std::string file = "more_keyboard-windows-x64-" + r.version + ".zip";
  constexpr std::string_view kSha = "sha256:";
  for (const Asset& a : assets) {
    if (a.name != file || a.url != std::string(kDownloads) + tag + "/" + file) continue;
    if (a.digest.size() != kSha.size() + 64 || a.digest.compare(0, kSha.size(), kSha) != 0) return false;
    r.sha256 = a.digest.substr(kSha.size());
    if (r.sha256.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    if (a.size.empty() || a.size.size() > 9 || a.size.find_first_not_of("0123456789") != std::string::npos) return false;
    r.size = std::stoull(a.size);
    if (r.size == 0 || r.size > kMaxPackage) return false;
    r.url = a.url;
    out = std::move(r);
    return true;
  }
  return false;
}

bool isNewer(std::string_view version, std::string_view than) {
  const auto a = parseVersion(version), b = parseVersion(than);
  return a && (!b || *a > *b);
}

struct Updater::State {
  std::mutex mutex;
  HWND hwnd = nullptr;
  UINT message = 0;
  std::atomic<bool> stopped{false};

  void post(Message m) {
    std::lock_guard<std::mutex> lock(mutex);
    if (hwnd == nullptr) return;
    auto owned = std::make_unique<Message>(std::move(m));
    if (PostMessageW(hwnd, message, 0, reinterpret_cast<LPARAM>(owned.get()))) owned.release();
  }
};

Updater::Updater(HWND hwnd, UINT message, std::string currentVersion)
    : state_(std::make_shared<State>()), current_(std::move(currentVersion)) {
  state_->hwnd = hwnd;
  state_->message = message;
}

Updater::~Updater() {
  state_->stopped = true;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->hwnd = nullptr;
}

void Updater::check() {
  std::thread([state = state_, current = current_] {
    Message m;
    try {
      std::string answer;
      const bool ok = fetch(kLatest, [&](const char* data, DWORD size) {
        answer.append(data, size);
        return !state->stopped && answer.size() <= kMaxAnswer;
      });
      if (ok && parseRelease(answer, m.release)) {
        m.event = isNewer(m.release.version, current) ? Event::Available : Event::UpToDate;
      }
      state->post(std::move(m));
    } catch (...) {
    }
  }).detach();
}

void Updater::download(const Release& release, const std::wstring& folder) {
  std::thread([state = state_, release, folder] {
    Message m;
    m.event = Event::DownloadFailed;
    m.release = release;
    try {
      namespace fs = std::filesystem;
      std::error_code ec;
      fs::remove_all(folder, ec);
      fs::create_directories(folder, ec);
      const fs::path zip = fs::path(folder) / L"package.zip";
      Sha256 hash;
      std::uint64_t done = 0;
      bool ok = false;
      {
        std::ofstream out(zip, std::ios::binary);
        int shown = 0;
        ok = out && fetch(std::wstring(release.url.begin(), release.url.end()), [&](const char* data, DWORD size) {
          out.write(data, size);
          hash.add(data, size);
          done += size;
          const int percent = static_cast<int>(done * 100 / release.size);
          if (percent > shown && percent <= 100) {
            shown = percent;
            Message p;
            p.event = Event::Progress;
            p.release = release;
            p.percent = percent;
            state->post(std::move(p));
          }
          return !state->stopped && out && done <= release.size;
        });
        out.close();
        ok = ok && out;
      }
      const fs::path installer = fs::path(folder) / L"more_keyboard" / L"install.cmd";
      if (ok && done == release.size && hash.hex() == release.sha256 && unpack(zip, folder) &&
          fs::is_regular_file(installer, ec)) {
        m.event = Event::Ready;
        m.installer = installer.wstring();
      }
      fs::remove(zip, ec);
    } catch (...) {
    }
    try {
      state->post(std::move(m));
    } catch (...) {
    }
  }).detach();
}

}  // namespace mk::win
