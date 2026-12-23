#include "ipc.h"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace mk::win {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::chrono::milliseconds kReconnectAfter{100};

constexpr DWORD kClientPipeAccess = FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES |
                                    FILE_WRITE_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE;

DWORD remainingMs(Clock::time_point deadline) {
  const auto now = Clock::now();
  if (now >= deadline) return 0;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
  if (ms <= 0) return 0;
  const long long cap = static_cast<long long>((std::numeric_limits<DWORD>::max)() - 1);
  if (ms > cap) return static_cast<DWORD>(cap);
  return static_cast<DWORD>(ms);
}

bool waitOverlapped(HANDLE pipe, OVERLAPPED& ov, DWORD timeoutMs, DWORD& transferred) {
  const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
  if (wait != WAIT_OBJECT_0) {
    CancelIoEx(pipe, &ov);
    GetOverlappedResult(pipe, &ov, &transferred, TRUE);
    return false;
  }
  return GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
}

bool writeAll(HANDLE pipe, HANDLE event, const Bytes& data, Clock::time_point deadline) {
  OVERLAPPED ov{};
  ov.hEvent = event;
  ResetEvent(event);
  DWORD transferred = 0;
  const BOOL ok = WriteFile(pipe, data.data(), static_cast<DWORD>(data.size()), nullptr, &ov);
  if (!ok && GetLastError() != ERROR_IO_PENDING) return false;
  if (!waitOverlapped(pipe, ov, remainingMs(deadline), transferred)) return false;
  return transferred == data.size();
}

bool readMessage(HANDLE pipe, HANDLE event, Bytes& data, Clock::time_point deadline) {
  data.assign(kMaxMessage, 0);
  OVERLAPPED ov{};
  ov.hEvent = event;
  ResetEvent(event);
  DWORD transferred = 0;
  const BOOL ok = ReadFile(pipe, data.data(), static_cast<DWORD>(data.size()), nullptr, &ov);
  if (!ok) {
    const DWORD err = GetLastError();
    if (err != ERROR_IO_PENDING && err != ERROR_MORE_DATA) {
      data.clear();
      return false;
    }
  }
  if (!waitOverlapped(pipe, ov, remainingMs(deadline), transferred)) {
    data.clear();
    return false;
  }
  if (transferred == 0 || transferred > kMaxMessage) {
    data.clear();
    return false;
  }
  data.resize(transferred);
  return true;
}

bool sameLogonSession(HANDLE pipe) {
  // Asks the pipe, not the process: a sandboxed app may not query the server process.
  ULONG serverSession = 0;
  DWORD clientSession = 0;
  if (!GetNamedPipeServerSessionId(pipe, &serverSession)) return false;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &clientSession)) return false;
  return serverSession == clientSession;
}

}  // namespace

struct PipeSource::Impl {
  std::wstring name;
  std::uint32_t timeoutMs = 100;
  HANDLE pipe = INVALID_HANDLE_VALUE;
  HANDLE event = nullptr;
  Clock::time_point retryAfter{};
  bool answered = true;
  std::mutex mu;

  Impl(std::wstring pipeName, std::uint32_t timeout)
      : name(std::move(pipeName)), timeoutMs(timeout) {
    event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  }

  ~Impl() {
    closePipe();
    if (event) CloseHandle(event);
  }

  void closePipe() {
    if (pipe != INVALID_HANDLE_VALUE) {
      CancelIoEx(pipe, nullptr);
      CloseHandle(pipe);
      pipe = INVALID_HANDLE_VALUE;
    }
  }

  bool connected() const { return pipe != INVALID_HANDLE_VALUE; }

  bool connect(Clock::time_point deadline) {
    if (Clock::now() < retryAfter) return false;
    if (!event) {
      retryAfter = Clock::now() + kReconnectAfter;
      return false;
    }

    for (;;) {
      HANDLE h = CreateFileW(name.c_str(), kClientPipeAccess, 0, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                             nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (!SetNamedPipeHandleState(h, &mode, nullptr, nullptr) || !sameLogonSession(h)) {
          CloseHandle(h);
          retryAfter = Clock::now() + kReconnectAfter;
          return false;
        }
        pipe = h;
        return true;
      }

      const DWORD err = GetLastError();
      if (err != ERROR_PIPE_BUSY) {
        retryAfter = Clock::now() + kReconnectAfter;
        return false;
      }
      const DWORD waitMs = remainingMs(deadline);
      if (waitMs == 0 || !WaitNamedPipeW(name.c_str(), waitMs)) {
        retryAfter = Clock::now() + kReconnectAfter;
        return false;
      }
    }
  }

  bool transact(const Bytes& request, Bytes& response, Clock::time_point deadline) {
    if (!writeAll(pipe, event, request, deadline)) return false;
    return readMessage(pipe, event, response, deadline);
  }

  bool transactQuery(const Bytes& request, std::vector<Candidate>& out, Clock::time_point deadline) {
    Bytes response;
    if (!transact(request, response, deadline)) return false;
    return decodeResponse(response, out);
  }

  bool transactWords(const Bytes& request, bool& ok, Clock::time_point deadline) {
    Bytes response;
    if (!transact(request, response, deadline)) return false;
    return decodeWordsResult(response, ok);
  }

