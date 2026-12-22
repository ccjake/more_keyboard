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
    Words,   // `data` is a message for UserWords::receive (protocol 3 only)
    Failed,  // the channel is dead; close the connection
    Image,   // `data` is a complete PNG or JPEG (protocol 4 only)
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
// Protocol 3 adds the user's words, 4 adds images. A device still talks to older
// ones: it accepts all three, and when it opens a connection that the other side
// drops before anything arrives, it tries again with the protocol before.
inline constexpr int kProtocolImages = 4;
inline constexpr int kProtocolWords = 3;
inline constexpr int kProtocolOld = 2;

class Channel {
 public:
  // Returns the 32 byte key of a member (Group::key), or nothing.
  using KeyLookup = std::function<Bytes(const std::string& deviceId, KeyKind kind)>;

  // The device that opened the connection. Without `pair`, `peerId` must be a
  // paired device, and any other device that answers is refused.
  // `protocol`: kProtocolImages, or an older one for a device that dropped it.
  static Channel connect(Crypto& crypto, Self self, std::string peerId, KeyKind kind, KeyLookup keys,
                         int protocol = kProtocolImages);
  static Channel pair(Crypto& crypto, Self self, int protocol = kProtocolImages);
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
  Output sendWords(const Bytes& message);  // ignored unless ready, words() and 1..kMaxText bytes


  // An image goes out in parts, so that other messages do not wait for it. While
  // imagePending, call sendImagePart whenever there is room to send. A text that
  // is sent or received ends an unfinished image: it is newer.
  bool startImage(std::shared_ptr<const Bytes> image);  // false unless ready, images() and usableImage
  bool imagePending() const;
  Output sendImagePart();
  void dropImages();  // unfinished ones in both directions: something newer was copied

  bool ready() const;
  bool failed() const;
  // Both sides speak protocol 3 or later (known once ready).
  bool words() const;
  bool images() const;  // the same for protocol 4
  int protocol() const;  // 0 until ready
  // Nothing at all came from the other side yet (for the retry with protocol 2).
  bool silent() const;

 private:
  struct Impl;
  explicit Channel(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// Decides what is passed on, so that two devices never send a text back and forth.
class ClipboardGate {
 public:
  // The user copied something here. True: send it to every ready connection.
  // `missed`: the members without a ready connection now; catchUp gives them the text later.
  bool onLocal(std::string_view text, bool sensitive, std::vector<std::string> missed = {});
  // A text arrived. True: put it on the clipboard.
  bool onRemote(std::string_view text);
  // A connection to `peer` became ready. Not empty: the text the user copied here while
  // `peer` was away, still the newest; send it. Only once, and only for the newest copy:
  // a newer copy here, a sensitive one or a text from another device cancels it.
  std::string catchUp(const std::string& peer);

  // The same for images; text and images replace each other. An image must be usableImage.
  bool onLocalImage(std::shared_ptr<const Bytes> image, std::vector<std::string> missed = {});
  bool onRemoteImage(const Bytes& image);
  bool catchUpImage(const std::string& peer);  // true: send localImage()
  std::shared_ptr<const Bytes> localImage() const { return image_; }

  // A connection ended so soon after a text went to `peer` that nobody knows whether it
  // arrived. If the newest copy is a local one, `peer` gets it again.
  void lost(const std::string& peer);

 private:
  bool takeMissed(const std::string& peer);

  std::string current_;  // what both clipboards hold, as far as known
  std::shared_ptr<const Bytes> image_;  // or this image, copied here
  std::size_t imageHash_ = 0;           // of image_ or of an image from another device; 0: a text
  bool local_ = false;   // current_ was copied here
  std::vector<std::string> missed_;  // members that have not got current_, a local copy
};

}  // namespace mk::sync
