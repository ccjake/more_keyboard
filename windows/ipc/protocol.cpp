#include "ipc.h"

#include "mk/user_words.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace mk::win {
namespace {

constexpr std::uint32_t kMagic = 0x50494B4Du;  // 'MKIP' little endian
constexpr std::uint16_t kVersion = 2;
constexpr std::uint8_t kKindRequest = 1;
constexpr std::uint8_t kKindResponse = 2;
constexpr std::uint8_t kKindWords = 3;
constexpr std::uint8_t kKindWordsResult = 4;
constexpr std::uint8_t kKindSettings = 5;
constexpr std::uint8_t kKindPrefsRequest = 6;
constexpr std::uint8_t kKindPrefs = 7;
constexpr std::uint8_t kKindRequestContext = 8;
constexpr std::uint8_t kKindRequestEnglish = 9;  // same layout; the client knows Lang::English
constexpr std::uint8_t kKindRequestBefore = 10;  // and then the text before the input
constexpr std::uint32_t kMaxInput = 1024;
constexpr std::uint32_t kMaxLimit = 100;
constexpr std::uint32_t kMaxCandidates = 100;
constexpr std::uint32_t kMaxLearnKeys = 64;
constexpr std::size_t kRequestHeader = 16;
constexpr std::size_t kResponseHeader = 11;
constexpr std::size_t kWordsHeader = 12;
constexpr std::size_t kCandidateMin = 21;
constexpr std::size_t kWordKeyMin = 9;

void putU8(Bytes& out, std::uint8_t v) { out.push_back(v); }

void putU16(Bytes& out, std::uint16_t v) {
  out.push_back(static_cast<std::uint8_t>(v));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
}

void putU32(Bytes& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 24));
}

void putU64(Bytes& out, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
}

void putBytes(Bytes& out, const std::string& s) {
  out.insert(out.end(), s.begin(), s.end());
}

struct Reader {
  const std::uint8_t* p = nullptr;
  std::size_t n = 0;
  std::size_t i = 0;

  bool need(std::size_t k) const { return i <= n && k <= n - i; }

  bool getU8(std::uint8_t& v) {
    if (!need(1)) return false;
    v = p[i++];
    return true;
  }

  bool getU16(std::uint16_t& v) {
    if (!need(2)) return false;
    v = static_cast<std::uint16_t>(p[i] | (static_cast<std::uint16_t>(p[i + 1]) << 8));
    i += 2;
    return true;
  }

  bool getU32(std::uint32_t& v) {
    if (!need(4)) return false;
    v = static_cast<std::uint32_t>(p[i]) | (static_cast<std::uint32_t>(p[i + 1]) << 8) |
        (static_cast<std::uint32_t>(p[i + 2]) << 16) | (static_cast<std::uint32_t>(p[i + 3]) << 24);
    i += 4;
    return true;
  }

  bool getU64(std::uint64_t& v) {
    if (!need(8)) return false;
    v = 0;
    for (int b = 0; b < 8; ++b) {
      v |= static_cast<std::uint64_t>(p[i + static_cast<std::size_t>(b)]) << (8 * b);
    }
    i += 8;
    return true;
  }

  bool getString(std::uint32_t len, std::string& out) {
    if (!need(len)) return false;
    out.assign(reinterpret_cast<const char*>(p + i), len);
    i += len;
    return true;
  }

  bool done() const { return i == n; }
};

bool parseLang(std::uint8_t v, Lang& out) {
  if (v > static_cast<std::uint8_t>(Lang::English)) return false;
  out = static_cast<Lang>(v);
  return true;
}

bool validUtf8(const std::string& s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    int len = 1;
    if (c >= 0x80) {
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      else return false;
    }
    if (i + static_cast<std::size_t>(len) > s.size()) return false;
    for (int k = 1; k < len; ++k) {
      const unsigned char t = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
      if ((t & 0xC0) != 0x80) return false;
    }
    if (len == 2 && c < 0xC2) return false;
    if (len == 3) {
      const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
      if (c == 0xE0 && c1 < 0xA0) return false;
      if (c == 0xED && c1 >= 0xA0) return false;
    }
    if (len == 4) {
      const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
      if (c == 0xF0 && c1 < 0x90) return false;
      if (c == 0xF4 && c1 >= 0x90) return false;
      if (c > 0xF4) return false;
    }
    i += static_cast<std::size_t>(len);
  }
  return true;
}