  bool sendWords(const WordsRequest& req, bool& ok) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    const Bytes encoded = encodeWords(req);
    WordsRequest decoded;
    if (!decodeWords(encoded, decoded)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!connected()) {
        if (!connect(deadline)) return false;
      }
      if (transactWords(encoded, ok, deadline)) return true;
      closePipe();
      if (attempt == 0 && remainingMs(deadline) > 0) continue;
      return false;
    }
    return false;
  }

  bool sendSettings(bool& ok) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    const Bytes encoded = encodeSettingsRequest();
    if (!decodeSettingsRequest(encoded)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!connected()) {
        if (!connect(deadline)) return false;
      }
      if (transactWords(encoded, ok, deadline)) return true;
      closePipe();
      if (attempt == 0 && remainingMs(deadline) > 0) continue;
      return false;
    }
    return false;
  }

  bool transactPrefs(const Bytes& request, Prefs& out, Clock::time_point deadline) {
    Bytes response;
    if (!transact(request, response, deadline)) return false;
    return decodePrefs(response, out);
  }

  bool sendPrefs(Prefs& out) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    const Bytes encoded = encodePrefsRequest();
    if (!decodePrefsRequest(encoded)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!connected()) {
        if (!connect(deadline)) return false;
      }
      Prefs parsed;
      if (transactPrefs(encoded, parsed, deadline)) {
        out = parsed;
        return true;
      }
      closePipe();
      if (attempt == 0 && remainingMs(deadline) > 0) continue;
      return false;
    }
    return false;
  }
};

PipeSource::PipeSource(std::wstring pipeName, std::uint32_t timeoutMs)
    : impl_(std::make_unique<Impl>(std::move(pipeName), timeoutMs)) {}

PipeSource::~PipeSource() = default;

std::vector<Candidate> PipeSource::query(std::string_view input, std::size_t limit, Lang last) {
  return query(input, limit, Context{last, std::string(), std::string()});
}

std::vector<Candidate> PipeSource::query(std::string_view input, std::size_t limit, const Context& context) {
  try {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->answered = false;
    const auto deadline = Clock::now() + std::chrono::milliseconds(impl_->timeoutMs);
    Request req;
    req.last = context.last;
    req.previous = context.previous;
    req.before = context.before;
    req.limit = limit > 100 ? 100u : static_cast<std::uint32_t>(limit);
    req.knowsEnglish = true;
    if (!input.empty()) req.input.assign(input.data(), input.size());
    if (req.input.size() > 1024) return {};
    Bytes encoded = encodeRequest(req);

    for (int attempt = 0; attempt < 2; ++attempt) {
      if (attempt == 1 && !req.before.empty()) {
        // A server older than this DLL hangs up on requests with the text before the input.
        req.before.clear();
        encoded = encodeRequest(req);
      }
      if (!impl_->connected()) {
        if (!impl_->connect(deadline)) return {};
      }
      std::vector<Candidate> result;
      if (impl_->transactQuery(encoded, result, deadline)) {
        impl_->answered = true;
        return result;
      }
      impl_->closePipe();
      if (attempt == 0 && remainingMs(deadline) > 0) continue;
      return {};
    }
    return {};
  } catch (...) {
    if (impl_) impl_->closePipe();
    return {};
  }
}

bool PipeSource::answered() const {
  if (!impl_) return false;
  std::lock_guard<std::mutex> lock(impl_->mu);
  return impl_->answered;
}

void PipeSource::learn(const std::vector<WordKey>& keys) {
  try {
    if (!impl_ || keys.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::size_t at = 0;
    while (at < keys.size()) {
      WordsRequest req;
      req.kind = WordsRequest::Kind::Learn;
      const std::size_t n = keys.size() - at > 64 ? 64 : keys.size() - at;
      req.keys.assign(keys.begin() + static_cast<std::ptrdiff_t>(at),
                      keys.begin() + static_cast<std::ptrdiff_t>(at + n));
      bool ok = false;
      if (!impl_->sendWords(req, ok)) return;
      at += n;
    }
  } catch (...) {
    if (impl_) impl_->closePipe();
  }
}

bool PipeSource::remove(const WordKey& key) {
  try {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    WordsRequest req;
    req.kind = WordsRequest::Kind::Remove;
    req.keys.push_back(key);
    bool ok = false;
    if (!impl_->sendWords(req, ok)) return false;
    return ok;
  } catch (...) {
    if (impl_) impl_->closePipe();
    return false;
  }
}

bool PipeSource::pin(const WordKey& key) {
  try {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    WordsRequest req;
    req.kind = WordsRequest::Kind::Pin;
    req.keys.push_back(key);
    bool ok = false;
    if (!impl_->sendWords(req, ok)) return false;
    return ok;
  } catch (...) {
    if (impl_) impl_->closePipe();
    return false;
  }
}

bool PipeSource::openSettings() {
  try {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    bool ok = false;
    if (!impl_->sendSettings(ok)) return false;
    return ok;
  } catch (...) {
    if (impl_) impl_->closePipe();
    return false;
  }
}

bool PipeSource::prefs(Prefs& out) {
  try {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    Prefs got;
    if (!impl_->sendPrefs(got)) return false;
    out = got;
    return true;
  } catch (...) {
    if (impl_) impl_->closePipe();
    return false;
  }
}

}  // namespace mk::win
