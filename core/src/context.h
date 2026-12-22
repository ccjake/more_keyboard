// Which language the text before the input is written in.
#pragma once

#include "german.h"
#include "mk/engine.h"
#include "utf8.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace mk {
namespace detail {

// How much each language is the one being written, 0 to 1. Together at most 1.
struct LanguageShares {
  double chinese = 0.0;
  double german = 0.0;
  double english = 0.0;

  double of(Lang lang) const {
    if (lang == Lang::Chinese) return chinese;
    if (lang == Lang::German) return german;
    if (lang == Lang::English) return english;
    return 0.0;
  }
};

inline LanguageShares sharesOf(Lang last) {
  LanguageShares s;
  if (last == Lang::Chinese) s.chinese = 1.0;
  if (last == Lang::German) s.german = 1.0;
  if (last == Lang::English) s.english = 1.0;
  return s;
}

inline bool isHan(std::uint32_t cp) {
  return (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
         (cp >= 0x20000 && cp <= 0x3FFFF);
}

inline bool isLatinLetter(std::uint32_t cp) {
  if (cp < 0x80) return isAsciiLetter(static_cast<unsigned char>(cp));
  return (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7) || cp == 0x1E9E;
}

inline bool endsSentence(std::uint32_t cp) {
  return cp == '.' || cp == '!' || cp == '?' || cp == '\n' || cp == '\r' || cp == 0x3002 || cp == 0xFF01 ||
         cp == 0xFF1F || cp == 0xFFFC;
}

// One code point at `i`, which moves behind it. 0 for a broken byte.
inline std::uint32_t nextCodePoint(std::string_view s, std::size_t& i) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  const int len = utf8SeqLen(c);
  if (len == 1) {
    ++i;
    return c;
  }
  if (len == 0 || !validUtf8Tail(s, i, len)) {
    ++i;
    return 0;
  }
  std::uint32_t cp = c & (0xFFu >> (len + 1));
  for (int k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]) & 0x3Fu);
  i += static_cast<std::size_t>(len);
  return cp;
}

constexpr double kFurtherBack = 0.7;  // each word further back counts this much of the next one
constexpr double kOtherSentence = 0.3;  // and once more this much for every sentence between
constexpr double kHanWeight = 0.6;  // a Chinese character, compared with a word in Latin letters

// The nearest words count most. German and English are told apart by how often each
// uses the words; `last` and the enabled languages only tip the scales.
// False if there is no Chinese character and no Latin word.
inline bool sharesOfText(std::string_view text, const GermanDict& german, const GermanDict& english,
                         const Languages& enabled, Lang last, LanguageShares& out) {
  struct Token {
    enum Kind { Han, Latin, Break } kind;
    std::size_t from;
    std::size_t to;
  };
  std::vector<Token> tokens;
  std::size_t i = 0;
  while (i < text.size()) {
    const std::size_t from = i;
    const std::uint32_t cp = nextCodePoint(text, i);
    if (isHan(cp)) {
      tokens.push_back(Token{Token::Han, from, i});
    } else if (isLatinLetter(cp)) {
      std::size_t to = i;
      while (i < text.size()) {
        const std::uint32_t more = nextCodePoint(text, i);
        if (isLatinLetter(more)) to = i;
        else if (more != '\'' && more != 0x2019) break;
      }
      i = to;
      tokens.push_back(Token{Token::Latin, from, to});
    } else if (endsSentence(cp) && !tokens.empty() && tokens.back().kind != Token::Break) {
      tokens.push_back(Token{Token::Break, from, i});
    }
  }

  const double gTotal = german.total() > 0 ? static_cast<double>(german.total()) : 1.0;
  const double eTotal = english.total() > 0 ? static_cast<double>(english.total()) : 1.0;
  constexpr double kUnknown = 1e-7;  // a word neither dictionary knows says nothing
  double weight = 1.0;
  double han = 0.0;
  double latin = 0.0;
  double lean = 0.0;  // above 0: German
  bool atEnd = true;
  for (std::size_t n = tokens.size(); n-- > 0;) {
    const Token& t = tokens[n];
    if (t.kind == Token::Break) {
      if (!atEnd) weight *= kOtherSentence;
      continue;
    }
    atEnd = false;
    if (t.kind == Token::Han) {
      han += weight * kHanWeight;
      weight *= std::pow(kFurtherBack, kHanWeight);
      continue;
    }
    const std::string_view word = text.substr(t.from, t.to - t.from);
    const double g = static_cast<double>(german.countOf(word)) / gTotal + kUnknown;
    const double e = static_cast<double>(english.countOf(word)) / eTotal + kUnknown;
    lean += weight * std::clamp(std::log(g / e), -4.0, 4.0);
    latin += weight;
    weight *= kFurtherBack;
  }
  if (han + latin <= 0.0) return false;

  if (english.empty() || !enabled.english) lean += 2.0;
  if (german.empty() || !enabled.german) lean -= 2.0;
  if (last == Lang::German) lean += 1.0;
  if (last == Lang::English) lean -= 1.0;
  const double isGerman = 1.0 / (1.0 + std::exp(-2.0 * lean));
  out.chinese = han / (han + latin);
  out.german = latin / (han + latin) * isGerman;
  out.english = latin / (han + latin) * (1.0 - isGerman);
  return true;
}

inline Lang mainLang(const LanguageShares& s) {
  if (s.chinese >= s.german && s.chinese >= s.english) return Lang::Chinese;
  return s.german >= s.english ? Lang::German : Lang::English;
}

}  // namespace detail
}  // namespace mk
