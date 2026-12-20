#include "crypto_cng.h"
#include "mk/sync.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace mk::sync;
using Kind = Event::Kind;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

Bytes hex(const std::string& s) {
  Bytes out;
  for (std::size_t i = 0; i + 1 < s.size(); i += 2) {
    out.push_back(static_cast<std::uint8_t>(std::stoi(s.substr(i, 2), nullptr, 16)));
  }
  return out;
}
Bytes raw(const std::string& s) { return Bytes(s.begin(), s.end()); }
Bytes operator+(Bytes a, const Bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

const std::string kA(32, 'a');
const std::string kB(32, 'b');
const std::string kC(32, 'c');

void cryptoVectors(Crypto& c) {
  Bytes out, out2;
  check(c.sha256(raw("abc"), out) &&
            out == hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256");
  check(c.sha256({}, out) &&
            out == hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "SHA-256 of nothing");
  check(c.hmacSha256(raw("Jefe"), raw("what do ya want for nothing?"), out) &&
            out == hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"), "HMAC, RFC 4231 case 2");
  // GCM specification, test cases 13 and 14.
  const Bytes key(32, 0), nonce(12, 0);
  check(c.seal(key, nonce, {}, {}, out) && out == hex("530f8afbc74536b9a963b4f1c4cb738b"), "GCM of nothing");
  check(c.open(key, nonce, {}, out, out2) && out2.empty(), "GCM opens nothing");
  check(c.seal(key, nonce, {}, Bytes(16, 0), out) &&
            out == hex("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919"), "GCM of 16 zeros");
  check(c.seal(key, nonce, raw("head"), raw("text"), out) && c.open(key, nonce, raw("head"), out, out2) &&
            out2 == raw("text"), "GCM with extra data");
  check(!c.open(key, nonce, raw("heaD"), out, out2), "GCM notices changed extra data");
  for (std::size_t i = 0; i < out.size(); ++i) {
    Bytes bad = out;
    bad[i] ^= 1;
    check(!c.open(key, nonce, raw("head"), bad, out2), "GCM notices a changed byte");
  }
  check(!c.open(key, nonce, {}, Bytes(15, 0), out2), "GCM input shorter than the tag");
  check(!c.seal(Bytes(16, 0), nonce, {}, {}, out) && !c.seal(key, Bytes(11, 0), {}, {}, out), "GCM wrong sizes");
  Bytes privA, pubA, privB, pubB, x, y;
  for (int i = 0; i < 300; ++i) {  // some shared secrets start with a zero byte
    const bool ok = c.generateKeyPair(privA, pubA) && c.generateKeyPair(privB, pubB) && c.agree(privA, pubB, x) &&
                    c.agree(privB, pubA, y);
    check(ok && pubA.size() == 65 && pubA[0] == 4 && x == y && x.size() == 32, "ECDH agrees");
  }
  // NIST CAVP, ECC CDH, P-256, count 0. Shows the byte order, which two Windows devices
  // would not notice but an Android device would. The private key is a CNG blob.
  const Bytes blob = hex("45434B3220000000"
                         "ead218590119e8876b29146ff89ca61770c4edbbf97d38ce385ed281d8a6b230"
                         "28af61281fd35e2fa7002523acc85a429cb06ee6648325389f59edfce1405141"
                         "7d7dc5f71eb29ddaf80d6214632eeae03d9058af1fb6d22ed80badb62bc1a534");
  const Bytes other = hex("04"
                          "700c48f77f56584c5cc632ca65640db91b6bacce3a4df6b42ce7cc838833d287"
                          "db71e509e3fd9b060ddb20ba5c51dcc5948d46fbf640dfe0441782cab85fa4ac");
  check(c.agree(blob, other, x) &&
            x == hex("46fc62106420ff012e54a434fbdd2d25ccc5852060561e68040dd7778997bd7b"), "ECDH, NIST example");
  Bytes bad = pubB;
  bad[64] ^= 1;
  check(!c.agree(privA, bad, x), "point that is not on the curve");
  check(!c.agree(privA, Bytes(65, 0), x) && !c.agree(privA, {}, x) && !c.agree(privA, Bytes(64, 4), x),
        "broken public key");
  check(c.random(32, x) && c.random(32, y) && x.size() == 32 && x != y, "random");
}

struct End {
  Channel ch;
  std::vector<Event> events;
  explicit End(Channel c) : ch(std::move(c)) {}
  int count(Kind k) const {
    return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const Event& e) { return e.kind == k; }));
  }
  const Event* find(Kind k) const {
    for (const auto& e : events) {
      if (e.kind == k) return &e;
    }
    return nullptr;
  }
  Bytes take(Output o) {
    events.insert(events.end(), o.events.begin(), o.events.end());
    return std::move(o.send);
  }
};

