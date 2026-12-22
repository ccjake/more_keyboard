#include "mk/sync.h"

#include "mk/image_transfer.h"
#include "sync_util.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mk::sync {
namespace {

constexpr std::size_t kHandshakeMax = 1024;
constexpr std::size_t kPubLen = 65;
constexpr std::size_t kNonceLen = 32;
constexpr std::size_t kCommitLen = 32;
constexpr std::size_t kKeyLen = 32;
constexpr std::size_t kGcmNonceLen = 12;
constexpr std::size_t kTagLen = 16;
constexpr std::uint8_t kTypeHello = 1;
constexpr std::uint8_t kTypeReply = 2;
constexpr std::uint8_t kTypeOpen = 3;
constexpr std::uint8_t kTypeFinished = 4;
constexpr std::uint8_t kTypeConfirm = 5;
constexpr std::uint8_t kTypeText = 6;
constexpr std::uint8_t kTypeGroup = 7;
constexpr std::uint8_t kTypeWords = 8;
constexpr std::uint8_t kTypeImage = 9;
constexpr std::uint8_t kModeConnectOld = 0;
constexpr std::uint8_t kModePair = 1;
constexpr std::uint8_t kModeConnectIdentity = 2;
constexpr char kFinished[] = "mk finished";
constexpr char kConfirm[] = "mk confirm";

bool equalConst(const Bytes& a, const Bytes& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
  }
  return diff == 0;
}

bool usableText(std::string_view text) {
  return !text.empty() && text.size() <= kMaxText && validUtf8(text);
}

bool knownProtocol(int protocol) { return protocol >= kProtocolOld && protocol <= kProtocolImages; }

std::size_t hashOf(const Bytes& data) {
  const std::string_view view(reinterpret_cast<const char*>(data.data()), data.size());
  const std::size_t hash = std::hash<std::string_view>{}(view);
  return hash == 0 ? 1 : hash;
}

void appendU32(Bytes& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 24));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

std::uint32_t readU32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

void appendFrame(Bytes& out, std::uint8_t type, const Bytes& body) {
  const std::uint32_t len = static_cast<std::uint32_t>(1 + body.size());
  appendU32(out, len);
  out.push_back(type);
  out.insert(out.end(), body.begin(), body.end());
}

Bytes frameBytes(std::uint8_t type, const Bytes& body) {
  Bytes out;
  appendFrame(out, type, body);
  return out;
}

void appendRaw(Bytes& out, std::string_view s) {
  out.insert(out.end(), s.begin(), s.end());
}

bool take(const Bytes& body, std::size_t& i, std::size_t n, const std::uint8_t*& p) {
  if (i > body.size() || n > body.size() - i) return false;
  p = (n == 0 || body.empty()) ? nullptr : body.data() + i;
  i += n;
  return true;
}

bool takeIdentity(const Bytes& data, const char* prefix, Bytes& identity) {
  identity.clear();
  std::size_t n = 0;
  while (prefix[n] != '\0') ++n;
  if (data.size() != n + kIdentityLen) return false;
  for (std::size_t i = 0; i < n; ++i) {
    if (data[i] != static_cast<std::uint8_t>(prefix[i])) return false;
  }
  if (data[n] != 4) return false;
  identity.assign(data.begin() + static_cast<std::ptrdiff_t>(n), data.end());
  return true;
}

Bytes withIdentity(const char* prefix, const Bytes& identity) {
  Bytes out;
  appendRaw(out, prefix);
  out.insert(out.end(), identity.begin(), identity.end());
  return out;
}

std::uint8_t modeByte(KeyKind kind) {
  return kind == KeyKind::Identity ? kModeConnectIdentity : kModeConnectOld;
}

KeyKind kindFromMode(std::uint8_t mode) {
  return mode == kModeConnectIdentity ? KeyKind::Identity : KeyKind::Old;
}

std::string sixDigits(std::uint64_t v) {
  std::string s(6, '0');
  for (int i = 5; i >= 0; --i) {
    s[static_cast<std::size_t>(i)] = static_cast<char>('0' + static_cast<int>(v % 10));
    v /= 10;
  }
  return s;
}

