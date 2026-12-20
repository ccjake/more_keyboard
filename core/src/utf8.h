#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
namespace detail {

enum class UnitKind : std::uint8_t {
  Letter,
  UmlA,
  UmlO,
  UmlU,
  SharpS,
  Sep,
  Other
};

struct Unit {
  UnitKind kind = UnitKind::Other;
  char letter = 0;
  std::size_t bytePos = 0;
  std::size_t byteLen = 1;
};

inline bool isAsciiLetter(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline char asciiLower(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
  return static_cast<char>(c);
}

inline int utf8SeqLen(unsigned char c) {
  if (c < 0x80) return 1;
  if ((c & 0xE0) == 0xC0) return 2;
  if ((c & 0xF0) == 0xE0) return 3;
  if ((c & 0xF8) == 0xF0) return 4;
  return 0;
}

inline bool validUtf8Tail(std::string_view s, std::size_t i, int len) {
  if (i + static_cast<std::size_t>(len) > s.size()) return false;
  for (int k = 1; k < len; ++k) {
    unsigned char c = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
    if ((c & 0xC0) != 0x80) return false;
  }
  unsigned char c0 = static_cast<unsigned char>(s[i]);
  if (len == 2 && c0 < 0xC2) return false;
  if (len == 3) {
    unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
    if (c0 == 0xE0 && c1 < 0xA0) return false;
    if (c0 == 0xED && c1 >= 0xA0) return false;
  }
  if (len == 4) {
    unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
    if (c0 == 0xF0 && c1 < 0x90) return false;
    if (c0 == 0xF4 && c1 >= 0x90) return false;
    if (c0 > 0xF4) return false;
  }
  return true;
}

inline std::vector<Unit> tokenize(std::string_view s) {
  std::vector<Unit> out;
  out.reserve(s.size());
  std::size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    Unit u;
    u.bytePos = i;
    if (c < 0x80) {
      u.byteLen = 1;
      if (isAsciiLetter(c)) {
        u.kind = UnitKind::Letter;
        u.letter = asciiLower(c);
      } else if (c == '\'') {
        u.kind = UnitKind::Sep;
      } else {
        u.kind = UnitKind::Other;
      }
      out.push_back(u);
      ++i;
      continue;
    }
    int len = utf8SeqLen(c);
    if (len >= 2 && validUtf8Tail(s, i, len)) {
      u.byteLen = static_cast<std::size_t>(len);
      if (len == 2 && c == 0xC3) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        if (c1 == 0xA4 || c1 == 0x84) {
          u.kind = UnitKind::UmlA;
        } else if (c1 == 0xB6 || c1 == 0x96) {
          u.kind = UnitKind::UmlO;
        } else if (c1 == 0xBC || c1 == 0x9C) {
          u.kind = UnitKind::UmlU;
        } else if (c1 == 0x9F) {
          u.kind = UnitKind::SharpS;
        } else {
          u.kind = UnitKind::Other;
        }
      } else {
        u.kind = UnitKind::Other;
      }
      out.push_back(u);
      i += static_cast<std::size_t>(len);
      continue;
    }
    u.kind = UnitKind::Other;
    u.byteLen = 1;
    out.push_back(u);
    ++i;
  }
  return out;
}

inline bool parsePositiveCount(std::string_view s, std::uint64_t& out) {
  if (s.empty()) return false;
  std::uint64_t v = 0;
  for (char ch : s) {
    if (ch < '0' || ch > '9') return false;
    unsigned d = static_cast<unsigned>(ch - '0');
    if (v > (UINT64_MAX - d) / 10) return false;
    v = v * 10 + d;
  }
  if (v == 0) return false;
  out = v;
  return true;
}

inline void splitTabs(std::string_view line, std::vector<std::string_view>& fields) {
  fields.clear();
  std::size_t start = 0;
  for (std::size_t i = 0; i <= line.size(); ++i) {
    if (i == line.size() || line[i] == '\t') {
      fields.push_back(line.substr(start, i - start));
      start = i + 1;
    }
  }
}

}  // namespace detail
}  // namespace mk
