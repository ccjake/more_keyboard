#include "word_store.h"

#include <windows.h>
#include <wincrypt.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mk::win {
namespace {

constexpr DWORD kMaxFileBytes = 8 * 1024 * 1024;

void wipeBytes(Bytes& data) {
  if (!data.empty()) SecureZeroMemory(data.data(), data.size());
  data.clear();
}

std::wstring parentFolder(const std::wstring& file) {
  const std::size_t slash = file.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return {};
  if (slash == 0) return file.substr(0, 1);
  return file.substr(0, slash);
}

bool ensureFolder(const std::wstring& file) {
  const std::wstring folder = parentFolder(file);
  if (folder.empty()) return true;
  const DWORD attr = GetFileAttributesW(folder.c_str());
  if (attr != INVALID_FILE_ATTRIBUTES) {
    return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
  }
  if (CreateDirectoryW(folder.c_str(), nullptr) != FALSE) return true;
  return GetLastError() == ERROR_ALREADY_EXISTS;
}

enum class FileState { Missing, Unreadable, Readable };

FileState readFile(const std::wstring& path, Bytes& out) {
  out.clear();
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return FileState::Missing;
    return FileState::Unreadable;
  }
  LARGE_INTEGER size{};
  if (GetFileSizeEx(h, &size) == FALSE || size.QuadPart < 0 ||
      size.QuadPart > static_cast<LONGLONG>(kMaxFileBytes)) {
    CloseHandle(h);
    return FileState::Unreadable;
  }
  out.resize(static_cast<std::size_t>(size.QuadPart));
  DWORD got = 0;
  const BOOL ok = out.empty() ? TRUE : ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr);
  CloseHandle(h);
  if (ok == FALSE || got != out.size()) {
    wipeBytes(out);
    return FileState::Unreadable;
  }
  return FileState::Readable;
}

bool writeThrough(const std::wstring& path, const Bytes& data) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const BOOL ok =
      data.empty() ? TRUE : WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
  const BOOL flushed = FlushFileBuffers(h);
  CloseHandle(h);
  return ok != FALSE && flushed != FALSE && written == data.size();
}

bool protect(const Bytes& plain, Bytes& blob) {
  blob.clear();
  DATA_BLOB in{};
  in.pbData = plain.empty() ? nullptr : const_cast<BYTE*>(plain.data());
  in.cbData = static_cast<DWORD>(plain.size());
  DATA_BLOB out{};
  if (CryptProtectData(&in, L"mk-user-words", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) ==
      FALSE) {
    return false;
  }
  if (out.pbData == nullptr) return false;
  blob.assign(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return true;
}

bool unprotect(const Bytes& blob, Bytes& plain) {
  plain.clear();
  if (blob.empty()) return false;
  DATA_BLOB in{};
  in.pbData = const_cast<BYTE*>(blob.data());
  in.cbData = static_cast<DWORD>(blob.size());
  DATA_BLOB out{};
  if (CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) == FALSE) {
    return false;
  }
  if (out.pbData == nullptr) return false;
  plain.assign(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return true;
}

void keepDamaged(const std::wstring& path) {
  const std::wstring damaged = path + L".damaged";
  MoveFileExW(path.c_str(), damaged.c_str(), MOVEFILE_REPLACE_EXISTING);
}

}  // namespace

WordStore::WordStore(std::wstring path, std::string selfId, mk::sync::Crypto& crypto)
    : path_(std::move(path)), selfId_(std::move(selfId)), crypto_(crypto), words_(selfId_) {
  (void)crypto_;
  load();
  saver_ = std::thread([this] { saveLoop(); });
}

WordStore::~WordStore() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
  }
  saveCv_.notify_all();
  if (saver_.joinable()) saver_.join();
}

void WordStore::load() {
  try {
    Bytes raw;
    const FileState state = readFile(path_, raw);
    if (state == FileState::Missing) {
      wipeBytes(raw);
      return;
    }
    if (state != FileState::Readable) {
      wipeBytes(raw);
      keepDamaged(path_);
      words_ = UserWords(selfId_);
      return;
    }
    Bytes plain;
    const bool opened = unprotect(raw, plain);
    wipeBytes(raw);
    if (!opened) {
      wipeBytes(plain);
      keepDamaged(path_);
      words_ = UserWords(selfId_);
      return;
    }
    auto loaded = UserWords::load(selfId_, plain);
    wipeBytes(plain);
    if (!loaded) {
      keepDamaged(path_);
      words_ = UserWords(selfId_);
      return;
    }
    words_ = std::move(*loaded);
  } catch (...) {
    words_ = UserWords(selfId_);
  }
}

std::uint64_t WordStore::nowMs() const {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
  if (ms < 0) return 0;
  return static_cast<std::uint64_t>(ms);
}

void WordStore::saveLocked() {
  ++changes_;
  saveCv_.notify_all();
}

void WordStore::flush() {
  std::unique_lock<std::mutex> lock(mu_);
  const std::uint64_t want = changes_;
  saveCv_.wait(lock, [&] { return saved_ >= want; });
}