bool hashOk(Crypto& crypto, const Bytes& data, Bytes& out) {
  out.clear();
  return crypto.sha256(data, out) && out.size() == kKeyLen;
}

bool hmacOk(Crypto& crypto, const Bytes& key, const Bytes& data, Bytes& out) {
  out.clear();
  return crypto.hmacSha256(key, data, out) && out.size() == kKeyLen;
}

}  // namespace

struct Channel::Impl {
  enum class Role { Initiator, Responder };
  enum class Mode { Connect, Pair };
  enum class Phase {
    Idle,
    WaitHello,
    WaitReply,
    WaitOpen,
    WaitPeerSeal,
    WaitUser,
    Ready,
    Failed
  };

  Crypto& crypto;
  Role role;
  Mode mode;
  KeyKind keyKind = KeyKind::Old;
  Self self;
  std::string peerId;
  KeyLookup keys;
  bool allowPairing = false;
  int protocol = 0;

  Phase phase = Phase::Idle;
  bool started = false;
  bool failed = false;
  bool ready = false;
  bool receivedAny = false;
  bool keysReady = false;
  bool userAnswered = false;
  bool sentConfirm = false;
  bool gotConfirm = false;
  bool sendOverflow = false;
  bool recvOverflow = false;
  std::uint64_t sendCounter = 0;
  std::uint64_t recvCounter = 0;

  Device peer;
  Bytes peerIdentity;
  Bytes inbuf;
  Bytes priv;
  Bytes pub;
  Bytes nonce;
  Bytes commit;
  Bytes peerPub;
  Bytes peerNonce;
  Bytes pairedKey;
  Bytes helloFrame;
  Bytes replyFrame;
  Bytes openFrame;
  Bytes sendKey;
  Bytes recvKey;
  Bytes codeBlock;
  ImageSender imageOut;
  ImageReceiver imageIn;

  Impl(Crypto& c, Role r, Mode m, KeyKind kind, Self s, std::string pid, KeyLookup k, bool allow,
       int proto)
      : crypto(c),
        role(r),
        mode(m),
        keyKind(kind),
        self(std::move(s)),
        peerId(std::move(pid)),
        keys(std::move(k)),
        allowPairing(allow),
        protocol(proto) {}

  ~Impl() { wipeAll(); }

  void wipeHandshakeSecrets() {
    wipeBytes(priv);
    wipeBytes(nonce);
    wipeBytes(commit);
    wipeBytes(peerNonce);
    wipeBytes(pairedKey);
    wipeBytes(helloFrame);
    wipeBytes(replyFrame);
    wipeBytes(openFrame);
  }

  void wipeAll() {
    wipeHandshakeSecrets();
    wipeBytes(pub);
    wipeBytes(peerPub);
    wipeBytes(peerIdentity);
    wipeBytes(sendKey);
    wipeBytes(recvKey);
    wipeBytes(codeBlock);
    wipeBytes(inbuf);
    imageOut.cancel();
    imageIn.reset();
  }

  Output fail(Output out) {
    if (!failed) {
      failed = true;
      ready = false;
      phase = Phase::Failed;
      wipeAll();
      Event e;
      e.kind = Event::Kind::Failed;
      out.events.push_back(std::move(e));
    }
    return out;
  }

  bool lookupKey(const std::string& id, KeyKind kind, Bytes& out) {
    out.clear();
    if (!keys) return false;
    out = keys(id, kind);
    if (out.size() != kKeyLen) {
      wipeBytes(out);
      return false;
    }
    return true;
  }

  void makeNonce(std::uint64_t counter, Bytes& nonceOut) const {
    nonceOut.assign(kGcmNonceLen, 0);
    for (int i = 0; i < 8; ++i) {
      nonceOut[static_cast<std::size_t>(11 - i)] =
          static_cast<std::uint8_t>(counter >> (8 * i));
    }
  }

