#include "mk/group.h"

#include "sync_util.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace mk::sync {
namespace {

constexpr std::uint8_t kListFormat = 1;
constexpr std::uint8_t kSaveFormat = 2;
constexpr std::uint8_t kOldFormat = 32;
constexpr std::size_t kOldKeyLen = 32;
constexpr std::size_t kMaxPrivate = 4096;
constexpr std::uint8_t kFlagRemoved = 1;
constexpr std::uint8_t kFlagIdentity = 2;
constexpr std::uint8_t kFlagOldKey = 4;

void appendU16(Bytes& out, std::uint16_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

void appendU32(Bytes& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 24));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

bool readU8(const Bytes& in, std::size_t& at, std::uint8_t& v) {
  if (at >= in.size()) return false;
  v = in[at++];
  return true;
}

bool readU16(const Bytes& in, std::size_t& at, std::uint16_t& v) {
  if (at + 2 > in.size()) return false;
  v = static_cast<std::uint16_t>((static_cast<std::uint16_t>(in[at]) << 8) | in[at + 1]);
  at += 2;
  return true;
}

bool readU16Le(const Bytes& in, std::size_t& at, std::uint16_t& v) {
  if (at + 2 > in.size()) return false;
  v = static_cast<std::uint16_t>(in[at] | (static_cast<std::uint16_t>(in[at + 1]) << 8));
  at += 2;
  return true;
}

bool readU32(const Bytes& in, std::size_t& at, std::uint32_t& v) {
  if (at + 4 > in.size()) return false;
  v = (static_cast<std::uint32_t>(in[at]) << 24) | (static_cast<std::uint32_t>(in[at + 1]) << 16) |
      (static_cast<std::uint32_t>(in[at + 2]) << 8) | static_cast<std::uint32_t>(in[at + 3]);
  at += 4;
  return true;
}

bool readRaw(const Bytes& in, std::size_t& at, std::size_t n, Bytes& out) {
  if (at + n > in.size()) return false;
  out.assign(in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + n));
  at += n;
  return true;
}

bool readText(const Bytes& in, std::size_t& at, std::size_t n, std::string& out) {
  if (at + n > in.size()) return false;
  out.assign(reinterpret_cast<const char*>(in.data() + at), n);
  at += n;
  return true;
}

bool versionOk(std::uint32_t v) { return v >= 1 && v <= kMaxVersion; }

int cmpBytes(const Bytes& a, const Bytes& b) {
  if (a < b) return -1;
  if (b < a) return 1;
  return 0;
}

int cmpName(const std::string& a, const std::string& b) {
  if (a < b) return -1;
  if (b < a) return 1;
  return 0;
}

bool makeKeys(Crypto& crypto, Bytes& priv, Bytes& pub) {
  wipeBytes(priv);
  wipeBytes(pub);
  if (!crypto.generateKeyPair(priv, pub) || !validIdentity(pub) || priv.empty() || priv.size() > kMaxPrivate) {
    wipeBytes(priv);
    wipeBytes(pub);
    return false;
  }
  return true;
}

struct Parsed {
  std::string id;
  std::string name;
  std::uint32_t version = 1;
  bool removed = false;
  Bytes identity;
  Bytes oldKey;
};

void wipeParsed(Parsed& p) {
  wipeBytes(p.identity);
  wipeBytes(p.oldKey);
  wipeString(p.name);
  wipeString(p.id);
}

void wipeParsedList(std::vector<Parsed>& entries) {
  for (auto& e : entries) wipeParsed(e);
  entries.clear();
}