struct Link {
  End& a;
  End& b;
  std::mt19937 rng{3};
  int chunk = 0;  // 0: whole messages
  Bytes toA, toB;
  void run() {
    while (!toA.empty() || !toB.empty()) {
      const bool first = toB.empty() || (!toA.empty() && rng() % 2);
      Bytes& q = first ? toA : toB;
      std::size_t n = chunk ? std::min<std::size_t>(q.size(), 1 + rng() % static_cast<unsigned>(chunk)) : q.size();
      Bytes part(q.begin(), q.begin() + static_cast<std::ptrdiff_t>(n));
      q.erase(q.begin(), q.begin() + static_cast<std::ptrdiff_t>(n));
      End& to = first ? a : b;
      Bytes answer = to.take(to.ch.receive(part.data(), part.size()));
      Bytes& back = first ? toB : toA;
      back.insert(back.end(), answer.begin(), answer.end());
    }
  }
};

Channel::KeyLookup store(std::map<std::string, Bytes> keys) {
  return [keys](const std::string& id) {
    auto it = keys.find(id);
    return it == keys.end() ? Bytes{} : it->second;
  };
}

void pairing(Crypto& c, int chunk, int order, Bytes& key) {
  End a(Channel::pair(c, {kA, "PC"})), b(Channel::accept(c, {kB, "手机"}, store({}), true));
  Link l{a, b};
  l.chunk = chunk;
  b.take(b.ch.start());
  l.toB = a.take(a.ch.start());
  l.run();
  const Event* x = a.find(Kind::Code);
  const Event* y = b.find(Kind::Code);
  check(x && y && x->text == y->text && x->text.size() == 6 &&
            std::all_of(x->text.begin(), x->text.end(), [](char d) { return d >= '0' && d <= '9'; }), "same code");
  if (!x || !y) return;
  check(x->peer.id == kB && x->peer.name == "手机" && y->peer.id == kA && y->peer.name == "PC", "names");
  check(!a.ch.ready() && !b.ch.ready() && a.ch.sendText("x").send.empty(), "nothing before both confirmed");
  if (order == 0) {
    l.toB = a.take(a.ch.confirm(true));
    l.run();
    check(a.count(Kind::Paired) == 0 && b.count(Kind::Paired) == 0 && !b.ch.ready(), "one side is not enough");
    l.toA = b.take(b.ch.confirm(true));
  } else {
    l.toB = a.take(a.ch.confirm(true));
    l.toA = b.take(b.ch.confirm(true));
  }
  check(a.ch.confirm(true).send.empty(), "second answer is ignored");
  l.run();
  const Event* p = a.find(Kind::Paired);
  const Event* q = b.find(Kind::Paired);
  check(p && q && p->key.size() == 32 && p->key == q->key && p->peer.id == kB && q->peer.id == kA, "same key");
  check(a.ch.ready() && b.ch.ready() && a.count(Kind::Ready) == 1 && b.count(Kind::Ready) == 1, "ready after pairing");
  if (p) key = p->key;
  l.toB = a.take(a.ch.sendText("Grüße 你好"));
  l.run();
  check(b.count(Kind::Text) == 1 && b.find(Kind::Text)->text == "Grüße 你好", "text after pairing");
}