  bool sealFrame(std::uint8_t type, const Bytes& plain, Bytes& send) {
    if (sendOverflow || sendKey.size() != kKeyLen) return false;
    Bytes nonce12;
    makeNonce(sendCounter, nonce12);
    Bytes body;
    Bytes header;
    const std::uint32_t len = static_cast<std::uint32_t>(1 + plain.size() + kTagLen);
    appendU32(header, len);
    header.push_back(type);
    if (!crypto.seal(sendKey, nonce12, header, plain, body) || body.size() != plain.size() + kTagLen) {
      wipeBytes(nonce12);
      wipeBytes(body);
      return false;
    }
    send.insert(send.end(), header.begin(), header.end());
    send.insert(send.end(), body.begin(), body.end());
    wipeBytes(nonce12);
    wipeBytes(body);
    if (sendCounter == std::numeric_limits<std::uint64_t>::max()) {
      sendOverflow = true;
    } else {
      ++sendCounter;
    }
    return true;
  }

  bool openSealed(const Bytes& header, const Bytes& body, Bytes& plain) {
    plain.clear();
    if (recvOverflow || recvKey.size() != kKeyLen) return false;
    if (body.size() < kTagLen) return false;
    Bytes nonce12;
    makeNonce(recvCounter, nonce12);
    const bool ok = crypto.open(recvKey, nonce12, header, body, plain);
    wipeBytes(nonce12);
    if (!ok) {
      wipeBytes(plain);
      return false;
    }
    if (recvCounter == std::numeric_limits<std::uint64_t>::max()) {
      recvOverflow = true;
    } else {
      ++recvCounter;
    }
    return true;
  }

  bool expand(const Bytes& prk, const char* label, Bytes& out) {
    Bytes info;
    for (const char* p = label; *p != '\0'; ++p) info.push_back(static_cast<std::uint8_t>(*p));
    info.push_back(0x01);
    const bool ok = hmacOk(crypto, prk, info, out);
    wipeBytes(info);
    return ok;
  }

  bool deriveKeys() {
    Bytes transcriptInput = helloFrame;
    transcriptInput.insert(transcriptInput.end(), replyFrame.begin(), replyFrame.end());
    transcriptInput.insert(transcriptInput.end(), openFrame.begin(), openFrame.end());
    Bytes transcript;
    if (!hashOk(crypto, transcriptInput, transcript)) {
      wipeBytes(transcriptInput);
      return false;
    }
    wipeBytes(transcriptInput);

    Bytes secret;
    if (!crypto.agree(priv, peerPub, secret) || secret.size() != kKeyLen) {
      wipeBytes(secret);
      wipeBytes(transcript);
      return false;
    }
    Bytes ikm = secret;
    wipeBytes(secret);
    if (mode == Mode::Connect) {
      if (pairedKey.size() != kKeyLen) {
        wipeBytes(ikm);
        wipeBytes(transcript);
        return false;
      }
      ikm.insert(ikm.end(), pairedKey.begin(), pairedKey.end());
    }
    Bytes prk;
    if (!hmacOk(crypto, transcript, ikm, prk)) {
      wipeBytes(ikm);
      wipeBytes(transcript);
      return false;
    }
    wipeBytes(ikm);
    wipeBytes(transcript);

    Bytes i2r;
    Bytes r2i;
    if (!expand(prk, "mk key i2r", i2r) || !expand(prk, "mk key r2i", r2i)) {
      wipeBytes(prk);
      wipeBytes(i2r);
      wipeBytes(r2i);
      return false;
    }
    if (role == Role::Initiator) {
      sendKey = std::move(i2r);
      recvKey = std::move(r2i);
    } else {
      sendKey = std::move(r2i);
      recvKey = std::move(i2r);
    }
    wipeBytes(i2r);
    wipeBytes(r2i);

    if (mode == Mode::Pair) {
      if (!expand(prk, "mk code", codeBlock)) {
        wipeBytes(prk);
        return false;
      }
    }
    wipeBytes(prk);
    wipeBytes(priv);
    wipeBytes(pairedKey);
    keysReady = true;
    return true;
  }