bool parseList(const Bytes& list, std::vector<Parsed>& entries) {
  wipeParsedList(entries);
  std::size_t at = 0;
  std::uint8_t format = 0;
  if (!readU8(list, at, format) || format != kListFormat) return false;
  std::uint16_t count = 0;
  if (!readU16(list, at, count)) return false;
  if (count > kMaxMembers + kMaxRemoved + 2) return false;
  std::size_t live = 0;
  std::size_t gone = 0;
  std::string prev;
  entries.reserve(count);
  for (std::uint16_t i = 0; i < count; ++i) {
    Parsed m;
    if (!readText(list, at, kIdLen, m.id) || !validId(m.id)) {
      wipeParsed(m);
      wipeParsedList(entries);
      return false;
    }
    if (!prev.empty() && m.id <= prev) {
      wipeParsed(m);
      wipeParsedList(entries);
      return false;
    }
    prev = m.id;
    if (!readU32(list, at, m.version) || !versionOk(m.version)) {
      wipeParsed(m);
      wipeParsedList(entries);
      return false;
    }
    std::uint8_t removed = 0;
    if (!readU8(list, at, removed) || removed > 1) {
      wipeParsed(m);
      wipeParsedList(entries);
      return false;
    }
    m.removed = removed != 0;
    if (!m.removed) {
      std::uint8_t nameLen = 0;
      if (!readU8(list, at, nameLen) || nameLen > kMaxName || !readText(list, at, nameLen, m.name) ||
          !validName(m.name)) {
        wipeParsed(m);
        wipeParsedList(entries);
        return false;
      }
      if (!readRaw(list, at, kIdentityLen, m.identity) || !validIdentity(m.identity)) {
        wipeParsed(m);
        wipeParsedList(entries);
        return false;
      }
      ++live;
    } else {
      ++gone;
    }
    entries.push_back(std::move(m));
  }
  if (at != list.size() || live > kMaxMembers + 1 || gone > kMaxRemoved + 1) {
    wipeParsedList(entries);
    return false;
  }
  return true;
}

}  // namespace

Group::Group(const Group& other)
    : self_(other.self_),
      version_(other.version_),
      removed_(other.removed_),
      privateKey_(other.privateKey_),
      identity_(other.identity_),
      members_(other.members_) {}

Group::Group(Group&& other) noexcept
    : self_(std::move(other.self_)),
      version_(other.version_),
      removed_(other.removed_),
      privateKey_(std::move(other.privateKey_)),
      identity_(std::move(other.identity_)),
      members_(std::move(other.members_)) {
  wipeBytes(other.privateKey_);
  wipeBytes(other.identity_);
  for (auto& m : other.members_) {
    wipeBytes(m.identity);
    wipeBytes(m.oldKey);
  }
  other.members_.clear();
  other.version_ = 1;
  other.removed_ = false;
}

Group& Group::operator=(const Group& other) {
  if (this == &other) return *this;
  Group copy(other);
  *this = std::move(copy);
  return *this;
}

Group& Group::operator=(Group&& other) noexcept {
  if (this == &other) return *this;
  wipeBytes(privateKey_);
  wipeBytes(identity_);
  for (auto& m : members_) {
    wipeBytes(m.identity);
    wipeBytes(m.oldKey);
  }
  self_ = std::move(other.self_);
  version_ = other.version_;
  removed_ = other.removed_;
  privateKey_ = std::move(other.privateKey_);
  identity_ = std::move(other.identity_);
  members_ = std::move(other.members_);
  wipeBytes(other.privateKey_);
  wipeBytes(other.identity_);
  for (auto& m : other.members_) {
    wipeBytes(m.identity);
    wipeBytes(m.oldKey);
  }
  other.members_.clear();
  other.version_ = 1;
  other.removed_ = false;
  return *this;
}

Group::~Group() {
  wipeBytes(privateKey_);
  wipeBytes(identity_);
  for (auto& m : members_) {
    wipeBytes(m.identity);
    wipeBytes(m.oldKey);
  }
}

std::optional<Group> Group::create(Crypto& crypto, Device self) {
  try {
    if (!validId(self.id) || !validName(self.name)) return std::nullopt;
    Group g;
    if (!makeKeys(crypto, g.privateKey_, g.identity_)) return std::nullopt;
    g.self_ = std::move(self);
    return g;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return std::nullopt;
  }
}