void connecting(Crypto& c, const Bytes& key) {
  for (int chunk : {0, 1, 7, 300}) {
    End a(Channel::connect(c, {kA, "PC"}, kB, store({{kB, key}})));
    End b(Channel::accept(c, {kB, "Phone"}, store({{kA, key}}), false));
    Link l{a, b};
    l.chunk = chunk;
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    check(a.ch.ready() && b.ch.ready() && a.count(Kind::Code) == 0 && b.count(Kind::Paired) == 0, "connected");
    check(a.find(Kind::Ready) && a.find(Kind::Ready)->peer.id == kB && b.find(Kind::Ready) &&
              b.find(Kind::Ready)->peer.id == kA && b.find(Kind::Ready)->peer.name == "PC", "both know the other");
    const std::string big(kMaxText, 'x');
    for (const std::string& t : {std::string("a"), std::string("Zeile 1\r\nZeile 2\0!", 18), std::string("😀"), big}) {
      if (chunk == 1 && t.size() > 1000) continue;
      a.events.clear();
      b.events.clear();
      l.toB = a.take(a.ch.sendText(t));
      l.toA = b.take(b.ch.sendText(t));
      l.run();
      check(a.count(Kind::Text) == 1 && b.count(Kind::Text) == 1 && a.events[0].text == t && b.events[0].text == t,
            "text both ways, bytes " + std::to_string(t.size()));
    }
    for (const std::string& t : {std::string(), big + "x", std::string("\xFF"), std::string("\xC0\x80"),
                                 std::string("\xED\xA0\x80"), std::string("\xE4\xBD")}) {
      check(a.ch.sendText(t).send.empty() && !a.ch.failed(), "unusable text is not sent");
    }
    check(a.ch.start().send.empty() && a.ch.confirm(true).send.empty() && a.ch.ready(), "wrong calls are ignored");
  }
  // The side that is ready first may send at once, in the same chunk.
  End a(Channel::connect(c, {kA, "PC"}, kB, store({{kB, key}})));
  End b(Channel::accept(c, {kB, "Phone"}, store({{kA, key}}), false));
  b.take(b.ch.start());
  Bytes m = a.take(a.ch.start());
  m = b.take(b.ch.receive(m.data(), m.size()));
  Bytes fromA = a.take(a.ch.receive(m.data(), m.size()));
  Bytes fromB = b.take(b.ch.receive(fromA.data(), fromA.size()));
  if (b.ch.ready()) fromB = fromB + b.take(b.ch.sendText("sofort"));
  Bytes more = a.take(a.ch.receive(fromB.data(), fromB.size()));
  if (!more.empty()) b.take(b.ch.receive(more.data(), more.size()));
  check(a.ch.ready() && b.ch.ready() && a.count(Kind::Text) == 1, "text right behind the handshake");
}

