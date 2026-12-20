#include "mk/sync.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mk::sync {
namespace {

constexpr std::size_t kHandshakeMax = 1024;
constexpr std::size_t kIdLen = 32;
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
constexpr std::uint8_t kModeConnect = 0;
constexpr std::uint8_t kModePair = 1;
constexpr char kFinished[] = "mk finished";
constexpr char kConfirm[] = "mk confirm";

void wipeBytes(Bytes& b) {
  if (!b.empty()) {
    volatile std::uint8_t* p = b.data();
    for (std::size_t i = 0; i < b.size(); ++i) p[i] = 0;
  }
  b.clear();
}

void wipeString(std::string& s) {
  if (!s.empty()) {
    volatile char* p = &s[0];
    for (std::size_t i = 0; i < s.size(); ++i) p[i] = 0;
  }
  s.clear();
}

bool equalConst(const Bytes& a, const Bytes& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
  }
  return diff == 0;
}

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

bool validUtf8(std::string_view s) {
  std::size_t i = 0;
  while (i < s.size()) {
    char32_t cp = 0;
    if (!decodeUtf8(s, i, cp)) return false;
  }
  return true;
}

bool validName(std::string_view name) {
  if (name.size() > kMaxName) return false;
  std::size_t i = 0;
  while (i < name.size()) {
    char32_t cp = 0;
    if (!decodeUtf8(name, i, cp)) return false;
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) return false;
  }
  return true;
}