std::optional<Group> Group::load(Crypto& crypto, const Bytes& stored) {
  try {
    if (stored.empty()) return std::nullopt;
    if (stored[0] == kOldFormat) {
      Group g;
      std::size_t at = 0;
      std::uint8_t idLen = 0;
      if (!readU8(stored, at, idLen) || idLen != kIdLen || !readText(stored, at, idLen, g.self_.id) ||
          !validId(g.self_.id)) {
        return std::nullopt;
      }
      std::uint16_t nameLen = 0;
      if (!readU16Le(stored, at, nameLen) || nameLen > kMaxName || !readText(stored, at, nameLen, g.self_.name) ||
          !validName(g.self_.name)) {
        return std::nullopt;
      }
      std::uint8_t count = 0;
      if (!readU8(stored, at, count) || count > kMaxMembers) return std::nullopt;
      g.members_.reserve(count);
      for (std::uint8_t i = 0; i < count; ++i) {
        Member m;
        std::uint8_t peerIdLen = 0;
        if (!readU8(stored, at, peerIdLen) || peerIdLen != kIdLen ||
            !readText(stored, at, peerIdLen, m.device.id) || !validId(m.device.id) || m.device.id == g.self_.id) {
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
        std::uint16_t peerNameLen = 0;
        if (!readU16Le(stored, at, peerNameLen) || peerNameLen > kMaxName ||
            !readText(stored, at, peerNameLen, m.device.name) || !validName(m.device.name)) {
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
        std::uint8_t keyLen = 0;
        if (!readU8(stored, at, keyLen) || keyLen != kOldKeyLen || !readRaw(stored, at, keyLen, m.oldKey)) {
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
        for (const auto& existing : g.members_) {
          if (existing.device.id == m.device.id) {
            wipeBytes(m.oldKey);
            return std::nullopt;
          }
        }
        m.version = 1;
        g.members_.push_back(std::move(m));
      }
      if (at != stored.size()) return std::nullopt;
      std::sort(g.members_.begin(), g.members_.end(),
                [](const Member& a, const Member& b) { return a.device.id < b.device.id; });
      if (!makeKeys(crypto, g.privateKey_, g.identity_)) return std::nullopt;
      return g;
    }
    if (stored[0] != kSaveFormat) return std::nullopt;

    Group g;
    std::size_t at = 0;
    std::uint8_t format = 0;
    if (!readU8(stored, at, format) || format != kSaveFormat) return std::nullopt;
    if (!readText(stored, at, kIdLen, g.self_.id) || !validId(g.self_.id)) return std::nullopt;
    std::uint8_t nameLen = 0;
    if (!readU8(stored, at, nameLen) || nameLen > kMaxName || !readText(stored, at, nameLen, g.self_.name) ||
        !validName(g.self_.name)) {
      return std::nullopt;
    }
    if (!readU32(stored, at, g.version_) || !versionOk(g.version_)) return std::nullopt;
    std::uint8_t removed = 0;
    if (!readU8(stored, at, removed) || removed > 1) return std::nullopt;
    g.removed_ = removed != 0;
    std::uint16_t privLen = 0;
    if (!readU16(stored, at, privLen) || privLen == 0 || privLen > kMaxPrivate ||
        !readRaw(stored, at, privLen, g.privateKey_)) {
      return std::nullopt;
    }
    if (!readRaw(stored, at, kIdentityLen, g.identity_) || !validIdentity(g.identity_)) return std::nullopt;
    std::uint16_t count = 0;
    if (!readU16(stored, at, count) || count > kMaxMembers + kMaxRemoved) return std::nullopt;
    std::size_t live = 0;
    std::size_t gone = 0;
    std::string prev;
    g.members_.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i) {
      Member m;
      if (!readText(stored, at, kIdLen, m.device.id) || !validId(m.device.id) || m.device.id == g.self_.id) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
        return std::nullopt;
      }
      if (!prev.empty() && m.device.id <= prev) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
        return std::nullopt;
      }
      prev = m.device.id;
      if (!readU32(stored, at, m.version) || !versionOk(m.version)) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
        return std::nullopt;
      }
      std::uint8_t flags = 0;
      if (!readU8(stored, at, flags) ||
          (flags & static_cast<std::uint8_t>(~(kFlagRemoved | kFlagIdentity | kFlagOldKey))) != 0) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
        return std::nullopt;
      }
      m.removed = (flags & kFlagRemoved) != 0;
      std::uint8_t peerNameLen = 0;
      if (!readU8(stored, at, peerNameLen) || peerNameLen > kMaxName ||
          !readText(stored, at, peerNameLen, m.device.name) || !validName(m.device.name)) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
        return std::nullopt;
      }
      if ((flags & kFlagIdentity) != 0) {
        if (!readRaw(stored, at, kIdentityLen, m.identity) || !validIdentity(m.identity)) {
          wipeBytes(m.identity);
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
      }
      if ((flags & kFlagOldKey) != 0) {
        if (!readRaw(stored, at, kOldKeyLen, m.oldKey)) {
          wipeBytes(m.identity);
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
      }
      if (m.removed) {
        if ((flags & (kFlagIdentity | kFlagOldKey)) != 0 || !m.device.name.empty()) {
          wipeBytes(m.identity);
          wipeBytes(m.oldKey);
          return std::nullopt;
        }
        ++gone;
      } else {
        ++live;
      }
      g.members_.push_back(std::move(m));
    }
    if (at != stored.size() || live > kMaxMembers || gone > kMaxRemoved) return std::nullopt;
    if (g.removed_ && !g.members_.empty()) return std::nullopt;
    return g;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return std::nullopt;
  }
}

