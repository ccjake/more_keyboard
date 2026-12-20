// This device and its group in a file, encrypted for the current Windows user
// (DPAPI).
#pragma once

#include "mk/group.h"

#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mk::win {

class DeviceStore {  // can be used from several threads
 public:
  // Creates an identity if the file does not exist. A damaged file is never
  // overwritten: ok() is false then.
  // A file of the older version is converted. `crypto` must live as long.
  DeviceStore(std::wstring file, mk::sync::Crypto& crypto);
  bool ok() const { return ok_; }

  const mk::sync::Self& self() const { return self_; }
  std::vector<mk::sync::Device> members() const;
  bool isMember(const std::string& id) const;

  // As in Group. A change is written to the file first; if that fails, nothing
  // changes. joined() is true if the device is a member afterwards.
  mk::sync::Bytes key(const std::string& id, mk::sync::KeyKind kind) const;
  mk::sync::KeyKind keyKind(const std::string& id) const;
  bool joined(const mk::sync::Device& peer, const mk::sync::Bytes& identity);
  bool seen(const mk::sync::Device& peer, const mk::sync::Bytes& identity);
  bool remove(const std::string& id);
  mk::sync::Bytes leave();
  mk::sync::Bytes list() const;
  mk::sync::Group::Merge merge(const std::string& from, const mk::sync::Bytes& list);

 private:
  bool save(const mk::sync::Group& group) const;

  mk::sync::Crypto& crypto_;
  mutable std::mutex mu_;  // for group_; the rest never changes
  std::wstring file_;
  bool ok_ = false;
  mk::sync::Self self_;
  std::optional<mk::sync::Group> group_;
};

}  // namespace mk::win
