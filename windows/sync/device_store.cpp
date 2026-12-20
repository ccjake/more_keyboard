#include "device_store.h"

#include <windows.h>
#include <wincrypt.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mk::win {
namespace {

constexpr char kMagic[4] = {'M', 'K', 'D', 'S'};
constexpr std::uint32_t kVersionOld = 1;
constexpr std::uint32_t kVersion = 2;
constexpr DWORD kMaxFileBytes = 256 * 1024;

void wipeBytes(mk::sync::Bytes& data) {
  if (!data.empty()) SecureZeroMemory(data.data(), data.size());
  data.clear();
}

void wipeString(std::string& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size());
  text.clear();
}

bool validUtf8Name(const std::string& name) {
  if (name.size() > mk::sync::kMaxName) return false;
  std::size_t i = 0;
  while (i < name.size()) {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if (c < 0x20 || c == 0x7F) return false;
    int len = 1;
    if (c >= 0x80) {
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      else return false;
    }
    if (i + static_cast<std::size_t>(len) > name.size()) return false;
    for (int k = 1; k < len; ++k) {
      const unsigned char t = static_cast<unsigned char>(name[i + static_cast<std::size_t>(k)]);
      if ((t & 0xC0) != 0x80) return false;
    }
    if (len == 2 && c < 0xC2) return false;
    if (len == 3) {
      const unsigned char c1 = static_cast<unsigned char>(name[i + 1]);
      if (c == 0xE0 && c1 < 0xA0) return false;
      if (c == 0xED && c1 >= 0xA0) return false;
    }
    if (len == 4) {
      const unsigned char c1 = static_cast<unsigned char>(name[i + 1]);
      if (c == 0xF0 && c1 < 0x90) return false;
      if (c == 0xF4 && c1 >= 0x90) return false;
      if (c > 0xF4) return false;
    }
    i += static_cast<std::size_t>(len);
  }
  return true;
}

std::string cutUtf8(std::string text, std::size_t maxBytes) {
  if (text.size() <= maxBytes) return text;
  std::size_t n = maxBytes;
  while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
  text.resize(n);
  return text;
}

std::string stripControls(std::string text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    int len = 1;
    if (c >= 0x80) {
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      else {
        ++i;
        continue;
      }
    }
    if (i + static_cast<std::size_t>(len) > text.size()) break;
    if (len == 1 && (c < 0x20 || c == 0x7F)) {
      ++i;
      continue;
    }
    out.append(text, i, static_cast<std::size_t>(len));
    i += static_cast<std::size_t>(len);
  }
  wipeString(text);
  return out;
}

bool wideToUtf8(const std::wstring& wide, std::string& out) {
  out.clear();
  if (wide.empty()) return true;
  const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                    static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return false;
  out.resize(static_cast<std::size_t>(n));
  return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                             out.data(), n, nullptr, nullptr) == n;
}

std::string computerName() {
  DWORD n = 0;
  GetComputerNameExW(ComputerNameDnsHostname, nullptr, &n);
  std::wstring wide;
  if (n > 0) {
    wide.assign(n, L'\0');
    DWORD size = n;
    if (GetComputerNameExW(ComputerNameDnsHostname, wide.data(), &size) != FALSE) {
      wide.resize(size);
    } else {
      wide.clear();
    }
  }
  std::string utf8;
  if (!wideToUtf8(wide, utf8)) utf8.clear();
  if (!wide.empty()) SecureZeroMemory(wide.data(), wide.size() * sizeof(wchar_t));
  utf8 = stripControls(std::move(utf8));
  utf8 = cutUtf8(std::move(utf8), mk::sync::kMaxName);
  if (utf8.empty() || !validUtf8Name(utf8)) return "PC";
  return utf8;
}

std::string toHex(const mk::sync::Bytes& bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out(bytes.size() * 2, '0');
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    out[i * 2] = kDigits[(bytes[i] >> 4) & 0x0F];
    out[i * 2 + 1] = kDigits[bytes[i] & 0x0F];
  }
  return out;
}