Bytes Group::save() const {
  try {
    Bytes out;
    out.push_back(kSaveFormat);
    out.insert(out.end(), self_.id.begin(), self_.id.end());
    out.push_back(static_cast<std::uint8_t>(self_.name.size()));
    out.insert(out.end(), self_.name.begin(), self_.name.end());
    appendU32(out, version_);
    out.push_back(removed_ ? 1 : 0);
    appendU16(out, static_cast<std::uint16_t>(privateKey_.size()));
    out.insert(out.end(), privateKey_.begin(), privateKey_.end());
    out.insert(out.end(), identity_.begin(), identity_.end());
    appendU16(out, static_cast<std::uint16_t>(members_.size()));
    for (const auto& m : members_) {
      out.insert(out.end(), m.device.id.begin(), m.device.id.end());
      appendU32(out, m.version);
      std::uint8_t flags = 0;
      if (m.removed) flags = kFlagRemoved;
      else {
        if (!m.identity.empty()) flags = static_cast<std::uint8_t>(flags | kFlagIdentity);
        if (!m.oldKey.empty()) flags = static_cast<std::uint8_t>(flags | kFlagOldKey);
      }
      out.push_back(flags);
      out.push_back(static_cast<std::uint8_t>(m.device.name.size()));
      out.insert(out.end(), m.device.name.begin(), m.device.name.end());
      if (!m.removed && !m.identity.empty()) out.insert(out.end(), m.identity.begin(), m.identity.end());
      if (!m.removed && !m.oldKey.empty()) out.insert(out.end(), m.oldKey.begin(), m.oldKey.end());
    }
    return out;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return {};
  }
}

Self Group::self() const {
  Self s;
  s.device = self_;
  s.identity = identity_;
  return s;
}

std::vector<Device> Group::members() const {
  std::vector<Device> out;
  for (const auto& m : members_) {
    if (!m.removed) out.push_back(m.device);
  }
  return out;
}

Bytes Group::key(Crypto& crypto, const std::string& id, KeyKind kind) const {
  try {
    const Member* found = nullptr;
    for (const auto& m : members_) {
      if (m.device.id == id) {
        found = &m;
        break;
      }
    }
    if (found == nullptr || found->removed) return {};
    if (kind == KeyKind::Old) {
      if (found->oldKey.size() != kOldKeyLen) return {};
      return found->oldKey;
    }
    if (kind != KeyKind::Identity || !validIdentity(found->identity) || !validIdentity(identity_)) return {};
    Bytes secret;
    if (!crypto.agree(privateKey_, found->identity, secret) || secret.size() != kOldKeyLen) {
      wipeBytes(secret);
      return {};
    }
    Bytes data;
    const char label[] = "mk group key";
    data.insert(data.end(), label, label + sizeof(label) - 1);
    const std::string& a = self_.id < id ? self_.id : id;
    const std::string& b = self_.id < id ? id : self_.id;
    data.insert(data.end(), a.begin(), a.end());
    data.insert(data.end(), b.begin(), b.end());
    Bytes out;
    const bool ok = crypto.hmacSha256(secret, data, out) && out.size() == kOldKeyLen;
    wipeBytes(secret);
    wipeBytes(data);
    if (!ok) {
      wipeBytes(out);
      return {};
    }
    return out;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return {};
  }
}

KeyKind Group::keyKind(const std::string& id) const {
  for (const auto& m : members_) {
    if (m.device.id == id && !m.removed && validIdentity(m.identity)) return KeyKind::Identity;
  }
  return KeyKind::Old;
}

