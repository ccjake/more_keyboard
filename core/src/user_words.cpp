#include "mk/user_words.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mk {
namespace {

constexpr std::uint8_t kSaveMagic0 = 'M';
constexpr std::uint8_t kSaveMagic1 = 'K';
constexpr std::uint8_t kSaveMagic2 = 'U';
constexpr std::uint8_t kSaveMagic3 = 'W';
constexpr std::uint8_t kSaveVersion = 1;
constexpr std::uint8_t kMsgChanges = 1;
constexpr std::uint8_t kMsgAck = 2;
constexpr std::uint8_t kMsgVersion = 1;
constexpr std::size_t kIdLen = 32;

bool validId(std::string_view id) {
  if (id.size() != kIdLen) return false;
  for (char c : id) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return false;
  }
  return true;
}

bool decodeUtf8(std::string_view s, std::size_t& i, char32_t& out) {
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

bool usableWordBytes(std::string_view s) {
  if (s.empty() || s.size() > kMaxWordBytes) return false;
  std::size_t i = 0;
  while (i < s.size()) {
    char32_t cp = 0;
    if (!decodeUtf8(s, i, cp)) return false;
    if (cp < 0x20) return false;
  }
  return true;
}

bool usableKey(const WordKey& key) {
  if (key.lang != Lang::Chinese && key.lang != Lang::German) return false;
  return usableWordBytes(key.text) && usableWordBytes(key.code);
}

void appendU8(UserWords::Bytes& out, std::uint8_t v) { out.push_back(v); }

void appendU16(UserWords::Bytes& out, std::uint16_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

void appendU32(UserWords::Bytes& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 24));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

void appendU64(UserWords::Bytes& out, std::uint64_t v) {
  for (int i = 7; i >= 0; --i) {
    out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
}

void appendStr(UserWords::Bytes& out, std::string_view s) {
  appendU8(out, static_cast<std::uint8_t>(s.size()));
  out.insert(out.end(), s.begin(), s.end());
}

bool readU8(const UserWords::Bytes& in, std::size_t& at, std::uint8_t& v) {
  if (at >= in.size()) return false;
  v = in[at++];
  return true;
}

bool readU16(const UserWords::Bytes& in, std::size_t& at, std::uint16_t& v) {
  if (at + 2 > in.size()) return false;
  v = static_cast<std::uint16_t>((static_cast<std::uint16_t>(in[at]) << 8) | in[at + 1]);
  at += 2;
  return true;
}

bool readU32(const UserWords::Bytes& in, std::size_t& at, std::uint32_t& v) {
  if (at + 4 > in.size()) return false;
  v = (static_cast<std::uint32_t>(in[at]) << 24) | (static_cast<std::uint32_t>(in[at + 1]) << 16) |
      (static_cast<std::uint32_t>(in[at + 2]) << 8) | static_cast<std::uint32_t>(in[at + 3]);
  at += 4;
  return true;
}

bool readU64(const UserWords::Bytes& in, std::size_t& at, std::uint64_t& v) {
  if (at + 8 > in.size()) return false;
  v = 0;
  for (int i = 0; i < 8; ++i) v = (v << 8) | in[at + static_cast<std::size_t>(i)];
  at += 8;
  return true;
}

bool readStr(const UserWords::Bytes& in, std::size_t& at, std::string& out, std::size_t maxLen) {
  std::uint8_t n = 0;
  if (!readU8(in, at, n) || n > maxLen || at + n > in.size()) return false;
  out.assign(reinterpret_cast<const char*>(in.data() + at), n);
  at += n;
  return true;
}

bool readId(const UserWords::Bytes& in, std::size_t& at, std::string& out) {
  if (at + kIdLen > in.size()) return false;
  out.assign(reinterpret_cast<const char*>(in.data() + at), kIdLen);
  at += kIdLen;
  return validId(out);
}

Lang langFromByte(std::uint8_t v) {
  if (v == 1) return Lang::Chinese;
  if (v == 2) return Lang::German;
  return Lang::None;
}

std::uint8_t langByte(Lang lang) { return lang == Lang::Chinese ? 1 : 2; }

int cmpChange(std::uint64_t stampA, const std::string& originA, std::uint64_t stampB,
              const std::string& originB) {
  if (stampA != stampB) return stampA > stampB ? 1 : -1;
  if (originA != originB) return originA > originB ? 1 : -1;
  return 0;
}

}  // namespace

UserWords::UserWords(std::string selfId) : self_(std::move(selfId)) {}

std::optional<UserWords> UserWords::load(std::string selfId, const Bytes& stored) {
  if (!validId(selfId) || stored.size() < 6) return std::nullopt;
  std::size_t at = 0;
  if (stored[0] != kSaveMagic0 || stored[1] != kSaveMagic1 || stored[2] != kSaveMagic2 ||
      stored[3] != kSaveMagic3) {
    return std::nullopt;
  }
  at = 4;
  std::uint8_t version = 0;
  if (!readU8(stored, at, version) || version != kSaveVersion) return std::nullopt;

  UserWords w(std::move(selfId));
  if (!readU64(stored, at, w.clock_) || !readU64(stored, at, w.seq_)) return std::nullopt;
  std::uint32_t count = 0;
  if (!readU32(stored, at, count)) return std::nullopt;
  if (count > kMaxUserWords + kMaxRemovedWords) return std::nullopt;

  std::size_t live = 0;
  std::size_t gone = 0;
  w.records_.reserve(count);
  for (std::uint32_t i = 0; i < count; ++i) {
    Record r;
    std::uint8_t lang = 0;
    if (!readU8(stored, at, lang)) return std::nullopt;
    r.key.lang = langFromByte(lang);
    if (!readStr(stored, at, r.key.code, kMaxWordBytes) || !readStr(stored, at, r.key.text, kMaxWordBytes)) {
      return std::nullopt;
    }
    if (!usableKey(r.key)) return std::nullopt;
    if (!readU32(stored, at, r.weight)) return std::nullopt;
    std::uint8_t liveByte = 0;
    if (!readU8(stored, at, liveByte) || liveByte > 1) return std::nullopt;
    r.live = liveByte != 0;
    if (!readU64(stored, at, r.stamp) || !readId(stored, at, r.origin) || !readU64(stored, at, r.seq)) {
      return std::nullopt;
    }
    std::uint8_t viaLen = 0;
    if (!readU8(stored, at, viaLen)) return std::nullopt;
    if (viaLen == 0) {
      r.via.clear();
    } else if (viaLen == kIdLen) {
      if (!readId(stored, at, r.via)) return std::nullopt;
    } else {
      return std::nullopt;
    }
    if (r.seq == 0 || r.seq > w.seq_ || r.stamp > w.clock_) return std::nullopt;
    if (r.live) {
      if (r.weight == 0 || r.weight > kMaxWordWeight) return std::nullopt;
      ++live;
    } else {
      if (r.weight != 0) return std::nullopt;
      ++gone;
    }
    for (const Record& existing : w.records_) {
      if (existing.key == r.key || existing.seq == r.seq) return std::nullopt;
    }
    w.records_.push_back(std::move(r));
  }
  if (live > kMaxUserWords || gone > kMaxRemovedWords) return std::nullopt;

  std::uint16_t ackedCount = 0;
  if (!readU16(stored, at, ackedCount)) return std::nullopt;
  std::string prev;
  for (std::uint16_t i = 0; i < ackedCount; ++i) {
    std::string peer;
    std::uint64_t upTo = 0;
    if (!readId(stored, at, peer) || !readU64(stored, at, upTo)) return std::nullopt;
    if (!prev.empty() && peer <= prev) return std::nullopt;
    if (upTo > w.seq_) return std::nullopt;
    prev = peer;
    w.acked_.emplace(std::move(peer), upTo);
  }
  if (at != stored.size()) return std::nullopt;
  return w;
}

UserWords::Bytes UserWords::save() const {
  Bytes out;
  out.push_back(kSaveMagic0);
  out.push_back(kSaveMagic1);
  out.push_back(kSaveMagic2);
  out.push_back(kSaveMagic3);
  appendU8(out, kSaveVersion);
  appendU64(out, clock_);
  appendU64(out, seq_);
  std::vector<const Record*> order;
  order.reserve(records_.size());
  for (const Record& r : records_) order.push_back(&r);
  std::sort(order.begin(), order.end(), [](const Record* a, const Record* b) { return a->seq < b->seq; });
  appendU32(out, static_cast<std::uint32_t>(order.size()));
  for (const Record* r : order) {
    appendU8(out, langByte(r->key.lang));
    appendStr(out, r->key.code);
    appendStr(out, r->key.text);
    appendU32(out, r->weight);
    appendU8(out, r->live ? 1 : 0);
    appendU64(out, r->stamp);
    out.insert(out.end(), r->origin.begin(), r->origin.end());
    appendU64(out, r->seq);
    if (r->via.empty()) {
      appendU8(out, 0);
    } else {
      appendU8(out, static_cast<std::uint8_t>(kIdLen));
      out.insert(out.end(), r->via.begin(), r->via.end());
    }
  }
  appendU16(out, static_cast<std::uint16_t>(acked_.size()));
  for (const auto& kv : acked_) {
    out.insert(out.end(), kv.first.begin(), kv.first.end());
    appendU64(out, kv.second);
  }
  return out;
}

bool UserWords::learn(const WordKey& key, std::uint64_t nowMs) {
  if (!usableKey(key) || !validId(self_)) return false;
  const std::uint64_t stamp = nowMs > clock_ ? nowMs : clock_ + 1;
  clock_ = stamp;
  Record* found = nullptr;
  for (Record& r : records_) {
    if (r.key == key) {
      found = &r;
      break;
    }
  }
  if (found == nullptr) {
    Record r;
    r.key = key;
    r.weight = 1;
    r.live = true;
    r.stamp = stamp;
    r.origin = self_;
    r.seq = ++seq_;
    r.via.clear();
    records_.push_back(std::move(r));
  } else if (found->live) {
    if (found->weight < kMaxWordWeight) ++found->weight;
    found->stamp = stamp;
    found->origin = self_;
    found->seq = ++seq_;
    found->via.clear();
  } else {
    found->live = true;
    found->weight = 1;
    found->stamp = stamp;
    found->origin = self_;
    found->seq = ++seq_;
    found->via.clear();
  }
  // Drop overflow after the change.
  auto liveCount = [this]() {
    std::size_t n = 0;
    for (const Record& r : records_) {
      if (r.live) ++n;
    }
    return n;
  };
  while (liveCount() > kMaxUserWords) {
    std::size_t drop = records_.size();
    for (std::size_t i = 0; i < records_.size(); ++i) {
      if (!records_[i].live) continue;
      if (drop == records_.size()) {
        drop = i;
        continue;
      }
      const Record& a = records_[i];
      const Record& b = records_[drop];
      if (a.weight < b.weight || (a.weight == b.weight && a.stamp < b.stamp)) drop = i;
    }
    if (drop == records_.size()) break;
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(drop));
  }
  return true;
}

