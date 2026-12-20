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
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kMaxDevices = 32;
constexpr std::size_t kKeySize = 32;
constexpr std::size_t kIdSize = 32;
constexpr DWORD kMaxFileBytes = 256 * 1024;

void wipeBytes(mk::sync::Bytes& data) {
  if (!data.empty()) SecureZeroMemory(data.data(), data.size());
  data.clear();
}

void wipeString(std::string& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size());
  text.clear();
}

struct Stored {
  mk::sync::Device device;
  mk::sync::Bytes key;
};

void wipeStored(std::vector<Stored>& entries) {
  for (auto& entry : entries) {
    wipeBytes(entry.key);
    wipeString(entry.device.name);
    wipeString(entry.device.id);
  }
  entries.clear();
}

bool validId(const std::string& id) {
  if (id.size() != kIdSize) return false;
  for (unsigned char c : id) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return false;
  }
  return true;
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

void appendU16(mk::sync::Bytes& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void appendU32(mk::sync::Bytes& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

bool readU16(const mk::sync::Bytes& in, std::size_t& at, std::uint16_t& value) {
  if (at + 2 > in.size()) return false;
  value = static_cast<std::uint16_t>(in[at] | (static_cast<std::uint16_t>(in[at + 1]) << 8));
  at += 2;
  return true;
}

bool readBytes(const mk::sync::Bytes& in, std::size_t& at, std::size_t n, mk::sync::Bytes& out) {
  if (at + n > in.size()) return false;
  out.assign(in.begin() + static_cast<std::ptrdiff_t>(at),
             in.begin() + static_cast<std::ptrdiff_t>(at + n));
  at += n;
  return true;
}

bool readString(const mk::sync::Bytes& in, std::size_t& at, std::size_t n, std::string& out) {
  if (at + n > in.size()) return false;
  out.assign(reinterpret_cast<const char*>(in.data() + at), n);
  at += n;
  return true;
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

bool encodePlain(const mk::sync::Device& self, const std::vector<Stored>& entries,
                 mk::sync::Bytes& out) {
  out.clear();
  if (!validId(self.id) || !validUtf8Name(self.name)) return false;
  if (entries.size() > kMaxDevices) return false;
  out.push_back(static_cast<std::uint8_t>(self.id.size()));
  out.insert(out.end(), self.id.begin(), self.id.end());
  appendU16(out, static_cast<std::uint16_t>(self.name.size()));
  out.insert(out.end(), self.name.begin(), self.name.end());
  out.push_back(static_cast<std::uint8_t>(entries.size()));
  for (const auto& entry : entries) {
    if (!validId(entry.device.id) || !validUtf8Name(entry.device.name) || entry.key.size() != kKeySize) {
      wipeBytes(out);
      return false;
    }
    out.push_back(static_cast<std::uint8_t>(entry.device.id.size()));
    out.insert(out.end(), entry.device.id.begin(), entry.device.id.end());
    appendU16(out, static_cast<std::uint16_t>(entry.device.name.size()));
    out.insert(out.end(), entry.device.name.begin(), entry.device.name.end());
    out.push_back(static_cast<std::uint8_t>(entry.key.size()));
    out.insert(out.end(), entry.key.begin(), entry.key.end());
  }
  return true;
}

bool decodePlain(const mk::sync::Bytes& in, mk::sync::Device& self, std::vector<Stored>& entries) {
  self = {};
  wipeStored(entries);
  std::size_t at = 0;
  if (at >= in.size()) return false;
  const std::uint8_t idLen = in[at++];
  if (idLen != kIdSize || !readString(in, at, idLen, self.id) || !validId(self.id)) return false;
  std::uint16_t nameLen = 0;
  if (!readU16(in, at, nameLen) || nameLen > mk::sync::kMaxName ||
      !readString(in, at, nameLen, self.name) || !validUtf8Name(self.name)) {
    return false;
  }
  if (at >= in.size()) return false;
  const std::uint8_t count = in[at++];
  if (count > kMaxDevices) return false;
  entries.reserve(count);
  for (std::uint8_t i = 0; i < count; ++i) {
    Stored entry;
    if (at >= in.size()) return false;
    const std::uint8_t peerIdLen = in[at++];
    if (peerIdLen != kIdSize || !readString(in, at, peerIdLen, entry.device.id) ||
        !validId(entry.device.id)) {
      wipeBytes(entry.key);
      return false;
    }
    std::uint16_t peerNameLen = 0;
    if (!readU16(in, at, peerNameLen) || peerNameLen > mk::sync::kMaxName ||
        !readString(in, at, peerNameLen, entry.device.name) || !validUtf8Name(entry.device.name)) {
      wipeBytes(entry.key);
      return false;
    }
    if (at >= in.size()) return false;
    const std::uint8_t keyLen = in[at++];
    if (keyLen != kKeySize || !readBytes(in, at, keyLen, entry.key)) {
      wipeBytes(entry.key);
      return false;
    }
    for (const auto& existing : entries) {
      if (existing.device.id == entry.device.id) {
        wipeBytes(entry.key);
        return false;
      }
    }
    entries.push_back(std::move(entry));
  }
  return at == in.size();
}

bool parseFile(const mk::sync::Bytes& file, mk::sync::Device& self, std::vector<Stored>& entries) {
  if (file.size() < 12) return false;
  if (file[0] != static_cast<std::uint8_t>(kMagic[0]) || file[1] != static_cast<std::uint8_t>(kMagic[1]) ||
      file[2] != static_cast<std::uint8_t>(kMagic[2]) || file[3] != static_cast<std::uint8_t>(kMagic[3])) {
    return false;
  }
  const std::uint32_t version = static_cast<std::uint32_t>(file[4]) |
                                (static_cast<std::uint32_t>(file[5]) << 8) |
                                (static_cast<std::uint32_t>(file[6]) << 16) |
                                (static_cast<std::uint32_t>(file[7]) << 24);
  if (version != kVersion) return false;
  const std::uint32_t blobSize = static_cast<std::uint32_t>(file[8]) |
                                 (static_cast<std::uint32_t>(file[9]) << 8) |
                                 (static_cast<std::uint32_t>(file[10]) << 16) |
                                 (static_cast<std::uint32_t>(file[11]) << 24);
  if (blobSize == 0 || file.size() != 12u + blobSize) return false;
  mk::sync::Bytes blob(file.begin() + 12, file.end());
  mk::sync::Bytes plain;
  const bool opened = unprotect(blob, plain);
  wipeBytes(blob);
  if (!opened) {
    wipeBytes(plain);
    return false;
  }
  const bool decoded = decodePlain(plain, self, entries);
  wipeBytes(plain);
  if (!decoded) {
    wipeStored(entries);
    self = {};
    return false;
  }
  return true;
}

}  // namespace

DeviceStore::DeviceStore(std::wstring file, mk::sync::Crypto& crypto) : file_(std::move(file)) {
  auto wipeOwn = [this]() {
    for (auto& entry : entries_) {
      wipeBytes(entry.key);
      wipeString(entry.device.name);
      wipeString(entry.device.id);
    }
    entries_.clear();
  };
  try {
    mk::sync::Bytes raw;
    const FileState state = readFile(file_, raw);
    if (state == FileState::Unreadable) {
      wipeBytes(raw);
      ok_ = false;
      return;
    }
    if (state == FileState::Readable) {
      std::vector<Stored> loadedEntries;
      const bool loaded = parseFile(raw, self_, loadedEntries);
      wipeBytes(raw);
      ok_ = loaded;
      if (!ok_) {
        wipeStored(loadedEntries);
        wipeOwn();
        self_ = {};
        return;
      }
      wipeOwn();
      entries_.reserve(loadedEntries.size());
      for (auto& item : loadedEntries) {
        entries_.push_back(Entry{std::move(item.device), std::move(item.key)});
      }
      wipeStored(loadedEntries);
      return;
    }
    wipeBytes(raw);

    mk::sync::Bytes rnd;
    if (!crypto.random(16, rnd) || rnd.size() != 16) {
      wipeBytes(rnd);
      ok_ = false;
      return;
    }
    self_.id = toHex(rnd);
    wipeBytes(rnd);
    self_.name = computerName();
    entries_.clear();
    if (!ensureFolder(file_) || !save(entries_)) {
      wipeOwn();
      self_ = {};
      ok_ = false;
      return;
    }
    ok_ = true;
  } catch (...) {
    wipeOwn();
    self_ = {};
    ok_ = false;
  }
}

mk::sync::Bytes DeviceStore::key(const std::string& deviceId) const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_) return {};
    for (const auto& entry : entries_) {
      if (entry.device.id == deviceId) return entry.key;
    }
    return {};
  } catch (...) {
    return {};
  }
}