void refused(Crypto& c, const Bytes& key) {
  struct Case { std::string name; Channel a, b; };
  Bytes other = key;
  other[0] ^= 1;
  std::vector<Case> cases;
  cases.push_back({"different keys", Channel::connect(c, {kA, "A"}, kB, store({{kB, key}})),
                   Channel::accept(c, {kB, "B"}, store({{kA, other}}), true)});
  cases.push_back({"unknown to the other", Channel::connect(c, {kA, "A"}, kB, store({{kB, key}})),
                   Channel::accept(c, {kB, "B"}, store({}), true)});
  cases.push_back({"unknown here", Channel::connect(c, {kA, "A"}, kB, store({})),
                   Channel::accept(c, {kB, "B"}, store({{kA, key}}), true)});
  cases.push_back({"another device answers", Channel::connect(c, {kA, "A"}, kB, store({{kB, key}, {kC, key}})),
                   Channel::accept(c, {kC, "C"}, store({{kA, key}}), true)});
  cases.push_back({"pairing is off", Channel::pair(c, {kA, "A"}), Channel::accept(c, {kB, "B"}, store({{kA, key}}), false)});
  cases.push_back({"same id", Channel::pair(c, {kA, "A"}), Channel::accept(c, {kA, "B"}, store({}), true)});
  for (auto& x : cases) {
    End a(std::move(x.a)), b(std::move(x.b));
    Link l{a, b};
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    check(!a.ch.ready() && !b.ch.ready() && (a.ch.failed() || b.ch.failed()), x.name);
    check(a.count(Kind::Failed) <= 1 && b.count(Kind::Failed) <= 1, x.name + ": reported once");
    check(a.count(Kind::Code) + b.count(Kind::Code) == 0, x.name + ": no code");
  }
  End a(Channel::pair(c, {kA, "A"})), b(Channel::accept(c, {kB, "B"}, store({}), true));
  Link l{a, b};
  b.take(b.ch.start());
  l.toB = a.take(a.ch.start());
  l.run();
  l.toB = a.take(a.ch.confirm(true));
  b.take(b.ch.confirm(false));
  check(b.ch.failed() && b.count(Kind::Failed) == 1, "user says the codes differ");
  l.run();
  check(!a.ch.ready() && a.count(Kind::Paired) == 0 && b.count(Kind::Paired) == 0, "then nobody is paired");
  check(b.ch.confirm(true).send.empty() && b.ch.sendText("x").send.empty() && b.ch.receive(key.data(), 5).events.empty(),
        "a failed channel stays silent");
}

// Changes one byte on the way, at every position of the handshake.
void tampering(Crypto& c, const Bytes& key) {
  for (bool pair : {false, true}) {
    for (int message = 0; message < 3; ++message) {
      for (std::size_t at = 0;; ++at) {
        End a(pair ? Channel::pair(c, {kA, "PC"}) : Channel::connect(c, {kA, "PC"}, kB, store({{kB, key}})));
        End b(Channel::accept(c, {kB, "Phone"}, store({{kA, key}}), true));
        b.take(b.ch.start());
        bool changed = false;
        auto pass = [&](Bytes m, int index) {
          if (index == message && at < m.size()) {
            m[at] ^= 1;
            changed = true;
          }
          return m;
        };
        Bytes m = pass(a.take(a.ch.start()), 0);
        m = pass(b.take(b.ch.receive(m.data(), m.size())), 1);
        m = pass(a.take(a.ch.receive(m.data(), m.size())), 2);
        m = b.take(b.ch.receive(m.data(), m.size()));
        a.take(a.ch.receive(m.data(), m.size()));
        if (!changed) break;
        if (pair) {
          const Event* x = a.find(Kind::Code);
          const Event* y = b.find(Kind::Code);
          check(!x || !y || x->text != y->text, "pairing: change is visible, message " + std::to_string(message) +
                                                    " byte " + std::to_string(at));
        } else {
          check(!(a.ch.ready() && b.ch.ready()), "connect: change is noticed, message " + std::to_string(message) +
                                                     " byte " + std::to_string(at));
        }
      }
    }
  }
  // Sealed texts: changed, repeated, left out.
  for (int kind = 0; kind < 3; ++kind) {
    End a(Channel::connect(c, {kA, "PC"}, kB, store({{kB, key}})));
    End b(Channel::accept(c, {kB, "Phone"}, store({{kA, key}}), false));
    Link l{a, b};
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    Bytes one = a.take(a.ch.sendText("eins")), two = a.take(a.ch.sendText("zwei"));
    b.events.clear();
    if (kind == 0) one.back() ^= 1;
    if (kind == 1) two = one;
    if (kind < 2) b.take(b.ch.receive(one.data(), one.size()));
    b.take(b.ch.receive(two.data(), two.size()));
    check(b.ch.failed() && b.count(Kind::Text) == (kind == 1 ? 1 : 0) && b.count(Kind::Failed) == 1,
          "changed, repeated or missing text, case " + std::to_string(kind));
  }
}

