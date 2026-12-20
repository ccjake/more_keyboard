// The devices that sync with each other. A new device is confirmed on one
// member only; the members pass the list on. No network, threads or files.
#pragma once

#include "mk/sync.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mk::sync {

inline constexpr std::size_t kMaxMembers = 32;    // without this device
inline constexpr std::size_t kMaxRemoved = 256;   // remembered, so that nobody brings them back
inline constexpr std::uint32_t kMaxVersion = 1000000000;

// This device, its private key and what it knows of the others. A value: copy
// it, change the copy, store it, and only then replace the original.
class Group {
 public:
  // A device on its own, with a new key pair.
  static std::optional<Group> create(Crypto& crypto, Device self);
  // The result of save(), or the older format (see docs), which gets a new key
  // pair. Nothing if it is damaged.
  static std::optional<Group> load(Crypto& crypto, const Bytes& stored);
  Bytes save() const;

  Group(const Group&);
  Group(Group&&) noexcept;
  Group& operator=(const Group&);
  Group& operator=(Group&&) noexcept;
  ~Group();  // wipes the keys

  Self self() const;
  std::vector<Device> members() const;  // the others, sorted by id

  // For Channel. Empty if the device is not a member or has no key of that kind.
  Bytes key(Crypto& crypto, const std::string& id, KeyKind kind) const;
  // For an outgoing connection: Identity if the public key of `id` is known.
  KeyKind keyKind(const std::string& id) const;

  // All of these return true if something changed and must be stored.

  // After Event::Paired. Also a device that was removed before.
  bool joined(const Device& peer, const Bytes& identity);
  // After Event::Ready: learns the public key of a member from the older format.
  bool seen(const Device& peer, const Bytes& identity);
  bool remove(const std::string& id);
  // This device leaves. Returns the list for the others; empty if there are none.
  Bytes leave();

  // What every member sends to every other one after Event::Ready and after a
  // change. The same knowledge gives the same bytes.
  Bytes list() const;

  struct Merge {
    bool valid = false;    // false: nothing was changed, close the connection
    bool changed = false;  // store it and send list() to the other connected members
    bool left = false;     // this device was removed; it has no members any more
  };
  // `from` is the member that sent the list.
  Merge merge(const std::string& from, const Bytes& list);

 private:
  struct Member {
    Device device;
    std::uint32_t version = 1;
    bool removed = false;
    Bytes identity;  // empty: not known yet
    Bytes oldKey;    // from the older format, until the other device knows our public key
  };
  Group() = default;
  Device self_;
  std::uint32_t version_ = 1;
  bool removed_ = false;
  Bytes privateKey_;
  Bytes identity_;
  std::vector<Member> members_;  // sorted by id, with the removed ones
};

}  // namespace mk::sync