std::vector<mk::sync::Device> DeviceStore::paired() const {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<mk::sync::Device> out;
    if (!ok_) return out;
    out.reserve(entries_.size());
    for (const auto& entry : entries_) out.push_back(entry.device);
    return out;
  } catch (...) {
    return {};
  }
}

bool DeviceStore::add(const mk::sync::Device& device, const mk::sync::Bytes& key) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_) return false;
    if (!validId(device.id) || !validUtf8Name(device.name) || key.size() != kKeySize) return false;
    if (device.id == self_.id) return false;
    std::vector<Entry> next = entries_;
    bool replaced = false;
    for (auto& entry : next) {
      if (entry.device.id == device.id) {
        wipeBytes(entry.key);
        entry.device = device;
        entry.key = key;
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      if (next.size() >= kMaxDevices) {
        for (auto& entry : next) wipeBytes(entry.key);
        return false;
      }
      next.push_back(Entry{device, key});
    }
    if (!save(next)) {
      for (auto& entry : next) wipeBytes(entry.key);
      return false;
    }
    for (auto& entry : entries_) wipeBytes(entry.key);
    entries_ = std::move(next);
    return true;
  } catch (...) {
    return false;
  }
}

bool DeviceStore::remove(const std::string& deviceId) {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ok_) return false;
    std::vector<Entry> next;
    next.reserve(entries_.size());
    bool found = false;
    for (const auto& entry : entries_) {
      if (entry.device.id == deviceId) {
        found = true;
        continue;
      }
      next.push_back(entry);
    }
    if (!found) {
      for (auto& entry : next) wipeBytes(entry.key);
      return false;
    }
    if (!save(next)) {
      for (auto& entry : next) wipeBytes(entry.key);
      return false;
    }
    for (auto& entry : entries_) wipeBytes(entry.key);
    entries_ = std::move(next);
    return true;
  } catch (...) {
    return false;
  }
}

bool DeviceStore::save(const std::vector<Entry>& entries) const {
  mk::sync::Bytes plain;
  mk::sync::Bytes blob;
  mk::sync::Bytes file;
  try {
    std::vector<Stored> stored;
    stored.reserve(entries.size());
    for (const auto& entry : entries) stored.push_back(Stored{entry.device, entry.key});
    const bool encoded = encodePlain(self_, stored, plain);
    wipeStored(stored);
    if (!encoded) return false;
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