  bool pairingCode(std::string& out) const {
    if (codeBlock.size() < 8) return false;
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
      v = (v << 8) | codeBlock[static_cast<std::size_t>(i)];
    }
    out = sixDigits(v % 1000000);
    return true;
  }

  bool emitCode(Output& out) {
    Event e;
    e.kind = Event::Kind::Code;
    if (!pairingCode(e.text)) return false;
    e.peer = peer;
    out.events.push_back(std::move(e));
    wipeBytes(codeBlock);
    phase = Phase::WaitUser;
    return true;
  }

  bool emitPairedReady(Output& out) {
    if (!validIdentity(peerIdentity)) return false;
    Event paired;
    paired.kind = Event::Kind::Paired;
    paired.peer = peer;
    paired.data = peerIdentity;
    out.events.push_back(std::move(paired));
    Event readyEv;
    readyEv.kind = Event::Kind::Ready;
    readyEv.peer = peer;
    readyEv.data = peerIdentity;
    out.events.push_back(std::move(readyEv));
    ready = true;
    phase = Phase::Ready;
    return true;
  }

  bool emitReady(Output& out) {
    if (!validIdentity(peerIdentity)) return false;
    Event e;
    e.kind = Event::Kind::Ready;
    e.peer = peer;
    e.data = peerIdentity;
    out.events.push_back(std::move(e));
    ready = true;
    phase = Phase::Ready;
    return true;
  }

  bool parseNameId(const Bytes& body, std::size_t& i, Device& outDev) {
    const std::uint8_t* p = nullptr;
    if (!take(body, i, kIdLen, p)) return false;
    outDev.id.assign(reinterpret_cast<const char*>(p), kIdLen);
    if (!validId(outDev.id) || outDev.id == self.device.id) return false;
    if (!take(body, i, 1, p)) return false;
    const std::size_t nameLen = p[0];
    if (nameLen > kMaxName) return false;
    if (!take(body, i, nameLen, p)) return false;
    if (nameLen == 0) {
      outDev.name.clear();
    } else {
      outDev.name.assign(reinterpret_cast<const char*>(p), nameLen);
    }
    return validName(outDev.name);
  }

  bool handleHello(const Bytes& body, Output& out) {
    if (role != Role::Responder || phase != Phase::WaitHello) return false;
    std::size_t i = 0;
    const std::uint8_t* p = nullptr;
    if (!take(body, i, 4, p)) return false;
    if (p[0] != 'M' || p[1] != 'K' || p[2] != 'S' || p[3] != 'Y') return false;
    if (!take(body, i, 1, p)) return false;
    if (!knownProtocol(p[0])) return false;
    protocol = p[0];
    if (!take(body, i, 1, p)) return false;
    if (p[0] == kModeConnectOld || p[0] == kModeConnectIdentity) {
      mode = Mode::Connect;
      keyKind = kindFromMode(p[0]);
    } else if (p[0] == kModePair) {
      mode = Mode::Pair;
    } else {
      return false;
    }
    Device remote;
    if (!parseNameId(body, i, remote)) return false;
    if (!take(body, i, kCommitLen, p)) return false;
    commit.assign(p, p + kCommitLen);
    if (i != body.size()) return false;

    if (mode == Mode::Pair) {
      if (!allowPairing) return false;
    } else {
      if (!lookupKey(remote.id, keyKind, pairedKey)) return false;
    }
    peer = std::move(remote);

    if (!crypto.generateKeyPair(priv, pub) || pub.size() != kPubLen || pub[0] != 4) return false;
    nonce.clear();
    if (!crypto.random(kNonceLen, nonce) || nonce.size() != kNonceLen) return false;

    Bytes replyBody;
    appendRaw(replyBody, self.device.id);
    replyBody.push_back(static_cast<std::uint8_t>(self.device.name.size()));
    appendRaw(replyBody, self.device.name);
    replyBody.insert(replyBody.end(), pub.begin(), pub.end());
    replyBody.insert(replyBody.end(), nonce.begin(), nonce.end());
    replyFrame = frameBytes(kTypeReply, replyBody);
    out.send.insert(out.send.end(), replyFrame.begin(), replyFrame.end());
    wipeBytes(nonce);
    phase = Phase::WaitOpen;
    return true;
  }

  bool handleReply(const Bytes& body, Output& out) {
    if (role != Role::Initiator || phase != Phase::WaitReply) return false;
    std::size_t i = 0;
    Device remote;
    if (!parseNameId(body, i, remote)) return false;
    const std::uint8_t* p = nullptr;
    if (!take(body, i, kPubLen, p)) return false;
    if (p[0] != 4) return false;
    peerPub.assign(p, p + kPubLen);
    if (!take(body, i, kNonceLen, p)) return false;
    peerNonce.assign(p, p + kNonceLen);
    if (i != body.size()) return false;
    if (mode == Mode::Connect && remote.id != peerId) return false;
    peer = std::move(remote);

    Bytes openBody = pub;
    openBody.insert(openBody.end(), nonce.begin(), nonce.end());
    openFrame = frameBytes(kTypeOpen, openBody);
    out.send.insert(out.send.end(), openFrame.begin(), openFrame.end());

    if (!deriveKeys()) return false;
    wipeHandshakeSecrets();

    if (mode == Mode::Connect) {
      Bytes plain = withIdentity(kFinished, self.identity);
      if (!sealFrame(kTypeFinished, plain, out.send)) {
        wipeBytes(plain);
        return false;
      }
      wipeBytes(plain);
      phase = Phase::WaitPeerSeal;
    } else if (!emitCode(out)) {
      return false;
    }
    return true;
  }

  bool handleOpen(const Bytes& body, Output& out) {
    if (role != Role::Responder || phase != Phase::WaitOpen) return false;
    if (body.size() != kPubLen + kNonceLen) return false;
    if (body[0] != 4) return false;
    peerPub.assign(body.begin(), body.begin() + static_cast<std::ptrdiff_t>(kPubLen));
    peerNonce.assign(body.begin() + static_cast<std::ptrdiff_t>(kPubLen), body.end());

    Bytes commitInput;
    appendRaw(commitInput, "mk commit");
    commitInput.insert(commitInput.end(), peerPub.begin(), peerPub.end());
    commitInput.insert(commitInput.end(), peerNonce.begin(), peerNonce.end());
    Bytes expect;
    const bool hashed = hashOk(crypto, commitInput, expect);
    wipeBytes(commitInput);
    if (!hashed || !equalConst(expect, commit)) {
      wipeBytes(expect);
      return false;
    }
    wipeBytes(expect);

    if (!deriveKeys()) return false;
    wipeHandshakeSecrets();

    if (mode == Mode::Connect) {
      Bytes plain = withIdentity(kFinished, self.identity);
      if (!sealFrame(kTypeFinished, plain, out.send)) {
        wipeBytes(plain);
        return false;
      }
      wipeBytes(plain);
      phase = Phase::WaitPeerSeal;
    } else if (!emitCode(out)) {
      return false;
    }
    return true;
  }

  bool handleFinished(const Bytes& header, const Bytes& body, Output& out) {
    if (mode != Mode::Connect || phase != Phase::WaitPeerSeal || !keysReady) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    const bool match = takeIdentity(plain, kFinished, peerIdentity);
    wipeBytes(plain);
    if (!match) return false;
    return emitReady(out);
  }

  bool handleConfirm(const Bytes& header, const Bytes& body, Output& out) {
    if (mode != Mode::Pair || !keysReady) return false;
    if (phase != Phase::WaitUser && phase != Phase::WaitPeerSeal) return false;
    if (gotConfirm) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    const bool match = takeIdentity(plain, kConfirm, peerIdentity);
    wipeBytes(plain);
    if (!match) return false;
    gotConfirm = true;
    if (sentConfirm) return emitPairedReady(out);
    return true;
  }

  bool handleText(const Bytes& header, const Bytes& body, Output& out) {
    if (!ready || phase != Phase::Ready) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    if (plain.empty() || plain.size() > kMaxText) {
      wipeBytes(plain);
      return false;
    }
    std::string text(reinterpret_cast<const char*>(plain.data()), plain.size());
    wipeBytes(plain);
    if (!validUtf8(text)) {
      wipeString(text);
      return false;
    }
    Event e;
    e.kind = Event::Kind::Text;
    imageOut.cancel();
    imageIn.reset();
    e.text = std::move(text);
    out.events.push_back(std::move(e));
    return true;
  }

  bool handleGroup(const Bytes& header, const Bytes& body, Output& out) {
    if (!ready || phase != Phase::Ready) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    if (plain.empty() || plain.size() > kMaxText) {
      wipeBytes(plain);
      return false;
    }
    Event e;
    e.kind = Event::Kind::Group;
    e.data = std::move(plain);
    out.events.push_back(std::move(e));
    return true;
  }

  bool handleWords(const Bytes& header, const Bytes& body, Output& out) {
    if (!ready || phase != Phase::Ready || protocol < kProtocolWords) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    if (plain.empty() || plain.size() > kMaxText) {
      wipeBytes(plain);
      return false;
    }
    Event e;
    e.kind = Event::Kind::Words;
    e.data = std::move(plain);
    out.events.push_back(std::move(e));
    return true;
  }

  bool handleImage(const Bytes& header, const Bytes& body, Output& out) {
    if (!ready || phase != Phase::Ready || protocol < kProtocolImages) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    Event e;
    e.kind = Event::Kind::Image;
    const ImageReceiver::Result result = imageIn.take(plain, e.data);
    wipeBytes(plain);
    if (result == ImageReceiver::Result::Done) out.events.push_back(std::move(e));
    return result != ImageReceiver::Result::Bad;
  }

  bool handleFrame(std::uint8_t type, const Bytes& header, const Bytes& body, Output& out) {
    switch (type) {
      case kTypeHello:
        helloFrame = header;
        helloFrame.insert(helloFrame.end(), body.begin(), body.end());
        return handleHello(body, out);
      case kTypeReply:
        replyFrame = header;
        replyFrame.insert(replyFrame.end(), body.begin(), body.end());
        return handleReply(body, out);
      case kTypeOpen:
        openFrame = header;
        openFrame.insert(openFrame.end(), body.begin(), body.end());
        return handleOpen(body, out);
      case kTypeFinished:
        return handleFinished(header, body, out);
      case kTypeConfirm:
        return handleConfirm(header, body, out);
      case kTypeText:
        return handleText(header, body, out);
      case kTypeGroup:
        return handleGroup(header, body, out);
      case kTypeWords:
        return handleWords(header, body, out);
      case kTypeImage:
        return handleImage(header, body, out);
      default:
        return false;
    }
  }

  Output start() {
    Output out;
    if (failed) return out;
    if (started) return out;
    started = true;
    if (!validId(self.device.id) || !validName(self.device.name) || !validIdentity(self.identity)) {
      return fail(std::move(out));
    }
    if (role == Role::Initiator) {
      if (!knownProtocol(protocol)) return fail(std::move(out));
      if (mode == Mode::Connect) {
        if (keyKind != KeyKind::Old && keyKind != KeyKind::Identity) return fail(std::move(out));
        if (!validId(peerId) || peerId == self.device.id) return fail(std::move(out));
        if (!lookupKey(peerId, keyKind, pairedKey)) return fail(std::move(out));
      }
      if (!crypto.generateKeyPair(priv, pub) || pub.size() != kPubLen || pub[0] != 4) {
        return fail(std::move(out));
      }
      nonce.clear();
      if (!crypto.random(kNonceLen, nonce) || nonce.size() != kNonceLen) return fail(std::move(out));
      Bytes commitInput;
      appendRaw(commitInput, "mk commit");
      commitInput.insert(commitInput.end(), pub.begin(), pub.end());
      commitInput.insert(commitInput.end(), nonce.begin(), nonce.end());
      if (!hashOk(crypto, commitInput, commit)) {
        wipeBytes(commitInput);
        return fail(std::move(out));
      }
      wipeBytes(commitInput);

      Bytes helloBody;
      appendRaw(helloBody, "MKSY");
      helloBody.push_back(static_cast<std::uint8_t>(protocol));
      helloBody.push_back(mode == Mode::Pair ? kModePair : modeByte(keyKind));
      appendRaw(helloBody, self.device.id);
      helloBody.push_back(static_cast<std::uint8_t>(self.device.name.size()));
      appendRaw(helloBody, self.device.name);
      helloBody.insert(helloBody.end(), commit.begin(), commit.end());
      helloFrame = frameBytes(kTypeHello, helloBody);
      out.send = helloFrame;
      phase = Phase::WaitReply;
    } else {
      phase = Phase::WaitHello;
    }
    return out;
  }

  Output receive(const std::uint8_t* data, std::size_t size) {
    Output out;
    if (failed) return out;
    if (!started) return out;
    if (size > 0 && data == nullptr) return fail(std::move(out));
    if (size > 0) {
      receivedAny = true;
      inbuf.insert(inbuf.end(), data, data + size);
    }

    while (!failed) {
      if (inbuf.size() < 4) break;
      const std::uint32_t len = readU32(inbuf.data());
      if (len < 1 || len > kMaxFrame) return fail(std::move(out));
      if (!ready && len > kHandshakeMax) return fail(std::move(out));
      const std::size_t frameLen = 4 + static_cast<std::size_t>(len);
      if (inbuf.size() < frameLen) break;

      const std::uint8_t type = inbuf[4];
      Bytes header(inbuf.begin(), inbuf.begin() + 5);
      Bytes body(inbuf.begin() + 5, inbuf.begin() + static_cast<std::ptrdiff_t>(frameLen));
      inbuf.erase(inbuf.begin(), inbuf.begin() + static_cast<std::ptrdiff_t>(frameLen));
      if (!handleFrame(type, header, body, out)) {
        wipeBytes(header);
        wipeBytes(body);
        return fail(std::move(out));
      }
      wipeBytes(header);
      wipeBytes(body);
    }
    return out;
  }

  Output confirm(bool sameCode) {
    Output out;
    if (failed) return out;
    if (mode != Mode::Pair || !keysReady || userAnswered) return out;
    if (phase != Phase::WaitUser && phase != Phase::WaitPeerSeal) return out;
    userAnswered = true;
    if (!sameCode) return fail(std::move(out));
    Bytes plain = withIdentity(kConfirm, self.identity);
    if (!sealFrame(kTypeConfirm, plain, out.send)) {
      wipeBytes(plain);
      return fail(std::move(out));
    }
    wipeBytes(plain);
    sentConfirm = true;
    if (gotConfirm) {
      if (!emitPairedReady(out)) return fail(std::move(out));
    } else {
      phase = Phase::WaitPeerSeal;
    }
    return out;
  }

  Output sendText(std::string_view text) {
    Output out;
    if (failed || !ready) return out;
    if (!usableText(text)) return out;
    imageOut.cancel();
    imageIn.reset();
    Bytes plain(text.begin(), text.end());
    if (!sealFrame(kTypeText, plain, out.send)) {
      wipeBytes(plain);
      return fail(std::move(out));
    }
    wipeBytes(plain);
    return out;
  }

  Output sendImagePart() {
    Output out;
    if (failed || !ready || !imageOut.active()) return out;
    Bytes part = imageOut.next();
    const bool sealed = sealFrame(kTypeImage, part, out.send);
    wipeBytes(part);
    if (!sealed) return fail(std::move(out));
    return out;
  }

  Output sendGroup(const Bytes& list) {
    Output out;
    if (failed || !ready) return out;
    if (list.empty() || list.size() > kMaxText) return out;
    if (!sealFrame(kTypeGroup, list, out.send)) return fail(std::move(out));
    return out;
  }

  Output sendWords(const Bytes& message) {
    Output out;
    if (failed || !ready || protocol < kProtocolWords) return out;
    if (message.empty() || message.size() > kMaxText) return out;
    if (!sealFrame(kTypeWords, message, out.send)) return fail(std::move(out));
    return out;
  }
};