Bytes frame(int type, const Bytes& body) {
  const std::uint32_t n = static_cast<std::uint32_t>(body.size() + 1);
  return Bytes{static_cast<std::uint8_t>(n >> 24), static_cast<std::uint8_t>(n >> 16), static_cast<std::uint8_t>(n >> 8),
               static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(type)} + body;
}

// The other device, written by hand from the specification. Two ends that share
// the same mistake would understand each other; this one does not.
void byHand(Crypto& c, const Bytes& key) {
  for (bool pair : {false, true}) {
    const std::string mode = pair ? "pair: " : "connect: ";
    End b(Channel::accept(c, {kB, "Phone"}, store({{kA, key}}), true));
    b.take(b.ch.start());
    Bytes priv, pub, nonce, commit;
    c.generateKeyPair(priv, pub);
    c.random(32, nonce);
    c.sha256(raw("mk commit") + pub + nonce, commit);
    const Bytes hello = frame(1, raw("MKSY") + Bytes{1, static_cast<std::uint8_t>(pair)} + raw(kA) + Bytes{2} + raw("PC") + commit);
    const Bytes reply = b.take(b.ch.receive(hello.data(), hello.size()));
    const std::size_t pubAt = 5 + 32 + 1 + 5;
    check(reply.size() == pubAt + 65 + 32 && reply == frame(2, Bytes(reply.begin() + 5, reply.end())) &&
              std::equal(kB.begin(), kB.end(), reply.begin() + 5) && reply[37] == 5, mode + "reply format");
    if (reply.size() != pubAt + 97) continue;
    const Bytes peer(reply.begin() + pubAt, reply.begin() + pubAt + 65);
    const Bytes open = frame(3, pub + nonce);
    Bytes secret, transcript, prk, i2r, r2i, pairKey, code;
    c.agree(priv, peer, secret);
    c.sha256(hello + reply + open, transcript);
    c.hmacSha256(transcript, pair ? secret : secret + key, prk);
    c.hmacSha256(prk, raw("mk key i2r") + Bytes{1}, i2r);
    c.hmacSha256(prk, raw("mk key r2i") + Bytes{1}, r2i);
    c.hmacSha256(prk, raw("mk pair key") + Bytes{1}, pairKey);
    c.hmacSha256(prk, raw("mk code") + Bytes{1}, code);
    auto sealed = [&](const Bytes& k, int type, std::uint8_t counter, const std::string& text) {
      Bytes head = frame(type, Bytes(text.size() + 16, 0));
      head.resize(5);
      Bytes n(12, 0), out;
      n[11] = counter;
      c.seal(k, n, head, raw(text), out);
      return head + out;
    };
    Bytes got = b.take(b.ch.receive(open.data(), open.size()));
    const int last = pair ? 5 : 4;
    const std::string word = pair ? "mk confirm" : "mk finished";
    if (pair) {
      std::uint64_t v = 0;
      for (int i = 0; i < 8; ++i) v = v << 8 | code[static_cast<std::size_t>(i)];
      char digits[8];
      std::snprintf(digits, sizeof(digits), "%06u", static_cast<unsigned>(v % 1000000));
      check(b.find(Kind::Code) && b.find(Kind::Code)->text == digits, "pair: code as specified");
      got = b.take(b.ch.confirm(true));
    }
    check(got == sealed(r2i, last, 0, word), mode + "sealed frame as specified");
    const Bytes mine = sealed(i2r, last, 0, word) + sealed(i2r, 6, 1, "von Hand");
    b.take(b.ch.receive(mine.data(), mine.size()));
    check(b.ch.ready() && b.count(Kind::Text) == 1 && b.find(Kind::Text)->text == "von Hand", mode + "understood");
    if (pair) check(b.find(Kind::Paired) && b.find(Kind::Paired)->key == pairKey, "pair: key as specified");
    check(b.take(b.ch.sendText("zurück")) == sealed(r2i, 6, 1, "zurück"), mode + "answer as specified");
    const Bytes invalid = sealed(i2r, 6, 2, "\xC0\x80");
    b.take(b.ch.receive(invalid.data(), invalid.size()));
    check(b.ch.failed() && b.count(Kind::Text) == 1, mode + "invalid text from the peer");
  }
}

