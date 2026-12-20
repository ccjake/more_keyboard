// Clipboard sync: protocol between two devices. No network, no threads and no
// platform calls; the caller moves the bytes. See docs/ARCHITECTURE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mk::sync {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::size_t kMaxText = 256 * 1024;  // UTF-8 bytes
inline constexpr std::size_t kMaxName = 64;          // UTF-8 bytes
inline constexpr std::size_t kMaxFrame = kMaxText + 1024;

// Provided by each platform with its own library. Every function returns false
// on failure and then leaves no usable output.
class Crypto {
 public:
  virtual ~Crypto() = default;
  virtual bool random(std::size_t size, Bytes& out) = 0;
  virtual bool sha256(const Bytes& data, Bytes& out) = 0;
  virtual bool hmacSha256(const Bytes& key, const Bytes& data, Bytes& out) = 0;
  // ECDH on P-256. Public keys: 65 bytes, 0x04 || x || y, big endian. The
  // private key has any format that the same object understands.
  virtual bool generateKeyPair(Bytes& privateKey, Bytes& publicKey) = 0;
  // The x coordinate, 32 bytes, big endian. Fails for a point not on the curve.
  virtual bool agree(const Bytes& privateKey, const Bytes& peerPublic, Bytes& secret) = 0;
  // AES-256-GCM: 32 byte key, 12 byte nonce; output is ciphertext || 16 byte tag.
  virtual bool seal(const Bytes& key, const Bytes& nonce, const Bytes& extra, const Bytes& plain,
                    Bytes& out) = 0;
  virtual bool open(const Bytes& key, const Bytes& nonce, const Bytes& extra, const Bytes& sealed,
                    Bytes& out) = 0;
};

struct Device {
  std::string id;    // 32 lower case hex digits, fixed for an installation
  std::string name;  // shown to the user
};

struct Self {
  Device device;
  Bytes identity;  // public key, 65 bytes, fixed for an installation
};

// What proves that two members know each other.
enum class KeyKind : std::uint8_t {
  Old = 0,       // a key from a pairing before there were groups
  Identity = 2,  // follows from the key pairs of both devices
};

struct Event {
  enum class Kind {
    Code,    // pairing: show `text` (6 digits) and `peer`; the user compares both screens
    Paired,  // pairing confirmed on both sides; `data` is the identity of `peer`
    Ready,   // texts can be sent to `peer`, which is proven now; `data` is its identity
    Text,    // `text` was received
    Group,   // `data` is the list of a member, for Group::merge
    Failed,  // the channel is dead; close the connection
  };
  Kind kind = Kind::Failed;
  std::string text;
  Device peer;
  Bytes data;
};

struct Output {
  Bytes send;  // for the other device, may be empty
  std::vector<Event> events;
};

// One connection. After a failure it sends and reports nothing any more.
class Channel {
 public:
  // Returns the 32 byte key of a member (Group::key), or nothing.
  using KeyLookup = std::function<Bytes(const std::string& deviceId, KeyKind kind)>;

  // The device that opened the connection. Without `pair`, `peerId` must be a
  // paired device, and any other device that answers is refused.
  static Channel connect(Crypto& crypto, Self self, std::string peerId, KeyKind kind, KeyLookup keys);
  static Channel pair(Crypto& crypto, Self self);
  // The device that accepted it. Pairing requests fail unless `allowPairing`.
  static Channel accept(Crypto& crypto, Self self, KeyLookup keys, bool allowPairing);

  Channel(Channel&&) noexcept;
  Channel& operator=(Channel&&) noexcept;
  ~Channel();

  Output start();  // call once, before anything else
  Output receive(const std::uint8_t* data, std::size_t size);  // any split of the stream
  Output confirm(bool sameCode);  // the user's answer to Event::Code
  Output sendText(std::string_view text);  // ignored unless ready, valid UTF-8 and 1..kMaxText
  Output sendGroup(const Bytes& list);     // ignored unless ready and 1..kMaxText bytes

  bool ready() const;
  bool failed() const;

 private:
  struct Impl;
  explicit Channel(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// Decides what is passed on, so that two devices never send a text back and forth.
class ClipboardGate {
 public:
  // The user copied something here. True: send it.
  bool onLocal(std::string_view text, bool sensitive);
  // A text arrived. True: put it on the clipboard.
  bool onRemote(std::string_view text);

 private:
  std::string current_;  // what both clipboards hold, as far as known
};

}  // namespace mk::sync
