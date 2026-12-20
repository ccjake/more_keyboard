#pragma once

#include "mk/sync.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mk::sync {

inline constexpr std::size_t kIdLen = 32;
inline constexpr std::size_t kIdentityLen = 65;

inline void wipeBytes(Bytes& b) {
  if (!b.empty()) {
    volatile std::uint8_t* p = b.data();
    for (std::size_t i = 0; i < b.size(); ++i) p[i] = 0;
  }
  b.clear();
}

inline void wipeString(std::string& s) {
  if (!s.empty()) {
    volatile char* p = &s[0];
    for (std::size_t i = 0; i < s.size(); ++i) p[i] = 0;
  }
  s.clear();
}

inline bool validId(std::string_view id) {
  if (id.size() != kIdLen) return false;
  for (char c : id) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return false;
  }
  return true;
}

inline bool decodeUtf8(std::string_view s, std::size_t& i, char32_t& out) {
  if (i >= s.size()) return false;
  const unsigned char c0 = static_cast<unsigned char>(s[i]);
  if (c0 <= 0x7F) {
    out = c0;
    ++i;
    return true;
  }
  int len = 0;
  char32_t cp = 0;
  if ((c0 & 0xE0) == 0xC0) {
    len = 2;
    cp = c0 & 0x1F;
  } else if ((c0 & 0xF0) == 0xE0) {
    len = 3;
    cp = c0 & 0x0F;
  } else if ((c0 & 0xF8) == 0xF0) {
    len = 4;
    cp = c0 & 0x07;
  } else {
    return false;
  }
  if (i + static_cast<std::size_t>(len) > s.size()) return false;
  for (int k = 1; k < len; ++k) {
    const unsigned char cx = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
    if ((cx & 0xC0) != 0x80) return false;
    cp = (cp << 6) | (cx & 0x3F);
  }
  if (len == 2 && cp < 0x80) return false;
  if (len == 3 && cp < 0x800) return false;
  if (len == 4 && cp < 0x10000) return false;
  if (cp >= 0xD800 && cp <= 0xDFFF) return false;
  if (cp > 0x10FFFF) return false;
  i += static_cast<std::size_t>(len);
  out = cp;
  return true;
}

inline bool validUtf8(std::string_view s) {
  std::size_t i = 0;
  while (i < s.size()) {
    char32_t cp = 0;
    if (!decodeUtf8(s, i, cp)) return false;
  }
  return true;
}

inline bool validName(std::string_view name) {
  if (name.size() > kMaxName) return false;
  std::size_t i = 0;
  while (i < name.size()) {
    char32_t cp = 0;
    if (!decodeUtf8(name, i, cp)) return false;
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) return false;
  }
  return true;
}

inline bool validIdentity(const Bytes& identity) {
  return identity.size() == kIdentityLen && identity[0] == 4;
}

}  // namespace mk::sync