bool usableWordField(const std::string& s, std::size_t most = kMaxWordBytes) {
  return !s.empty() && s.size() <= most && validUtf8(s);
}

std::size_t maxTextOf(const WordKey& key) { return UserWords::isPhrase(key) ? kMaxPhraseBytes : kMaxWordBytes; }

bool usableWordKey(const WordKey& key) {
  if (key.lang != Lang::Chinese && key.lang != Lang::German) return false;
  return usableWordField(key.text, maxTextOf(key)) && usableWordField(key.code);
}

bool usableWordsRequest(const WordsRequest& request) {
  if (request.kind == WordsRequest::Kind::Learn) {
    if (request.keys.empty() || request.keys.size() > kMaxLearnKeys) return false;
  } else if (request.kind == WordsRequest::Kind::Remove) {
    if (request.keys.size() != 1) return false;
  } else if (request.kind == WordsRequest::Kind::Pin) {
    if (request.keys.size() != 1 || !UserWords::isPhrase(request.keys.front())) return false;
  } else {
    return false;
  }
  for (const WordKey& key : request.keys) {
    if (!usableWordKey(key)) return false;
  }
  return true;
}

bool readHeader(Reader& r, std::uint8_t wantKind) {
  std::uint32_t magic = 0;
  std::uint16_t version = 0;
  std::uint8_t kind = 0;
  if (!r.getU32(magic) || !r.getU16(version) || !r.getU8(kind)) return false;
  return magic == kMagic && version == kVersion && kind == wantKind;
}

std::size_t candidateSize(const Candidate& c) {
  if (c.text.size() > (std::numeric_limits<std::uint32_t>::max)() ||
      c.code.size() > (std::numeric_limits<std::uint32_t>::max)()) {
    return (std::numeric_limits<std::size_t>::max)();
  }
  return kCandidateMin + c.text.size() + c.code.size();
}

void putWordKey(Bytes& out, const WordKey& key) {
  putU8(out, static_cast<std::uint8_t>(key.lang));
  putU32(out, static_cast<std::uint32_t>(key.code.size()));
  putBytes(out, key.code);
  putU32(out, static_cast<std::uint32_t>(key.text.size()));
  putBytes(out, key.text);
}

}  // namespace

void putInput(Bytes& out, const std::string& input) {
  const std::uint32_t inputLen =
      input.size() > (std::numeric_limits<std::uint32_t>::max)()
          ? (std::numeric_limits<std::uint32_t>::max)()
          : static_cast<std::uint32_t>(input.size());
  putU32(out, inputLen);
  if (inputLen == input.size()) {
    putBytes(out, input);
  } else {
    out.insert(out.end(), input.begin(), input.begin() + inputLen);
  }
}

std::string usablePrevious(const std::string& previous) {
  if (previous.size() > 64 || !validUtf8(previous)) return {};
  return previous;
}

std::string usableBefore(const std::string& before) {
  if (before.size() > kMaxBefore || !validUtf8(before)) return {};
  return before;
}

Bytes encodeRequestKind(const Request& request, std::uint8_t kind, bool withPrevious) {
  Bytes out;
  out.reserve(kRequestHeader + request.input.size() + request.previous.size() + request.before.size() + 8);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kind);
  putU8(out, static_cast<std::uint8_t>(request.last));
  putU32(out, request.limit);
  putInput(out, request.input);
  if (withPrevious) putInput(out, usablePrevious(request.previous));
  if (kind == kKindRequestBefore) putInput(out, usableBefore(request.before));
  return out;
}

Bytes encodeRequest(const Request& request) {
  if (!request.knowsEnglish) return encodeRequestKind(request, kKindRequestContext, true);
  return encodeRequestKind(request, request.before.empty() ? kKindRequestEnglish : kKindRequestBefore, true);
}

Bytes encodeOldRequest(const Request& request) {
  return encodeRequestKind(request, kKindRequest, false);
}

