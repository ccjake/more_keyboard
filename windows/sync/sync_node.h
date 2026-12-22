// Connections to other devices in the local network. One thread of its own.
#pragma once

#include "device_store.h"
#include "mk/sync.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace mk::win {

struct SyncCallbacks {  // all run on the node's thread and must return quickly
  std::function<void(const std::string& text)> text;  // put it on the clipboard
  std::function<void(mk::sync::Bytes image)> image;  // the same for a PNG or JPEG
  std::function<void(std::uint64_t pairing, const std::string& code, const mk::sync::Device& peer)> code;
  std::function<void(std::uint64_t pairing, bool success)> pairingEnded;
  std::function<void()> devicesChanged;  // members or connected devices changed
};

class WordStore;

class SyncNode {
 public:
  // While the node runs, only the node may change `store`.
  SyncNode(mk::sync::Crypto& crypto, DeviceStore& store, SyncCallbacks callbacks, WordStore* words = nullptr);
  ~SyncNode();

  // Listens on `address` (IPv4). Port 0 chooses a free one.
  bool start(const std::string& address, std::uint16_t port);
  void stop();  // closes everything; callable twice
  std::uint16_t port() const;

  // All of these may be called from any thread.
  void allowPairing(bool allow);  // off at first, and off again after one pairing
  std::uint64_t pair(const std::string& address, std::uint16_t port);
  void answer(std::uint64_t pairing, bool sameCode);
  void deviceFound(const std::string& deviceId, const std::string& address, std::uint16_t port);
  void remove(const std::string& deviceId);  // from the group, on all devices
  void leave();                              // the group, with this device
  void localText(const std::string& text, bool sensitive);
  void localImage(std::shared_ptr<const mk::sync::Bytes> image);  // PNG or JPEG, see usableImage
  void wordsChanged();
  void syncWords(bool enabled);
  void syncImages(bool enabled);  // on at first; off: none goes out and none is taken
  std::vector<std::string> connected() const;  // ids

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