void appendU32(mk::sync::Bytes& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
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

FileState readFile(const std::wstring& path, mk::sync::Bytes& out) {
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

bool writeThrough(const std::wstring& path, const mk::sync::Bytes& data) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const BOOL ok =
      data.empty() ? TRUE : WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
  const BOOL flushed = FlushFileBuffers(h);
  CloseHandle(h);
  return ok != FALSE && flushed != FALSE && written == data.size();
}

bool protect(const mk::sync::Bytes& plain, mk::sync::Bytes& blob) {
  blob.clear();
  DATA_BLOB in{};
  in.pbData = plain.empty() ? nullptr : const_cast<BYTE*>(plain.data());
  in.cbData = static_cast<DWORD>(plain.size());
  DATA_BLOB out{};
  if (CryptProtectData(&in, L"mk-device-store", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                       &out) == FALSE) {
    return false;
  }
  if (out.pbData == nullptr) return false;
  blob.assign(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return true;
}

bool unprotect(const mk::sync::Bytes& blob, mk::sync::Bytes& plain) {
  plain.clear();
  if (blob.empty()) return false;
  DATA_BLOB in{};
  in.pbData = const_cast<BYTE*>(blob.data());
  in.cbData = static_cast<DWORD>(blob.size());
  DATA_BLOB out{};
  if (CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) ==
      FALSE) {
    return false;
  }
  if (out.pbData == nullptr) return false;
  plain.assign(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return true;
}

bool parseHeader(const mk::sync::Bytes& file, std::uint32_t& version, mk::sync::Bytes& blob) {
  version = 0;
  blob.clear();
  if (file.size() < 12) return false;
  if (file[0] != static_cast<std::uint8_t>(kMagic[0]) || file[1] != static_cast<std::uint8_t>(kMagic[1]) ||
      file[2] != static_cast<std::uint8_t>(kMagic[2]) || file[3] != static_cast<std::uint8_t>(kMagic[3])) {
    return false;
  }
  version = static_cast<std::uint32_t>(file[4]) | (static_cast<std::uint32_t>(file[5]) << 8) |
            (static_cast<std::uint32_t>(file[6]) << 16) | (static_cast<std::uint32_t>(file[7]) << 24);
  if (version != kVersionOld && version != kVersion) return false;
  const std::uint32_t blobSize = static_cast<std::uint32_t>(file[8]) |
                                 (static_cast<std::uint32_t>(file[9]) << 8) |
                                 (static_cast<std::uint32_t>(file[10]) << 16) |
                                 (static_cast<std::uint32_t>(file[11]) << 24);
  if (blobSize == 0 || file.size() != 12u + blobSize) return false;
  blob.assign(file.begin() + 12, file.end());
  return true;
}

}  // namespace

DeviceStore::DeviceStore(std::wstring file, mk::sync::Crypto& crypto)
    : crypto_(crypto), file_(std::move(file)) {
  try {
    mk::sync::Bytes raw;
    const FileState state = readFile(file_, raw);
    if (state == FileState::Unreadable) {
      wipeBytes(raw);
      ok_ = false;
      return;
    }
    if (state == FileState::Readable) {
      std::uint32_t version = 0;
      mk::sync::Bytes blob;
      mk::sync::Bytes plain;
      const bool headed = parseHeader(raw, version, blob);
      wipeBytes(raw);
      if (!headed) {
        wipeBytes(blob);
        ok_ = false;
        return;
      }
      const bool opened = unprotect(blob, plain);
      wipeBytes(blob);
      if (!opened) {
        wipeBytes(plain);
        ok_ = false;
        return;
      }
      auto loaded = mk::sync::Group::load(crypto_, plain);
      wipeBytes(plain);
      if (!loaded) {
        ok_ = false;
        return;
      }
      group_ = std::move(*loaded);
      self_ = group_->self();
      if (version == kVersionOld && !save(*group_)) {
        group_.reset();
        self_ = {};
        ok_ = false;
        return;
      }
      ok_ = true;
      return;
    }
    wipeBytes(raw);

    mk::sync::Bytes rnd;
    if (!crypto_.random(16, rnd) || rnd.size() != 16) {
      wipeBytes(rnd);
      ok_ = false;
      return;
    }
    mk::sync::Device self;
    self.id = toHex(rnd);
    wipeBytes(rnd);
    self.name = computerName();
    auto created = mk::sync::Group::create(crypto_, std::move(self));
    if (!created || !ensureFolder(file_) || !save(*created)) {
      ok_ = false;
      return;
    }
    group_ = std::move(*created);
    self_ = group_->self();
    ok_ = true;
  } catch (...) {
    group_.reset();
    self_ = {};
    ok_ = false;
  }
}

std::vector<mk::sync::Device> DeviceStore::members() const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return {};
    return group_->members();
  } catch (...) {
    return {};
  }
}