bool decodeRequest(const Bytes& data, Request& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  std::uint32_t magic = 0;
  std::uint16_t version = 0;
  std::uint8_t kind = 0;
  if (!r.getU32(magic) || !r.getU16(version) || !r.getU8(kind)) return false;
  if (magic != kMagic || version != kVersion) return false;
  if (kind != kKindRequest && kind != kKindRequestContext && kind != kKindRequestEnglish && kind != kKindRequestBefore) {
    return false;
  }
  const bool english = kind == kKindRequestEnglish || kind == kKindRequestBefore;
  std::uint8_t last = 0;
  std::uint32_t limit = 0;
  std::uint32_t inputLen = 0;
  if (!r.getU8(last) || !r.getU32(limit) || !r.getU32(inputLen)) return false;
  Lang lang = Lang::None;
  if (!parseLang(last, lang)) return false;
  if (lang == Lang::English && !english) return false;
  if (limit > kMaxLimit) return false;
  if (inputLen > kMaxInput) return false;
  Request parsed;
  parsed.last = lang;
  parsed.limit = limit;
  parsed.knowsEnglish = english;
  if (!r.getString(inputLen, parsed.input)) return false;
  if (kind == kKindRequestContext || english) {
    std::uint32_t prevLen = 0;
    if (!r.getU32(prevLen)) return false;
    if (!r.getString(prevLen, parsed.previous)) return false;
  }
  if (kind == kKindRequestBefore) {
    std::uint32_t beforeLen = 0;
    if (!r.getU32(beforeLen) || beforeLen > kMaxBefore) return false;
    if (!r.getString(beforeLen, parsed.before)) return false;
  }
  if (!r.done()) return false;
  out = std::move(parsed);
  return true;
}

Bytes encodeResponse(const std::vector<Candidate>& candidates) {
  Bytes out;
  out.reserve(kResponseHeader);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindResponse);
  const std::size_t countPos = out.size();
  putU32(out, 0);

  std::uint32_t count = 0;
  for (const Candidate& c : candidates) {
    if (count >= kMaxCandidates) break;
    const std::size_t need = candidateSize(c);
    if (need > kMaxMessage || out.size() > kMaxMessage - need) break;
    if (c.consumed > (std::numeric_limits<std::uint32_t>::max)()) break;
    putU32(out, static_cast<std::uint32_t>(c.text.size()));
    putBytes(out, c.text);
    putU8(out, static_cast<std::uint8_t>(c.lang));
    putU32(out, static_cast<std::uint32_t>(c.consumed));
    std::uint64_t bits = 0;
    const double score = c.score;
    std::memcpy(&bits, &score, sizeof(bits));
    putU64(out, bits);
    putU32(out, static_cast<std::uint32_t>(c.code.size()));
    putBytes(out, c.code);
    ++count;
  }

  out[countPos] = static_cast<std::uint8_t>(count);
  out[countPos + 1] = static_cast<std::uint8_t>(count >> 8);
  out[countPos + 2] = static_cast<std::uint8_t>(count >> 16);
  out[countPos + 3] = static_cast<std::uint8_t>(count >> 24);
  return out;
}

bool decodeResponse(const Bytes& data, std::vector<Candidate>& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindResponse)) return false;
  std::uint32_t count = 0;
  if (!r.getU32(count)) return false;
  if (count > kMaxCandidates) return false;
  if (count > 0 && (!r.need(static_cast<std::size_t>(count) * kCandidateMin))) return false;

  std::vector<Candidate> parsed;
  parsed.reserve(count);
  for (std::uint32_t n = 0; n < count; ++n) {
    std::uint32_t textLen = 0;
    if (!r.getU32(textLen)) return false;
    if (textLen > kMaxMessage) return false;
    Candidate c;
    if (!r.getString(textLen, c.text)) return false;
    std::uint8_t lang = 0;
    std::uint32_t consumed = 0;
    std::uint64_t bits = 0;
    if (!r.getU8(lang) || !r.getU32(consumed) || !r.getU64(bits)) return false;
    if (!parseLang(lang, c.lang)) return false;
    c.consumed = consumed;
    std::memcpy(&c.score, &bits, sizeof(c.score));
    if (!std::isfinite(c.score)) return false;
    std::uint32_t codeLen = 0;
    if (!r.getU32(codeLen)) return false;
    if (codeLen > kMaxMessage) return false;
    if (!r.getString(codeLen, c.code)) return false;
    parsed.push_back(std::move(c));
  }
  if (!r.done()) return false;
  out = std::move(parsed);
  return true;
}