bool usableText(std::string_view text) {
  return !text.empty() && text.size() <= kMaxText && validUtf8(text);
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

bool bytesEqual(const Bytes& data, const char* text) {
  std::size_t n = 0;
  while (text[n] != '\0') ++n;
  if (data.size() != n) return false;
  for (std::size_t i = 0; i < n; ++i) {
    if (data[i] != static_cast<std::uint8_t>(text[i])) return false;
  }
  return true;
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
  Device self;
  std::string peerId;
  KeyLookup keys;
  bool allowPairing = false;

  Phase phase = Phase::Idle;
  bool started = false;
  bool failed = false;
  bool ready = false;
  bool keysReady = false;
  bool userAnswered = false;
  bool sentConfirm = false;
  bool gotConfirm = false;
  bool sendOverflow = false;
  bool recvOverflow = false;
  std::uint64_t sendCounter = 0;
  std::uint64_t recvCounter = 0;

  Device peer;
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
  Bytes pairKey;
  Bytes codeBlock;

  Impl(Crypto& c, Role r, Mode m, Device s, std::string pid, KeyLookup k, bool allow)
      : crypto(c),
        role(r),
        mode(m),
        self(std::move(s)),
        peerId(std::move(pid)),
        keys(std::move(k)),
        allowPairing(allow) {}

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
    wipeBytes(sendKey);
    wipeBytes(recvKey);
    wipeBytes(pairKey);
    wipeBytes(codeBlock);
    wipeBytes(inbuf);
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

  bool lookupKey(const std::string& id, Bytes& out) {
    out.clear();
    if (!keys) return false;
    out = keys(id);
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
      if (!expand(prk, "mk pair key", pairKey) || !expand(prk, "mk code", codeBlock)) {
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
    if (pairKey.size() != kKeyLen) return false;
    Event paired;
    paired.kind = Event::Kind::Paired;
    paired.peer = peer;
    paired.key = pairKey;
    out.events.push_back(std::move(paired));
    wipeBytes(pairKey);
    Event readyEv;
    readyEv.kind = Event::Kind::Ready;
    readyEv.peer = peer;
    out.events.push_back(std::move(readyEv));
    ready = true;
    phase = Phase::Ready;
    return true;
  }

  void emitReady(Output& out) {
    Event e;
    e.kind = Event::Kind::Ready;
    e.peer = peer;
    out.events.push_back(std::move(e));
    ready = true;
    phase = Phase::Ready;
  }

  bool parseNameId(const Bytes& body, std::size_t& i, Device& outDev) {
    const std::uint8_t* p = nullptr;
    if (!take(body, i, kIdLen, p)) return false;
    outDev.id.assign(reinterpret_cast<const char*>(p), kIdLen);
    if (!validId(outDev.id) || outDev.id == self.id) return false;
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
    if (!take(body, i, 1, p) || p[0] != 1) return false;
    if (!take(body, i, 1, p)) return false;
    if (p[0] == kModeConnect) {
      mode = Mode::Connect;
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
      if (!lookupKey(remote.id, pairedKey)) return false;
    }
    peer = std::move(remote);

    if (!crypto.generateKeyPair(priv, pub) || pub.size() != kPubLen || pub[0] != 4) return false;
    nonce.clear();
    if (!crypto.random(kNonceLen, nonce) || nonce.size() != kNonceLen) return false;

    Bytes replyBody;
    appendRaw(replyBody, self.id);
    replyBody.push_back(static_cast<std::uint8_t>(self.name.size()));
    appendRaw(replyBody, self.name);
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
      Bytes plain(kFinished, kFinished + sizeof(kFinished) - 1);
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
      Bytes plain(kFinished, kFinished + sizeof(kFinished) - 1);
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
    const bool match = bytesEqual(plain, kFinished);
    wipeBytes(plain);
    if (!match) return false;
    emitReady(out);
    return true;
  }

  bool handleConfirm(const Bytes& header, const Bytes& body, Output& out) {
    if (mode != Mode::Pair || !keysReady) return false;
    if (phase != Phase::WaitUser && phase != Phase::WaitPeerSeal) return false;
    if (gotConfirm) return false;
    Bytes plain;
    if (!openSealed(header, body, plain)) return false;
    const bool match = bytesEqual(plain, kConfirm);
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
    e.text = std::move(text);
    out.events.push_back(std::move(e));
    return true;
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
      default:
        return false;
    }
  }

  Output start() {
    Output out;
    if (failed) return out;
    if (started) return out;
    started = true;
    if (!validId(self.id) || !validName(self.name)) return fail(std::move(out));
    if (role == Role::Initiator) {
      if (mode == Mode::Connect) {
        if (!validId(peerId) || peerId == self.id) return fail(std::move(out));
        if (!lookupKey(peerId, pairedKey)) return fail(std::move(out));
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
      helloBody.push_back(1);
      helloBody.push_back(mode == Mode::Pair ? kModePair : kModeConnect);
      appendRaw(helloBody, self.id);
      helloBody.push_back(static_cast<std::uint8_t>(self.name.size()));
      appendRaw(helloBody, self.name);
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
    if (size > 0) inbuf.insert(inbuf.end(), data, data + size);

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
    Bytes plain(kConfirm, kConfirm + sizeof(kConfirm) - 1);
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
    Bytes plain(text.begin(), text.end());
    if (!sealFrame(kTypeText, plain, out.send)) {
      wipeBytes(plain);
      return fail(std::move(out));
    }
    wipeBytes(plain);
    return out;
  }
};

Channel Channel::connect(Crypto& crypto, Device self, std::string peerId, KeyLookup keys) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Initiator, Impl::Mode::Connect,
                                        std::move(self), std::move(peerId), std::move(keys), false));
}

Channel Channel::pair(Crypto& crypto, Device self) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Initiator, Impl::Mode::Pair, std::move(self),
                                        std::string(), KeyLookup(), false));
}

Channel Channel::accept(Crypto& crypto, Device self, KeyLookup keys, bool allowPairing) {
  return Channel(std::make_unique<Impl>(crypto, Impl::Role::Responder, Impl::Mode::Connect, std::move(self),
                                        std::string(), std::move(keys), allowPairing));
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

bool Channel::ready() const { return impl_ && impl_->ready && !impl_->failed; }

bool Channel::failed() const { return impl_ && impl_->failed; }

bool ClipboardGate::onLocal(std::string_view text, bool sensitive) {
  try {
    if (sensitive) {
      current_.clear();
      return false;
    }
    if (!usableText(text) || text == current_) return false;
    current_.assign(text.begin(), text.end());
    return true;
  } catch (...) {
    return false;
  }
}

bool ClipboardGate::onRemote(std::string_view text) {
  try {
    if (!usableText(text) || text == current_) return false;
    current_.assign(text.begin(), text.end());
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace mk::sync