bool Group::joined(const Device& peer, const Bytes& identity) {
  try {
    if (!validId(peer.id) || !validName(peer.name) || !validIdentity(identity) || peer.id == self_.id) {
      return false;
    }
    auto liveCount = [this]() {
      std::size_t n = 0;
      for (const auto& m : members_) {
        if (!m.removed) ++n;
      }
      return n;
    };
    Member* found = nullptr;
    for (auto& m : members_) {
      if (m.device.id == peer.id) {
        found = &m;
        break;
      }
    }
    bool changed = false;
    if (found == nullptr) {
      if (liveCount() >= kMaxMembers) return false;
      Member n;
      n.device = peer;
      n.version = 1;
      n.identity = identity;
      auto it = members_.begin();
      while (it != members_.end() && it->device.id < n.device.id) ++it;
      members_.insert(it, std::move(n));
      changed = true;
    } else if (found->removed) {
      if (liveCount() >= kMaxMembers || found->version >= kMaxVersion) return false;
      found->removed = false;
      ++found->version;
      found->device = peer;
      found->identity = identity;
      wipeBytes(found->oldKey);
      changed = true;
    } else {
      if (found->device.name != peer.name || found->identity != identity || !found->oldKey.empty()) changed = true;
      if (found->identity != identity) {
        if (found->version >= kMaxVersion) return false;
        ++found->version;
      }
      found->device = peer;
      found->identity = identity;
      wipeBytes(found->oldKey);
    }
    if (removed_) {
      if (version_ >= kMaxVersion) return false;
      ++version_;
      removed_ = false;
      changed = true;
    }
    return changed;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return false;
  }
}

bool Group::seen(const Device& peer, const Bytes& identity) {
  try {
    if (!validIdentity(identity)) return false;
    for (auto& m : members_) {
      if (m.device.id != peer.id) continue;
      if (m.removed || !m.identity.empty()) return false;
      m.identity = identity;
      return true;
    }
    return false;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return false;
  }
}

bool Group::remove(const std::string& id) {
  try {
    std::size_t gone = 0;
    Member* found = nullptr;
    for (auto& m : members_) {
      if (m.removed) ++gone;
      if (m.device.id == id) found = &m;
    }
    if (found == nullptr || found->removed || gone >= kMaxRemoved || found->version >= kMaxVersion) return false;
    ++found->version;
    found->removed = true;
    wipeString(found->device.name);
    wipeBytes(found->identity);
    wipeBytes(found->oldKey);
    return true;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return false;
  }
}

Bytes Group::leave() {
  try {
    std::size_t live = 0;
    for (const auto& m : members_) {
      if (!m.removed) ++live;
    }
    if (version_ < kMaxVersion) ++version_;
    removed_ = true;
    Bytes out;
    if (live > 0) out = list();
    for (auto& m : members_) {
      wipeBytes(m.identity);
      wipeBytes(m.oldKey);
    }
    members_.clear();
    return out;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return {};
  }
}

Bytes Group::list() const {
  try {
    struct Item {
      std::string id;
      std::uint32_t version = 1;
      bool removed = false;
      std::string name;
      Bytes identity;
    };
    std::vector<Item> items;
    if (validIdentity(identity_)) {
      Item self;
      self.id = self_.id;
      self.version = version_;
      self.removed = removed_;
      self.name = self_.name;
      self.identity = identity_;
      items.push_back(std::move(self));
    }
    for (const auto& m : members_) {
      if (m.removed) {
        Item it;
        it.id = m.device.id;
        it.version = m.version;
        it.removed = true;
        items.push_back(std::move(it));
      } else if (validIdentity(m.identity)) {
        Item it;
        it.id = m.device.id;
        it.version = m.version;
        it.name = m.device.name;
        it.identity = m.identity;
        items.push_back(std::move(it));
      }
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.id < b.id; });
    Bytes out;
    out.push_back(kListFormat);
    appendU16(out, static_cast<std::uint16_t>(items.size()));
    for (const auto& it : items) {
      out.insert(out.end(), it.id.begin(), it.id.end());
      appendU32(out, it.version);
      out.push_back(it.removed ? 1 : 0);
      if (!it.removed) {
        out.push_back(static_cast<std::uint8_t>(it.name.size()));
        out.insert(out.end(), it.name.begin(), it.name.end());
        out.insert(out.end(), it.identity.begin(), it.identity.end());
      }
    }
    return out;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return {};
  }
}