void WordStore::saveLoop() {
  std::unique_lock<std::mutex> lock(mu_);
  for (;;) {
    saveCv_.wait(lock, [this] { return stop_ || saved_ != changes_; });
    if (saved_ == changes_) return;
    const std::uint64_t now = changes_;
    try {
      const UserWords words = words_;
      lock.unlock();
      writeFile(words);
    } catch (...) {  // no memory: the next change tries again
    }
    if (!lock.owns_lock()) lock.lock();
    saved_ = now;
    saveCv_.notify_all();
  }
}

bool WordStore::writeFile(const UserWords& words) const {
  Bytes plain;
  Bytes blob;
  try {
    plain = words.save();
    if (plain.empty()) return false;
    if (!protect(plain, blob)) {
      wipeBytes(plain);
      return false;
    }
    wipeBytes(plain);
    if (!ensureFolder(path_)) {
      wipeBytes(blob);
      return false;
    }
    const std::wstring tmp = path_ + L".tmp";
    if (!writeThrough(tmp, blob)) {
      wipeBytes(blob);
      DeleteFileW(tmp.c_str());
      return false;
    }
    wipeBytes(blob);
    if (MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
      DeleteFileW(tmp.c_str());
      return false;
    }
    return true;
  } catch (...) {
    wipeBytes(plain);
    wipeBytes(blob);
    return false;
  }
}

void WordStore::applyToEnginesLocked() const {
  for (Engine* engine : engines_) {
    if (engine != nullptr) engine->setUserWords(words_);
  }
}

bool WordStore::learn(const std::vector<WordKey>& keys) {
  bool changed = false;
  std::function<void()> listener;
  try {
    {
      std::lock_guard<std::mutex> lock(mu_);
      UserWords next = words_;
      const std::uint64_t now = nowMs();
      for (const WordKey& key : keys) {
        if (next.learn(key, now)) changed = true;
      }
      if (!changed) return false;
      words_ = std::move(next);
      saveLocked();
      applyToEnginesLocked();
      listener = listener_;
    }
    if (listener) {
      try {
        listener();
      } catch (...) {
      }
    }
    return true;
  } catch (...) {
    return false;
  }
}

bool WordStore::change(const std::function<bool(UserWords&)>& apply) {
  bool changed = false;
  std::function<void()> listener;
  try {
    {
      std::lock_guard<std::mutex> lock(mu_);
      UserWords next = words_;
      changed = apply(next);
      if (!changed) return false;
      words_ = std::move(next);
      saveLocked();
      applyToEnginesLocked();
      listener = listener_;
    }
    if (listener) {
      try {
        listener();
      } catch (...) {
      }
    }
    return true;
  } catch (...) {
    return false;
  }
}

bool WordStore::remove(const WordKey& key) {
  return change([&](UserWords& words) { return words.remove(key, nowMs()); });
}

bool WordStore::addPhrase(const WordKey& key) {
  return change([&](UserWords& words) { return words.addPhrase(key, nowMs()); });
}

bool WordStore::forgetLearned() {
  return change([&](UserWords& words) { return words.forgetLearned(nowMs()); });
}

bool WordStore::removeAllPhrases() {
  return change([&](UserWords& words) { return words.removeAllPhrases(nowMs()); });
}

std::vector<UserWords::Phrase> WordStore::phrases() const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return words_.phrases();
  } catch (...) {
    return {};
  }
}

std::vector<std::string> WordStore::liveTexts() const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    for (const UserWords::Word& word : words_.words()) out.push_back(word.key.text);
    return out;
  } catch (...) {
    return {};
  }
}

bool WordStore::removed(const WordKey& key) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return words_.removed(key);
  } catch (...) {
    return false;
  }
}

std::optional<Bytes> WordStore::pending(const std::string& peer) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    Bytes message = words_.pending(peer);
    if (message.empty()) return std::nullopt;
    return message;
  } catch (...) {
    return std::nullopt;
  }
}

WordStore::Received WordStore::receive(const std::string& peer, const Bytes& message) {
  Received out;
  try {
    std::unique_lock<std::mutex> lock(mu_);
    UserWords next = words_;
    const UserWords::Receive got = next.receive(peer, message);
    out.valid = got.valid;
    out.changed = got.changed;
    out.reply = got.reply;
    if (!got.valid) return out;
    words_ = std::move(next);
    saveLocked();
    if (got.changed) applyToEnginesLocked();
    lock.unlock();
    flush();  // the reply tells the other device that it need not send this again
    return out;
  } catch (...) {
    return {};
  }
}

bool WordStore::forget(const std::string& peer) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    UserWords next = words_;
    if (!next.forget(peer)) return false;
    words_ = std::move(next);
    saveLocked();
    return true;
  } catch (...) {
    return false;
  }
}

void WordStore::attach(Engine& engine) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    for (Engine* existing : engines_) {
      if (existing == &engine) {
        engine.setUserWords(words_);
        return;
      }
    }
    engines_.push_back(&engine);
    engine.setUserWords(words_);
  } catch (...) {
  }
}

void WordStore::setListener(std::function<void()> onLocal) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    listener_ = std::move(onLocal);
  } catch (...) {
  }
}

}  // namespace mk::win
