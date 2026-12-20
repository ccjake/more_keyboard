#include "ipc.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace mk::win {
namespace {

constexpr std::uint32_t kMagic = 0x50494B4Du;  // 'MKIP' little endian
constexpr std::uint16_t kVersion = 1;
constexpr std::uint8_t kKindRequest = 1;
constexpr std::uint8_t kKindResponse = 2;
constexpr std::uint32_t kMaxInput = 1024;
constexpr std::uint32_t kMaxLimit = 100;
constexpr std::uint32_t kMaxCandidates = 100;
constexpr std::size_t kRequestHeader = 16;
constexpr std::size_t kResponseHeader = 11;
constexpr std::size_t kCandidateMin = 17;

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
  if (v > static_cast<std::uint8_t>(Lang::Raw)) return false;
  out = static_cast<Lang>(v);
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
  if (c.text.size() > (std::numeric_limits<std::uint32_t>::max)()) {
    return (std::numeric_limits<std::size_t>::max)();
  }
  return kCandidateMin + c.text.size();
}

}  // namespace

Bytes encodeRequest(const Request& request) {
  Bytes out;
  const std::uint32_t inputLen =
      request.input.size() > (std::numeric_limits<std::uint32_t>::max)()
          ? (std::numeric_limits<std::uint32_t>::max)()
          : static_cast<std::uint32_t>(request.input.size());
  out.reserve(kRequestHeader + inputLen);
  putU32(out, kMagic);
  putU16(out, kVersion);
  putU8(out, kKindRequest);
  putU8(out, static_cast<std::uint8_t>(request.last));
  putU32(out, request.limit);
  putU32(out, inputLen);
  if (inputLen == request.input.size()) {
    putBytes(out, request.input);
  } else {
    out.insert(out.end(), request.input.begin(), request.input.begin() + inputLen);
  }
  return out;
}

bool decodeRequest(const Bytes& data, Request& out) {
  if (data.size() > kMaxMessage) return false;
  Reader r{data.data(), data.size(), 0};
  if (!readHeader(r, kKindRequest)) return false;
  std::uint8_t last = 0;
  std::uint32_t limit = 0;
  std::uint32_t inputLen = 0;
  if (!r.getU8(last) || !r.getU32(limit) || !r.getU32(inputLen)) return false;
  Lang lang = Lang::None;
  if (!parseLang(last, lang)) return false;
  if (limit > kMaxLimit) return false;
  if (inputLen > kMaxInput) return false;
  Request parsed;
  parsed.last = lang;
  parsed.limit = limit;
  if (!r.getString(inputLen, parsed.input)) return false;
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
    parsed.push_back(std::move(c));
  }
  if (!r.done()) return false;
  out = std::move(parsed);
  return true;
}

}  // namespace mk::win