Group::Merge Group::merge(const std::string& from, const Bytes& list) {
  Merge result;
  try {
    Group next = *this;
    const Member* sender = nullptr;
    for (const auto& m : next.members_) {
      if (m.device.id == from) {
        sender = &m;
        break;
      }
    }
    if (sender == nullptr || sender->removed) return result;

    std::vector<Parsed> entries;
    if (!parseList(list, entries)) return result;
    result.valid = true;

    const Parsed* selfEntry = nullptr;
    for (const auto& e : entries) {
      if (e.id == next.self_.id) {
        selfEntry = &e;
        break;
      }
    }
    if (selfEntry != nullptr && selfEntry->removed && selfEntry->version >= next.version_) {
      next.version_ = selfEntry->version;
      next.removed_ = true;
      for (auto& m : next.members_) {
        wipeBytes(m.identity);
        wipeBytes(m.oldKey);
      }
      next.members_.clear();
      result.changed = true;
      result.left = true;
      wipeParsedList(entries);
      *this = std::move(next);
      return result;
    }

    auto liveCount = [&next]() {
      std::size_t n = 0;
      for (const auto& m : next.members_) {
        if (!m.removed) ++n;
      }
      return n;
    };
    auto goneCount = [&next]() {
      std::size_t n = 0;
      for (const auto& m : next.members_) {
        if (m.removed) ++n;
      }
      return n;
    };

    for (const auto& incoming : entries) {
      if (incoming.id == next.self_.id) continue;
      Member* found = nullptr;
      for (auto& m : next.members_) {
        if (m.device.id == incoming.id) {
          found = &m;
          break;
        }
      }
      if (found == nullptr) {
        if (incoming.removed) {
          if (goneCount() >= kMaxRemoved) continue;
        } else if (liveCount() >= kMaxMembers) {
          continue;
        }
        Member n;
        n.device.id = incoming.id;
        n.device.name = incoming.name;
        n.version = incoming.version;
        n.removed = incoming.removed;
        n.identity = incoming.identity;
        auto it = next.members_.begin();
        while (it != next.members_.end() && it->device.id < n.device.id) ++it;
        next.members_.insert(it, std::move(n));
        result.changed = true;
        continue;
      }
      if (incoming.version < found->version) continue;
      if (incoming.removed && !found->removed && goneCount() >= kMaxRemoved) {
        // No room to remember it, but it must not stay.
        wipeBytes(found->identity);
        wipeBytes(found->oldKey);
        next.members_.erase(next.members_.begin() + (found - next.members_.data()));
        result.changed = true;
        continue;
      }
      if (!incoming.removed && found->removed && liveCount() >= kMaxMembers) continue;
      if (incoming.version > found->version) {
        const bool identityChanged =
            !found->identity.empty() && found->identity != incoming.identity;
        found->version = incoming.version;
        found->removed = incoming.removed;
        if (incoming.removed) {
          wipeString(found->device.name);
          wipeBytes(found->identity);
          wipeBytes(found->oldKey);
        } else {
          found->device.name = incoming.name;
          found->identity = incoming.identity;
          if (identityChanged) wipeBytes(found->oldKey);
        }
        result.changed = true;
        continue;
      }
      if (incoming.removed) {
        if (!found->removed) {
          found->removed = true;
          wipeString(found->device.name);
          wipeBytes(found->identity);
          wipeBytes(found->oldKey);
          result.changed = true;
        }
        continue;
      }
      if (found->removed) continue;
      if (found->identity.empty()) {
        found->identity = incoming.identity;
        result.changed = true;
      }
      const bool different = found->identity != incoming.identity || found->device.name != incoming.name;
      if (!different) continue;
      int order = cmpBytes(incoming.identity, found->identity);
      if (order == 0) order = cmpName(incoming.name, found->device.name);
      if (order > 0) {
        const bool identityChanged =
            !found->identity.empty() && found->identity != incoming.identity;
        found->device.name = incoming.name;
        found->identity = incoming.identity;
        if (identityChanged) wipeBytes(found->oldKey);
        result.changed = true;
      }
    }

    if (selfEntry != nullptr && !selfEntry->removed) {
      if (selfEntry->version > next.version_ && selfEntry->name == next.self_.name &&
          selfEntry->identity == next.identity_) {
        next.version_ = selfEntry->version;
        result.changed = true;
      } else if (selfEntry->version >= next.version_ &&
                 (selfEntry->name != next.self_.name || selfEntry->identity != next.identity_)) {
        if (selfEntry->version < kMaxVersion) {
          next.version_ = selfEntry->version + 1;
          result.changed = true;
        }
      }
    }

    if (selfEntry != nullptr && !selfEntry->removed && selfEntry->identity == next.identity_) {
      for (auto& m : next.members_) {
        if (m.device.id == from && !m.removed && validIdentity(m.identity) && !m.oldKey.empty()) {
          wipeBytes(m.oldKey);
          result.changed = true;
          break;
        }
      }
    }

    wipeParsedList(entries);
    *this = std::move(next);
    return result;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return {};
  }
}

}  // namespace mk::sync