bool UserWords::remove(const WordKey& key, std::uint64_t nowMs) {
  if (!usableKey(key) || !validId(self_)) return false;
  Record* found = nullptr;
  for (Record& r : records_) {
    if (r.key == key) {
      found = &r;
      break;
    }
  }
  if (found != nullptr && !found->live) return false;

  const std::uint64_t stamp = nowMs > clock_ ? nowMs : clock_ + 1;
  clock_ = stamp;
  if (found == nullptr) {
    Record r;
    r.key = key;
    r.weight = 0;
    r.live = false;
    r.stamp = stamp;
    r.origin = self_;
    r.seq = ++seq_;
    records_.push_back(std::move(r));
  } else {
    found->live = false;
    found->weight = 0;
    found->stamp = stamp;
    found->origin = self_;
    found->seq = ++seq_;
    found->via.clear();
  }

  auto goneCount = [this]() {
    std::size_t n = 0;
    for (const Record& r : records_) {
      if (!r.live) ++n;
    }
    return n;
  };
  while (goneCount() > kMaxRemovedWords) {
    std::size_t drop = records_.size();
    for (std::size_t i = 0; i < records_.size(); ++i) {
      if (records_[i].live) continue;
      if (drop == records_.size() || records_[i].stamp < records_[drop].stamp) drop = i;
    }
    if (drop == records_.size()) break;
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(drop));
  }
  return true;
}