void garbage(Crypto& c, const Bytes& key) {
  std::mt19937 rng(9);
  for (int i = 0; i < 3000; ++i) {
    End e(i % 2 ? Channel::accept(c, {kB, "B"}, store({{kA, key}}), true) : Channel::pair(c, {kA, "A"}));
    e.take(e.ch.start());
    Bytes junk(rng() % 400);
    for (auto& x : junk) x = static_cast<std::uint8_t>(rng());
    if (i % 3) junk = frame(1 + static_cast<int>(rng() % 7), junk);
    e.take(e.ch.receive(junk.data(), junk.size()));
    check(!e.ch.ready() && e.count(Kind::Failed) <= 1 && e.count(Kind::Code) == 0, "garbage");
  }
  for (const Bytes& head : {Bytes{0, 0, 0, 0}, Bytes{0, 0, 4, 1}, Bytes{0xFF, 0xFF, 0xFF, 0xFF}}) {
    End e(Channel::accept(c, {kB, "B"}, store({}), true));
    e.take(e.ch.start());
    e.take(e.ch.receive(head.data(), head.size()));
    check(e.ch.failed(), "bad length is refused at once");
  }
  for (const std::string& name : {std::string("a\nb"), std::string("\xFF"), std::string(65, 'n')}) {
    End e(Channel::accept(c, {kB, "B"}, store({}), true));
    e.take(e.ch.start());
    const Bytes m = frame(1, raw("MKSY") + Bytes{1, 1} + raw(kA) + Bytes{static_cast<std::uint8_t>(name.size())} +
                                 raw(name) + Bytes(32, 0));
    e.take(e.ch.receive(m.data(), m.size()));
    check(e.ch.failed(), "bad name is refused");
  }
}

void gate() {
  ClipboardGate g;
  check(g.onLocal("eins", false) && !g.onLocal("eins", false), "the same text is sent once");
  check(g.onRemote("zwei") && !g.onLocal("zwei", false), "a received text is not sent back");
  check(!g.onRemote("zwei") && g.onLocal("eins", false), "an older text can be copied again");
  check(!g.onLocal("geheim", true) && g.onRemote("eins"), "a sensitive text is not sent");
  check(!g.onLocal("", false) && !g.onRemote("") && !g.onLocal(std::string(kMaxText + 1, 'x'), false) &&
            !g.onRemote("\xFF"), "unusable texts");
  // Two devices connected to each other become quiet.
  ClipboardGate a, b;
  int sent = 0;
  std::deque<std::pair<ClipboardGate*, std::string>> queue;
  if (a.onLocal("hin", false)) queue.push_back({&b, "hin"});
  while (!queue.empty() && sent < 100) {
    auto [to, text] = queue.front();
    queue.pop_front();
    ++sent;
    if (to->onRemote(text) && to->onLocal(text, false)) queue.push_back({to == &a ? &b : &a, text});
  }
  check(sent == 1, "no endless exchange");
}

}  // namespace

int main() {
  auto crypto = mk::win::makeCrypto();
  check(crypto != nullptr, "crypto library");
  if (!crypto) return 1;
  Crypto& c = *crypto;
  cryptoVectors(c);
  Bytes key;
  for (int chunk : {0, 1, 50}) {
    for (int order : {0, 1}) pairing(c, chunk, order, key);
  }
  if (key.size() == 32) {
    connecting(c, key);
    refused(c, key);
    tampering(c, key);
    byHand(c, key);
    garbage(c, key);
  }
  gate();
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
