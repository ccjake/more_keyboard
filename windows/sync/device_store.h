// This device's identity and the keys of paired devices, encrypted for the
// current Windows user (DPAPI).
#pragma once

#include "mk/sync.h"

#include <mutex>
#include <string>
#include <vector>

namespace mk::win {

class DeviceStore {  // can be used from several threads
 public:
  // Creates an identity if the file does not exist. A damaged file is never
  // overwritten: ok() is false then.
  DeviceStore(std::wstring file, mk::sync::Crypto& crypto);
  bool ok() const { return ok_; }

  const mk::sync::Device& self() const { return self_; }
  mk::sync::Bytes key(const std::string& deviceId) const;  // empty if not paired
  std::vector<mk::sync::Device> paired() const;
  bool add(const mk::sync::Device& device, const mk::sync::Bytes& key);  // replaces an older entry
  bool remove(const std::string& deviceId);

 private:
  struct Entry {
    mk::sync::Device device;
    mk::sync::Bytes key;
  };
  bool save(const std::vector<Entry>& entries) const;

  mutable std::mutex mu_;  // for entries_; the rest never changes
  std::wstring file_;
  bool ok_ = false;
  mk::sync::Device self_;
  std::vector<Entry> entries_;
};

}  // namespace mk::win