std::vector<UserWords::Word> UserWords::words() const {
  std::vector<Word> out;
  for (const Record& r : records_) {
    if (!r.live) continue;
    Word w;
    w.key = r.key;
    w.weight = r.weight;
    out.push_back(std::move(w));
  }
  return out;
}

bool UserWords::removed(const WordKey& key) const {
  for (const Record& r : records_) {
    if (r.key == key) return !r.live;
  }
  return false;
}

std::size_t UserWords::size() const {
  std::size_t n = 0;
  for (const Record& r : records_) {
    if (r.live) ++n;
  }
  return n;
}

UserWords::Bytes UserWords::pending(const std::string& peer) const {
  if (!validId(peer)) return {};
  std::uint64_t acked = 0;
  auto it = acked_.find(peer);
  if (it != acked_.end()) acked = it->second;

  std::vector<const Record*> order;
  order.reserve(records_.size());
  for (const Record& r : records_) {
    if (r.seq > acked) order.push_back(&r);
  }
  std::sort(order.begin(), order.end(), [](const Record* a, const Record* b) { return a->seq < b->seq; });

  Bytes body;
  appendU8(body, kMsgChanges);
  appendU8(body, kMsgVersion);
  const std::size_t headerAt = body.size();
  appendU64(body, 0);
  appendU16(body, 0);

  std::uint64_t upTo = acked;
  std::uint16_t included = 0;
  for (const Record* r : order) {
    if (r->via == peer) {
      upTo = r->seq;
      continue;
    }
    Bytes rec;
    appendU8(rec, langByte(r->key.lang));
    appendStr(rec, r->key.code);
    appendStr(rec, r->key.text);
    appendU32(rec, r->weight);
    appendU8(rec, r->live ? 1 : 0);
    appendU64(rec, r->stamp);
    rec.insert(rec.end(), r->origin.begin(), r->origin.end());
    if (body.size() + rec.size() > kMaxWordsMessage) break;
    body.insert(body.end(), rec.begin(), rec.end());
    upTo = r->seq;
    ++included;
  }
  if (included == 0) return {};

  body[headerAt] = static_cast<std::uint8_t>(upTo >> 56);
  body[headerAt + 1] = static_cast<std::uint8_t>(upTo >> 48);
  body[headerAt + 2] = static_cast<std::uint8_t>(upTo >> 40);
  body[headerAt + 3] = static_cast<std::uint8_t>(upTo >> 32);
  body[headerAt + 4] = static_cast<std::uint8_t>(upTo >> 24);
  body[headerAt + 5] = static_cast<std::uint8_t>(upTo >> 16);
  body[headerAt + 6] = static_cast<std::uint8_t>(upTo >> 8);
  body[headerAt + 7] = static_cast<std::uint8_t>(upTo);
  body[headerAt + 8] = static_cast<std::uint8_t>(included >> 8);
  body[headerAt + 9] = static_cast<std::uint8_t>(included);
  return body;
}