bool DeviceStore::isMember(const std::string& id) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return false;
    for (const auto& device : group_->members()) {
      if (device.id == id) return true;
    }
    return false;
  } catch (...) {
    return false;
  }
}

mk::sync::Bytes DeviceStore::key(const std::string& id, mk::sync::KeyKind kind) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return {};
    return group_->key(crypto_, id, kind);
  } catch (...) {
    return {};
  }
}

mk::sync::KeyKind DeviceStore::keyKind(const std::string& id) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return mk::sync::KeyKind::Old;
    return group_->keyKind(id);
  } catch (...) {
    return mk::sync::KeyKind::Old;
  }
}

bool DeviceStore::joined(const mk::sync::Device& peer, const mk::sync::Bytes& identity) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_ || identity.size() != 65 || identity[0] != 4) return false;
    mk::sync::Group next = *group_;
    next.joined(peer, identity);
    bool member = false;
    for (const auto& device : next.members()) {
      if (device.id == peer.id) {
        member = true;
        break;
      }
    }
    if (!member) return false;
    if (next.save() != group_->save()) {
      if (!save(next)) return false;
      group_ = std::move(next);
    }
    return true;
  } catch (...) {
    return false;
  }
}

bool DeviceStore::seen(const mk::sync::Device& peer, const mk::sync::Bytes& identity) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return false;
    mk::sync::Group next = *group_;
    if (!next.seen(peer, identity)) return false;
    if (!save(next)) return false;
    group_ = std::move(next);
    return true;
  } catch (...) {
    return false;
  }
}

bool DeviceStore::remove(const std::string& id) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return false;
    mk::sync::Group next = *group_;
    if (!next.remove(id)) return false;
    if (!save(next)) return false;
    group_ = std::move(next);
    return true;
  } catch (...) {
    return false;
  }
}

mk::sync::Bytes DeviceStore::leave() {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return {};
    mk::sync::Group next = *group_;
    mk::sync::Bytes list = next.leave();
    if (next.save() == group_->save()) return {};
    if (!save(next)) {
      wipeBytes(list);
      return {};
    }
    group_ = std::move(next);
    return list;
  } catch (...) {
    return {};
  }
}

mk::sync::Bytes DeviceStore::list() const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return {};
    return group_->list();
  } catch (...) {
    return {};
  }
}

mk::sync::Group::Merge DeviceStore::merge(const std::string& from, const mk::sync::Bytes& list) {
  mk::sync::Group::Merge result;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_ || !group_) return result;
    mk::sync::Group next = *group_;
    result = next.merge(from, list);
    if (!result.valid) return result;
    if (result.changed) {
      if (!save(next)) return {};
      group_ = std::move(next);
    }
    return result;
  } catch (...) {
    return {};
  }
}

bool DeviceStore::save(const mk::sync::Group& group) const {
  mk::sync::Bytes plain;
  mk::sync::Bytes blob;
  mk::sync::Bytes file;
  try {
    plain = group.save();
    if (plain.empty()) return false;
    if (!protect(plain, blob)) {
      wipeBytes(plain);
      return false;
    }
    wipeBytes(plain);
    file.insert(file.end(), kMagic, kMagic + 4);
    appendU32(file, kVersion);
    appendU32(file, static_cast<std::uint32_t>(blob.size()));
    file.insert(file.end(), blob.begin(), blob.end());
    wipeBytes(blob);

    if (!ensureFolder(file_)) {
      wipeBytes(file);
      return false;
    }
    const std::wstring tmp = file_ + L".tmp";
    if (!writeThrough(tmp, file)) {
      wipeBytes(file);
      DeleteFileW(tmp.c_str());
      return false;
    }
    wipeBytes(file);
    if (MoveFileExW(tmp.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        FALSE) {
      DeleteFileW(tmp.c_str());
      return false;
    }
    return true;
  } catch (...) {
    wipeBytes(plain);
    wipeBytes(blob);
    wipeBytes(file);
    return false;
  }
}

}  // namespace mk::win