Channel Channel::connect(Crypto& crypto, Self self, std::string peerId, KeyKind kind, KeyLookup keys,
                         int protocol) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Initiator, Impl::Mode::Connect, kind,
                                        std::move(self), std::move(peerId), std::move(keys), false,
                                        protocol));
}

Channel Channel::pair(Crypto& crypto, Self self, int protocol) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Initiator, Impl::Mode::Pair, KeyKind::Old,
                                        std::move(self), std::string(), KeyLookup(), false, protocol));
}

Channel Channel::accept(Crypto& crypto, Self self, KeyLookup keys, bool allowPairing) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Responder, Impl::Mode::Connect, KeyKind::Old,
                                        std::move(self), std::string(), std::move(keys), allowPairing,
                                        0));
}

Channel::Channel(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Channel::Channel(Channel&&) noexcept = default;

Channel& Channel::operator=(Channel&&) noexcept = default;

Channel::~Channel() = default;

Output Channel::start() {
  if (!impl_) return {};
  try {
    return impl_->start();
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::receive(const std::uint8_t* data, std::size_t size) {
  if (!impl_) return {};
  try {
    return impl_->receive(data, size);
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::confirm(bool sameCode) {
  if (!impl_) return {};
  try {
    return impl_->confirm(sameCode);
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::sendText(std::string_view text) {
  if (!impl_) return {};
  try {
    return impl_->sendText(text);
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::sendGroup(const Bytes& list) {
  if (!impl_) return {};
  try {
    return impl_->sendGroup(list);
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::sendWords(const Bytes& message) {
  if (!impl_) return {};
  try {
    return impl_->sendWords(message);
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

Output Channel::sendImagePart() {
  if (!impl_) return {};
  try {
    return impl_->sendImagePart();
  } catch (...) {
    try {
      return impl_->fail({});
    } catch (...) {
      return {};
    }
  }
}

bool Channel::startImage(std::shared_ptr<const Bytes> image) {
  return images() && impl_->imageOut.start(std::move(image));
}

bool Channel::imagePending() const { return images() && impl_->imageOut.active(); }

void Channel::dropImages() {
  if (!impl_) return;
  impl_->imageOut.cancel();
  impl_->imageIn.reset();
}

bool Channel::ready() const { return impl_ && impl_->ready && !impl_->failed; }

bool Channel::failed() const { return impl_ && impl_->failed; }

bool Channel::words() const {
  return protocol() >= kProtocolWords;
}

bool Channel::images() const { return protocol() >= kProtocolImages; }

int Channel::protocol() const { return impl_ && impl_->ready && !impl_->failed ? impl_->protocol : 0; }

bool Channel::silent() const { return impl_ && !impl_->receivedAny; }

bool ClipboardGate::onLocal(std::string_view text, bool sensitive, std::vector<std::string> missed) {
  try {
    if (sensitive) {
      current_.clear();
      image_.reset();
      imageHash_ = 0;
      local_ = false;
      missed_.clear();
      return false;
    }
    if (!usableText(text) || text == current_) return false;
    current_.assign(text.begin(), text.end());
    image_.reset();
    imageHash_ = 0;
    local_ = true;
    missed_ = std::move(missed);
    return true;
  } catch (...) {
    missed_.clear();
    return false;
  }
}

bool ClipboardGate::onRemote(std::string_view text) {
  try {
    if (!usableText(text) || text == current_) return false;
    current_.assign(text.begin(), text.end());
    image_.reset();
    imageHash_ = 0;
    local_ = false;
    missed_.clear();
    return true;
  } catch (...) {
    return false;
  }
}

std::string ClipboardGate::catchUp(const std::string& peer) {
  try {
    if (!current_.empty() && takeMissed(peer)) return current_;
  } catch (...) {
  }
  return {};
}

bool ClipboardGate::onLocalImage(std::shared_ptr<const Bytes> image, std::vector<std::string> missed) {
  try {
    if (!image || !usableImage(*image)) return false;
    const std::size_t hash = hashOf(*image);
    if (hash == imageHash_) return false;
    current_.clear();
    image_ = std::move(image);
    imageHash_ = hash;
    local_ = true;
    missed_ = std::move(missed);
    return true;
  } catch (...) {
    missed_.clear();
    return false;
  }
}

bool ClipboardGate::onRemoteImage(const Bytes& image) {
  if (!usableImage(image)) return false;
  const std::size_t hash = hashOf(image);
  if (hash == imageHash_) return false;
  current_.clear();
  image_.reset();
  imageHash_ = hash;
  local_ = false;
  missed_.clear();
  return true;
}

bool ClipboardGate::catchUpImage(const std::string& peer) { return image_ && takeMissed(peer); }

bool ClipboardGate::takeMissed(const std::string& peer) {
  for (auto it = missed_.begin(); it != missed_.end(); ++it) {
    if (*it != peer) continue;
    missed_.erase(it);
    return true;
  }
  return false;
}

void ClipboardGate::lost(const std::string& peer) {
  try {
    if (!local_ || (current_.empty() && !image_) || peer.empty()) return;
    for (const auto& id : missed_) {
      if (id == peer) return;
    }
    missed_.push_back(peer);
  } catch (...) {
  }
}

}  // namespace mk::sync