Bytes encodeWords(const WordsRequest& request) {
  Bytes out;
  out.reserve(kWordsHeader);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindWords);
  putU8(out, static_cast<std::uint8_t>(request.kind));
  const std::uint32_t count = request.keys.size() > (std::numeric_limits<std::uint32_t>::max)()
                                  ? (std::numeric_limits<std::uint32_t>::max)()
                                  : static_cast<std::uint32_t>(request.keys.size());
  putU32(out, count);
  const std::size_t n = count == request.keys.size() ? request.keys.size() : static_cast<std::size_t>(count);
  for (std::size_t i = 0; i < n; ++i) {
    putWordKey(out, request.keys[i]);
  }
  return out;
}

bool decodeWords(const Bytes& data, WordsRequest& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindWords)) return false;
  std::uint8_t kind = 0;
  std::uint32_t count = 0;
  if (!r.getU8(kind) || !r.getU32(count)) return false;
  WordsRequest parsed;
  if (kind == static_cast<std::uint8_t>(WordsRequest::Kind::Learn)) {
    parsed.kind = WordsRequest::Kind::Learn;
    if (count < 1 || count > kMaxLearnKeys) return false;
  } else if (kind == static_cast<std::uint8_t>(WordsRequest::Kind::Remove)) {
    parsed.kind = WordsRequest::Kind::Remove;
    if (count != 1) return false;
  } else if (kind == static_cast<std::uint8_t>(WordsRequest::Kind::Pin)) {
    parsed.kind = WordsRequest::Kind::Pin;
    if (count != 1) return false;
  } else {
    return false;
  }
  if (count > 0 && !r.need(static_cast<std::size_t>(count) * kWordKeyMin)) return false;
  parsed.keys.reserve(count);
  for (std::uint32_t n = 0; n < count; ++n) {
    WordKey key;
    std::uint8_t lang = 0;
    std::uint32_t codeLen = 0;
    std::uint32_t textLen = 0;
    if (!r.getU8(lang) || !r.getU32(codeLen)) return false;
    if (codeLen < 1 || codeLen > kMaxWordBytes) return false;
    if (!r.getString(codeLen, key.code) || !r.getU32(textLen)) return false;
    if (textLen < 1 || textLen > maxTextOf(key)) return false;
    if (!r.getString(textLen, key.text)) return false;
    if (lang == static_cast<std::uint8_t>(Lang::Chinese)) key.lang = Lang::Chinese;
    else if (lang == static_cast<std::uint8_t>(Lang::German)) key.lang = Lang::German;
    else return false;
    if (!usableWordKey(key)) return false;
    parsed.keys.push_back(std::move(key));
  }
  if (!r.done()) return false;
  if (!usableWordsRequest(parsed)) return false;
  out = std::move(parsed);
  return true;
}

Bytes encodeWordsResult(bool ok) {
  Bytes out;
  out.reserve(8);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindWordsResult);
  putU8(out, ok ? 1 : 0);
  return out;
}

bool decodeWordsResult(const Bytes& data, bool& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindWordsResult)) return false;
  std::uint8_t ok = 0;
  if (!r.getU8(ok) || !r.done()) return false;
  if (ok > 1) return false;
  out = ok != 0;
  return true;
}

Bytes encodeSettingsRequest() {
  Bytes out;
  out.reserve(7);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindSettings);
  return out;
}

bool decodeSettingsRequest(const Bytes& data) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindSettings)) return false;
  return r.done();
}

Bytes encodePrefsRequest() {
  Bytes out;
  out.reserve(7);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindPrefsRequest);
  return out;
}

bool decodePrefsRequest(const Bytes& data) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindPrefsRequest)) return false;
  return r.done();
}

Bytes encodePrefs(const Prefs& prefs) {
  Bytes out;
  out.reserve(8);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindPrefs);
  putU8(out, prefs.englishPunct ? 1 : 0);
  return out;
}

bool decodePrefs(const Bytes& data, Prefs& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindPrefs)) return false;
  std::uint8_t flag = 0;
  if (!r.getU8(flag) || !r.done()) return false;
  if (flag > 1) return false;
  Prefs parsed;
  parsed.englishPunct = flag != 0;
  out = parsed;
  return true;
}

}  // namespace mk::win