UserWords::Receive UserWords::receive(const std::string& peer, const Bytes& message) {
  Receive result;
  if (!validId(peer) || message.empty()) return result;

  std::size_t at = 0;
  std::uint8_t type = 0;
  if (!readU8(message, at, type)) return result;

  if (type == kMsgAck) {
    std::uint64_t upTo = 0;
    if (!readU64(message, at, upTo) || at != message.size()) return result;
    result.valid = true;
    std::uint64_t old = 0;
    auto it = acked_.find(peer);
    if (it != acked_.end()) old = it->second;
    if (upTo > old) {
      acked_[peer] = upTo;
      result.changed = true;
    }
    return result;
  }

  if (type != kMsgChanges) return result;
  std::uint8_t version = 0;
  std::uint64_t upTo = 0;
  std::uint16_t count = 0;
  if (!readU8(message, at, version) || version != kMsgVersion) return result;
  if (!readU64(message, at, upTo) || !readU16(message, at, count)) return result;

  struct Incoming {
    WordKey key;
    std::uint32_t weight = 0;
    bool live = true;
    std::uint64_t stamp = 0;
    std::string origin;
  };
  std::vector<Incoming> incoming;
  incoming.reserve(count);
  for (std::uint16_t i = 0; i < count; ++i) {
    Incoming rec;
    std::uint8_t lang = 0;
    if (!readU8(message, at, lang)) return result;
    rec.key.lang = langFromByte(lang);
    if (!readStr(message, at, rec.key.code, kMaxWordBytes) ||
        !readStr(message, at, rec.key.text, kMaxWordBytes)) {
      return result;
    }
    if (!usableKey(rec.key)) return result;
    if (!readU32(message, at, rec.weight)) return result;
    std::uint8_t liveByte = 0;
    if (!readU8(message, at, liveByte) || liveByte > 1) return result;
    rec.live = liveByte != 0;
    if (!readU64(message, at, rec.stamp) || !readId(message, at, rec.origin)) return result;
    if (rec.live) {
      if (rec.weight == 0 || rec.weight > kMaxWordWeight) return result;
    } else if (rec.weight != 0) {
      return result;
    }
    incoming.push_back(std::move(rec));
  }
  if (at != message.size()) return result;

  result.valid = true;
  for (const Incoming& rec : incoming) {
    if (rec.stamp > clock_) clock_ = rec.stamp;
    Record* found = nullptr;
    for (Record& r : records_) {
      if (r.key == rec.key) {
        found = &r;
        break;
      }
    }
    bool wins = false;
    if (found == nullptr) {
      wins = true;
    } else {
      const int cmp = cmpChange(rec.stamp, rec.origin, found->stamp, found->origin);
      wins = cmp > 0;
    }
    if (!wins) continue;
    if (found == nullptr) {
      Record r;
      r.key = rec.key;
      r.weight = rec.weight;
      r.live = rec.live;
      r.stamp = rec.stamp;
      r.origin = rec.origin;
      r.seq = ++seq_;
      r.via = peer;
      records_.push_back(std::move(r));
    } else {
      found->weight = rec.weight;
      found->live = rec.live;
      found->stamp = rec.stamp;
      found->origin = rec.origin;
      found->seq = ++seq_;
      found->via = peer;
    }
    result.changed = true;
  }

  auto liveCount = [this]() {
    std::size_t n = 0;
    for (const Record& r : records_) {
      if (r.live) ++n;
    }
    return n;
  };
  auto goneCount = [this]() {
    std::size_t n = 0;
    for (const Record& r : records_) {
      if (!r.live) ++n;
    }
    return n;
  };
  while (liveCount() > kMaxUserWords) {
    std::size_t drop = records_.size();
    for (std::size_t i = 0; i < records_.size(); ++i) {
      if (!records_[i].live) continue;
      if (drop == records_.size()) {
        drop = i;
        continue;
      }
      const Record& a = records_[i];
      const Record& b = records_[drop];
      if (a.weight < b.weight || (a.weight == b.weight && a.stamp < b.stamp)) drop = i;
    }
    if (drop == records_.size()) break;
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(drop));
  }
  while (goneCount() > kMaxRemovedWords) {
    std::size_t drop = records_.size();
    for (std::size_t i = 0; i < records_.size(); ++i) {
      if (records_[i].live) continue;
      if (drop == records_.size() || records_[i].stamp < records_[drop].stamp) drop = i;
    }
    if (drop == records_.size()) break;
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(drop));
  }

  result.reply.push_back(kMsgAck);
  appendU64(result.reply, upTo);
  return result;
}

bool UserWords::forget(const std::string& peer) {
  bool changed = false;
  auto it = acked_.find(peer);
  if (it != acked_.end()) {
    acked_.erase(it);
    changed = true;
  }
  for (Record& r : records_) {
    if (r.via == peer) {
      r.via.clear();
      changed = true;
    }
  }
  return changed;
}

}  // namespace mk
