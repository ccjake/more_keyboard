#include "crypto_cng.h"
#include "mk/group.h"
#include "mk/image_transfer.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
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
// Only its format matters to a channel.
Bytes identity(char fill) {
  Bytes out(65, static_cast<std::uint8_t>(fill));
  out[0] = 4;
  return out;
}
Self me(const std::string& id, const std::string& name) { return {{id, name}, identity(id[0])}; }
constexpr KeyKind kId = KeyKind::Identity;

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

Channel::KeyLookup store(std::map<std::string, Bytes> keys, KeyKind only = kId) {
  return [keys, only](const std::string& id, KeyKind kind) {
    auto it = keys.find(id);
    return it == keys.end() || kind != only ? Bytes{} : it->second;
  };
}

void pairing(Crypto& c, int chunk, int order) {
  End a(Channel::pair(c, me(kA, "PC"))), b(Channel::accept(c, me(kB, "手机"), store({}), true));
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
  check(p && q && p->data == identity('b') && q->data == identity('a') && p->peer.id == kB && q->peer.id == kA,
        "both learn the identity");
  check(a.ch.ready() && b.ch.ready() && a.count(Kind::Ready) == 1 && b.count(Kind::Ready) == 1, "ready after pairing");
  l.toB = a.take(a.ch.sendText("Grüße 你好"));
  l.run();
  check(b.count(Kind::Text) == 1 && b.find(Kind::Text)->text == "Grüße 你好", "text after pairing");
}

void connecting(Crypto& c, const Bytes& key) {
  for (int chunk : {0, 1, 7, 300}) {
    End a(Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), false));
    Link l{a, b};
    l.chunk = chunk;
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    check(a.ch.ready() && b.ch.ready() && a.count(Kind::Code) == 0 && b.count(Kind::Paired) == 0, "connected");
    check(a.find(Kind::Ready) && a.find(Kind::Ready)->peer.id == kB && b.find(Kind::Ready) &&
              b.find(Kind::Ready)->peer.id == kA && b.find(Kind::Ready)->peer.name == "PC" &&
              a.find(Kind::Ready)->data == identity('b') && b.find(Kind::Ready)->data == identity('a'),
          "both know the other");
    for (const Bytes& list : {Bytes{0}, Bytes(20000, 0xFF)}) {
      if (chunk == 1 && list.size() > 1000) continue;
      a.events.clear();
      l.toA = b.take(b.ch.sendGroup(list));
      l.run();
      check(a.count(Kind::Group) == 1 && a.events[0].data == list, "list of the group");
    }
    check(a.ch.sendGroup({}).send.empty() && a.ch.sendGroup(Bytes(kMaxText + 1, 1)).send.empty() && !a.ch.failed(),
          "unusable list is not sent");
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
  End a(Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
  End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), false));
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
  cases.push_back({"different keys", Channel::connect(c, me(kA, "A"), kB, kId, store({{kB, key}})),
                   Channel::accept(c, me(kB, "B"), store({{kA, other}}), true)});
  cases.push_back({"unknown to the other", Channel::connect(c, me(kA, "A"), kB, kId, store({{kB, key}})),
                   Channel::accept(c, me(kB, "B"), store({}), true)});
  cases.push_back({"unknown here", Channel::connect(c, me(kA, "A"), kB, kId, store({})),
                   Channel::accept(c, me(kB, "B"), store({{kA, key}}), true)});
  cases.push_back({"another device answers", Channel::connect(c, me(kA, "A"), kB, kId, store({{kB, key}, {kC, key}})),
                   Channel::accept(c, me(kC, "C"), store({{kA, key}}), true)});
  cases.push_back({"pairing is off", Channel::pair(c, me(kA, "A")), Channel::accept(c, me(kB, "B"), store({{kA, key}}), false)});
  cases.push_back({"other kind of key", Channel::connect(c, me(kA, "A"), kB, KeyKind::Old, store({{kB, key}}, KeyKind::Old)),
                   Channel::accept(c, me(kB, "B"), store({{kA, key}}), true)});
  cases.push_back({"no identity", Channel::pair(c, {{kA, "A"}, {}}), Channel::accept(c, {{kB, "B"}, Bytes(65, 3)}, store({}), true)});
  cases.push_back({"same id", Channel::pair(c, me(kA, "A")), Channel::accept(c, me(kA, "B"), store({}), true)});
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
  End a(Channel::pair(c, me(kA, "A"))), b(Channel::accept(c, me(kB, "B"), store({}), true));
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
        End a(pair ? Channel::pair(c, me(kA, "PC")) : Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
        End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), true));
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
    End a(Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), false));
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
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), true));
    b.take(b.ch.start());
    Bytes priv, pub, nonce, commit;
    c.generateKeyPair(priv, pub);
    c.random(32, nonce);
    c.sha256(raw("mk commit") + pub + nonce, commit);
    const Bytes hello = frame(1, raw("MKSY") + Bytes{2, static_cast<std::uint8_t>(pair ? 1 : 2)} + raw(kA) + Bytes{2} + raw("PC") + commit);
    const Bytes reply = b.take(b.ch.receive(hello.data(), hello.size()));
    const std::size_t pubAt = 5 + 32 + 1 + 5;
    check(reply.size() == pubAt + 65 + 32 && reply == frame(2, Bytes(reply.begin() + 5, reply.end())) &&
              std::equal(kB.begin(), kB.end(), reply.begin() + 5) && reply[37] == 5, mode + "reply format");
    if (reply.size() != pubAt + 97) continue;
    const Bytes peer(reply.begin() + pubAt, reply.begin() + pubAt + 65);
    const Bytes open = frame(3, pub + nonce);
    Bytes secret, transcript, prk, i2r, r2i, code;
    c.agree(priv, peer, secret);
    c.sha256(hello + reply + open, transcript);
    c.hmacSha256(transcript, pair ? secret : secret + key, prk);
    c.hmacSha256(prk, raw("mk key i2r") + Bytes{1}, i2r);
    c.hmacSha256(prk, raw("mk key r2i") + Bytes{1}, r2i);
    c.hmacSha256(prk, raw("mk code") + Bytes{1}, code);
    auto sealed = [&](const Bytes& k, int type, std::uint8_t counter, const Bytes& text) {
      Bytes head = frame(type, Bytes(text.size() + 16, 0));
      head.resize(5);
      Bytes n(12, 0), out;
      n[11] = counter;
      c.seal(k, n, head, text, out);
      return head + out;
    };
    Bytes got = b.take(b.ch.receive(open.data(), open.size()));
    const int last = pair ? 5 : 4;
    const Bytes word = raw(pair ? "mk confirm" : "mk finished");
    if (pair) {
      std::uint64_t v = 0;
      for (int i = 0; i < 8; ++i) v = v << 8 | code[static_cast<std::size_t>(i)];
      char digits[8];
      std::snprintf(digits, sizeof(digits), "%06u", static_cast<unsigned>(v % 1000000));
      check(b.find(Kind::Code) && b.find(Kind::Code)->text == digits, "pair: code as specified");
      got = b.take(b.ch.confirm(true));
    }
    check(got == sealed(r2i, last, 0, word + identity('b')), mode + "sealed frame as specified");
    const Bytes mine = sealed(i2r, last, 0, word + identity('a')) + sealed(i2r, 6, 1, raw("von Hand"));
    b.take(b.ch.receive(mine.data(), mine.size()));
    check(b.ch.ready() && b.count(Kind::Text) == 1 && b.find(Kind::Text)->text == "von Hand", mode + "understood");
    check(b.find(Kind::Ready) && b.find(Kind::Ready)->data == identity('a'), mode + "identity");
    check(b.take(b.ch.sendGroup(raw("Liste"))) == sealed(r2i, 7, 1, raw("Liste")), mode + "list as specified");
    check(b.take(b.ch.sendText("zurück")) == sealed(r2i, 6, 2, raw("zurück")), mode + "answer as specified");
    const Bytes invalid = sealed(i2r, 6, 2, raw("\xC0\x80"));
    b.take(b.ch.receive(invalid.data(), invalid.size()));
    check(b.ch.failed() && b.count(Kind::Text) == 1, mode + "invalid text from the peer");
  }
}

void garbage(Crypto& c, const Bytes& key) {
  std::mt19937 rng(9);
  for (int i = 0; i < 3000; ++i) {
    End e(i % 2 ? Channel::accept(c, me(kB, "B"), store({{kA, key}}), true) : Channel::pair(c, me(kA, "A")));
    e.take(e.ch.start());
    Bytes junk(rng() % 400);
    for (auto& x : junk) x = static_cast<std::uint8_t>(rng());
    if (i % 3) junk = frame(1 + static_cast<int>(rng() % 8), junk);
    e.take(e.ch.receive(junk.data(), junk.size()));
    check(!e.ch.ready() && e.count(Kind::Failed) <= 1 && e.count(Kind::Code) == 0, "garbage");
  }
  for (const Bytes& head : {Bytes{0, 0, 0, 0}, Bytes{0, 0, 4, 1}, Bytes{0xFF, 0xFF, 0xFF, 0xFF}}) {
    End e(Channel::accept(c, me(kB, "B"), store({}), true));
    e.take(e.ch.start());
    e.take(e.ch.receive(head.data(), head.size()));
    check(e.ch.failed(), "bad length is refused at once");
  }
  for (const std::string& name : {std::string("a\nb"), std::string("\xFF"), std::string(65, 'n')}) {
    End e(Channel::accept(c, me(kB, "B"), store({}), true));
    e.take(e.ch.start());
    const Bytes m = frame(1, raw("MKSY") + Bytes{2, 1} + raw(kA) + Bytes{static_cast<std::uint8_t>(name.size())} +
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

  // A member that was away gets the newest local copy once when it comes back.
  ClipboardGate c;
  check(c.catchUp("p").empty(), "nothing to catch up at first");
  check(c.onLocal("neu", false, {"p", "q"}), "a copy while p and q are away");
  check(c.catchUp("x").empty(), "only the members that missed it");
  check(c.catchUp("p") == "neu" && c.catchUp("p").empty(), "p gets it once");
  check(!c.onLocal("neu", false, {}) && c.catchUp("q") == "neu", "the same copy again keeps it for q");
  check(c.onLocal("neuer", false, {"p"}) && c.catchUp("q").empty() && c.catchUp("p") == "neuer",
        "a newer copy replaces the older one");
  check(c.onLocal("eins", false, {"p"}) && c.onRemote("fremd") && c.catchUp("p").empty(),
        "a text from another device is newer");
  check(c.onLocal("zwei", false, {"p"}) && !c.onLocal("geheim", true, {"p"}) && c.catchUp("p").empty(),
        "a sensitive copy is never caught up, nor the one before it");
  check(c.onLocal("drei", false, {"p"}) && !c.onRemote("drei") && c.catchUp("p") == "drei",
        "the same text back from another device keeps it");

  // The connection ended just after the text was sent: nobody knows whether it arrived.
  c.onLocal("vier", false, {});
  check(c.catchUp("p").empty(), "p was connected");
  c.lost("p");
  c.lost("p");
  check(c.catchUp("p") == "vier" && c.catchUp("p").empty(), "it is sent once more");
  check(c.onRemote("fremd"), "a text from another device");
  c.lost("p");
  check(c.catchUp("p").empty(), "a text from another device is not sent back");
  c.onLocal("geheim", true, {});
  c.lost("p");
  check(c.catchUp("p").empty(), "nor anything after a sensitive copy");
}

std::string id(int n) {
  char text[33];
  std::snprintf(text, sizeof(text), "%032x", static_cast<unsigned>(n));
  return text;
}
Group alone(Crypto& c, int n) { return *Group::create(c, {id(n), "Gerät " + std::to_string(n)}); }
std::vector<std::string> ids(const Group& g) {
  std::vector<std::string> out;
  for (const auto& d : g.members()) out.push_back(d.id);
  return out;
}
void meet(Group& a, Group& b) {
  a.joined(b.self().device, b.self().identity);
  b.joined(a.self().device, a.self().identity);
}
// Until both have nothing new to say, as two connected nodes do.
void exchange(Group& a, Group& b) {
  for (int i = 0; i < 6; ++i) {
    const Group::Merge x = b.merge(a.self().device.id, a.list());
    const Group::Merge y = a.merge(b.self().device.id, b.list());
    if (!x.valid || !y.valid || (!x.changed && !y.changed)) return;
  }
  check(false, "two devices come to an end");
}
bool linked(Crypto& c, const Group& a, const Group& b) {
  const Bytes x = a.key(c, b.self().device.id, kId);
  return x.size() == 32 && x == b.key(c, a.self().device.id, kId);
}

Bytes u32(std::uint32_t v) {
  return {static_cast<std::uint8_t>(v >> 24), static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 8),
          static_cast<std::uint8_t>(v)};
}
Bytes u16(std::size_t v) { return {static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)}; }
Bytes live(const std::string& who, std::uint32_t version, const std::string& name, const Bytes& identity) {
  return raw(who) + u32(version) + Bytes{0, static_cast<std::uint8_t>(name.size())} + raw(name) + identity;
}
Bytes gone(const std::string& who, std::uint32_t version) { return raw(who) + u32(version) + Bytes{1}; }
Bytes listOf(const std::vector<Bytes>& entries) {
  Bytes out = Bytes{1} + u16(entries.size());
  for (const auto& e : entries) out = out + e;
  return out;
}

void groupBasics(Crypto& c) {
  check(!Group::create(c, {"x", "n"}) && !Group::create(c, {id(1), "a\nb"}), "bad own device");
  Group a = alone(c, 1), b = alone(c, 2), d = alone(c, 3);
  check(a.members().empty() && a.self().device.name == "Gerät 1" && a.self().identity.size() == 65, "alone");
  check(a.key(c, id(2), kId).empty() && !a.remove(id(2)) && a.leave().empty(), "nothing to do alone");
  meet(a, b);
  check(ids(a) == std::vector<std::string>{id(2)} && linked(c, a, b), "two devices, one key");
  Bytes secret, expect, priv, pub;
  check(a.keyKind(id(2)) == kId && a.key(c, id(2), KeyKind::Old).empty() && a.key(c, id(1), kId).empty(), "kinds of keys");
  // The key as specified, computed from the stored private key of a.
  const Bytes s = a.save();
  std::size_t at = 1 + 32;
  at += 1 + s[at] + 4 + 1;
  const std::size_t privSize = static_cast<std::size_t>(s[at] << 8 | s[at + 1]);
  priv.assign(s.begin() + static_cast<std::ptrdiff_t>(at + 2), s.begin() + static_cast<std::ptrdiff_t>(at + 2 + privSize));
  check(c.agree(priv, b.self().identity, secret) && c.hmacSha256(secret, raw("mk group key" + id(1) + id(2)), expect) &&
            a.key(c, id(2), kId) == expect && b.key(c, id(1), kId) == expect, "key as specified");

  meet(d, b);  // d knows only b
  check(ids(a).size() == 1 && d.key(c, id(1), kId).empty(), "a and d do not know each other yet");
  exchange(b, d);
  exchange(b, a);
  exchange(b, d);  // as b has learned something
  check(ids(a) == std::vector<std::string>({id(2), id(3)}) && ids(d) == std::vector<std::string>({id(1), id(2)}) &&
            linked(c, a, d) && a.list() == b.list() && b.list() == d.list(), "one confirmation is enough for all");
  check(a.members()[1].name == "Gerät 3", "names arrive");

  auto again = Group::load(c, a.save());
  check(again && again->save() == a.save() && again->list() == a.list() && linked(c, *again, d), "stored and read");
  const Group before = a;
  check(a.remove(id(3)) && !a.remove(id(3)) && a.key(c, id(3), kId).empty() && ids(a).size() == 1, "removed");
  check(linked(c, before, d), "a copy is independent");
  exchange(a, b);
  check(ids(b) == std::vector<std::string>{id(1)} && b.key(c, id(3), kId).empty(), "removed everywhere");
  check(!b.merge(id(3), d.list()).valid, "a removed device has no say");
  const Group::Merge m = d.merge(id(1), a.list());
  check(m.valid && m.changed && m.left && d.members().empty(), "the removed device learns of it");
  meet(d, a);
  exchange(d, a);
  exchange(a, b);
  check(linked(c, b, d) && a.list() == b.list() && b.list() == d.list(), "it can join again");

  const Bytes farewell = b.leave();
  check(b.members().empty() && !farewell.empty(), "leaving");
  check(a.merge(id(2), farewell).changed && d.merge(id(2), farewell).changed && linked(c, a, d) && ids(a).size() == 1 &&
            a.list() == d.list(), "the others stay together");
  meet(b, d);
  exchange(b, d);
  exchange(d, a);
  check(linked(c, a, b) && ids(b).size() == 2, "and back again");
}

// What DeviceStore has written before there were groups.
void groupOldFormat(Crypto& c) {
  auto old = [](const std::string& self, const std::vector<std::pair<std::string, Bytes>>& peers) {
    auto name = [](const std::string& n) { return Bytes{static_cast<std::uint8_t>(n.size()), 0} + raw(n); };
    Bytes out = Bytes{32} + raw(self) + name("Alt") + Bytes{static_cast<std::uint8_t>(peers.size())};
    for (const auto& [peer, key] : peers) out = out + Bytes{32} + raw(peer) + name("Händy") + Bytes{32} + key;
    return out;
  };
  const Bytes k12(32, 12), k23(32, 23);
  const Bytes stored = old(id(2), {{id(3), k23}, {id(1), k12}});
  auto a = Group::load(c, old(id(1), {{id(2), k12}}));
  auto b = Group::load(c, stored);
  auto d = Group::load(c, old(id(3), {{id(2), k23}}));
  check(a && b && d, "older format is read");
  if (!a || !b || !d) return;
  check(b->self().device.id == id(2) && b->self().device.name == "Alt" && ids(*b) == std::vector<std::string>({id(1), id(3)}) &&
            b->members()[0].name == "Händy", "older devices are members");
  check(b->keyKind(id(1)) == KeyKind::Old && b->key(c, id(1), KeyKind::Old) == k12 && b->key(c, id(1), kId).empty(),
        "older key is used at first");
  auto kept = Group::load(c, b->save());
  check(kept && kept->save() == b->save() && kept->key(c, id(3), KeyKind::Old) == k23, "older key is kept");
  // a learns the identity of b, but the connection ends before b learns that of a.
  check(a->seen(b->self().device, b->self().identity) && !a->seen(b->self().device, b->self().identity), "identity is learned");
  check(a->keyKind(id(2)) == kId && a->key(c, id(2), KeyKind::Old) == k12, "the older key still works for b");
  b->seen(a->self().device, a->self().identity);
  b->seen(d->self().device, d->self().identity);
  d->seen(b->self().device, b->self().identity);
  exchange(*a, *b);
  exchange(*b, *d);
  exchange(*a, *b);
  check(linked(c, *a, *b) && linked(c, *a, *d) && a->list() == b->list() && b->list() == d->list(), "older pairs become one group");
  check(a->key(c, id(2), KeyKind::Old).empty() && b->key(c, id(1), KeyKind::Old).empty(), "older keys are given up");
  for (std::size_t n = 0; n < stored.size(); ++n) check(!Group::load(c, Bytes(stored.begin(), stored.begin() + static_cast<std::ptrdiff_t>(n))), "older format, cut");
  check(!Group::load(c, stored + Bytes{0}) && !Group::load(c, old(id(2), {{id(1), k12}, {id(1), k12}})) &&
            !Group::load(c, old(id(2), {{"x" + id(1).substr(1), k12}})), "older format, damaged");
}

void groupLists(Crypto& c) {
  Group a = alone(c, 5), b = alone(c, 6);
  meet(a, b);
  const Bytes A = a.self().identity, B = b.self().identity, X = alone(c, 9).self().identity, Y = alone(c, 9).self().identity;
  const std::string nameA = a.self().device.name, nameB = b.self().device.name;
  const Bytes mine = live(id(5), 1, nameA, A), his = live(id(6), 1, nameB, B);
  check(a.list() == listOf({mine, his}), "list as specified");
  auto merged = [&](const std::vector<Bytes>& entries, Group& g) { return g.merge(id(6), listOf(entries)); };
  Group g = a;
  check(merged({mine, his}, g).valid && !merged({mine, his}, g).changed && g.save() == a.save(), "nothing new");
  check(merged({mine, his, live(id(9), 4, "neu", X)}, g).changed && ids(g).size() == 2, "new device");
  check(!merged({live(id(9), 3, "alt", Y)}, g).changed && g.members()[1].name == "neu", "older entry");
  Group h = g;
  merged({live(id(9), 4, "neu", Y)}, g);
  Group other = a;
  merged({live(id(9), 4, "neu", Y)}, other);
  merged({live(id(9), 4, "neu", X)}, other);
  check(g.list() == other.list(), "same version, the order does not matter");
  check(merged({gone(id(9), 4)}, h).changed && ids(h).size() == 1, "removed wins at the same version");
  check(!merged({live(id(9), 4, "neu", X)}, h).changed && merged({live(id(9), 5, "neu", X)}, h).changed, "only a newer one returns");
  // Entries about this device.
  h = a;
  check(!merged({live(id(5), 0x7000, nameA, A)}, h).left && h.list() == listOf({live(id(5), 0x7000, nameA, A), his}), "own version rises");
  check(!merged({gone(id(5), 0x6FFF)}, h).changed && merged({gone(id(5), 0x7000)}, h).left && h.members().empty(), "own removal");
  h = a;
  check(merged({live(id(5), 3, "falsch", X)}, h).changed && h.self().identity == A && h.self().device.name == nameA &&
            h.list() == listOf({live(id(5), 4, nameA, A), his}), "nobody else decides about the own name and key");
  // Broken lists change nothing.
  const Bytes good = listOf({mine, his, live(id(9), 4, "neu", X)});
  std::vector<Bytes> bad = {{}, good + Bytes{0}, Bytes{2} + Bytes(good.begin() + 1, good.end()), listOf({his, mine}),
                            listOf({his, his}), listOf({live(id(9), 0, "n", X)}), listOf({live(id(9), kMaxVersion + 1, "n", X)}),
                            listOf({live(id(9), 1, "a\nb", X)}), listOf({live(id(9), 1, std::string(65, 'n'), X)}),
                            listOf({live(id(9), 1, "n", Bytes(65, 5))}), listOf({gone("X" + id(9).substr(1), 1)}),
                            listOf({raw(id(9)) + u32(1) + Bytes{2}})};
  for (std::size_t n = 0; n < good.size(); ++n) bad.push_back(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)));
  for (std::size_t n = 0; n < bad.size(); ++n) {
    h = a;
    const Group::Merge m = h.merge(id(6), bad[n]);
    check(!m.valid && !m.changed && !m.left && h.save() == a.save(), "broken list " + std::to_string(n));
  }
  check(!h.merge(id(7), good).valid && !h.merge(id(5), good).valid, "list from a stranger");
  const Bytes s = a.save();
  for (std::size_t n = 0; n < s.size(); ++n) check(!Group::load(c, Bytes(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n))), "stored state, cut");
  check(!Group::load(c, s + Bytes{0}), "stored state, too long");
  std::mt19937 rng(4);
  for (int n = 0; n < 4000; ++n) {
    Bytes x = n % 2 ? s : good;
    for (unsigned k = 0; k <= rng() % 3; ++k) x[rng() % x.size()] = static_cast<std::uint8_t>(rng());
    h = a;
    if (n % 2) (void)Group::load(c, x);
    else check(h.merge(id(6), x).valid || h.save() == a.save(), "changed list");
  }
}

void groupLimits(Crypto& c) {
  Group a = alone(c, 1);
  const Bytes key = alone(c, 2).self().identity;
  int joined = 0;
  for (int n = 100; n < 140; ++n) joined += a.joined({id(n), "n"}, key);
  check(joined == 32 && a.members().size() == 32, "at most 32 others");
  check(!a.joined({id(1), "n"}, key) && !a.joined({"x", "n"}, key) && !a.joined({id(100), "a\nb"}, key) &&
            !a.joined({id(100), "n"}, Bytes(64, 4)), "bad devices");
  int removed = 0;
  for (int n = 0; n < 300; ++n) {
    if (n >= 32) a.joined({id(200 + n), "n"}, key);
    removed += a.remove(a.members()[0].id);
  }
  check(removed == 256, "at most 256 removed ones");
  Group b = alone(c, 2);
  meet(a, b);
  check(b.merge(id(1), a.list()).valid && a.list().size() < kMaxText && Group::load(c, a.save()), "a full list can be sent");
  // Lists must not push a device over the limits either; it could not read its own file then.
  a = alone(c, 1);
  b = alone(c, 2);
  meet(a, b);
  a.joined({id(50), "n"}, key);
  a.joined({id(51), "n"}, key);
  a.remove(id(51));
  std::vector<Bytes> many;
  for (int n = 0; n < 255; ++n) many.push_back(gone(id(1000 + n), 2));
  check(a.merge(id(2), listOf(many)).changed, "many removed ones");
  check(a.merge(id(2), listOf({gone(id(50), 2)})).changed && a.key(c, id(50), kId).empty() && Group::load(c, a.save()),
        "removed although there is no room to remember it");
  many.clear();
  for (int n = 0; n < 31; ++n) many.push_back(live(id(2000 + n), 1, "n", key));
  check(a.merge(id(2), listOf(many)).changed && a.members().size() == 32, "full group");
  check(!a.merge(id(2), listOf({live(id(51), 9, "n", key)})).changed && a.members().size() == 32 && Group::load(c, a.save()),
        "no room for a device that returns");
  Group d = alone(c, 3);
  b = alone(c, 2);
  meet(d, b);
  check(d.merge(id(2), listOf({live(id(9), kMaxVersion, "n", key)})).changed && !d.remove(id(9)), "versions end");
}

// Devices that meet, join, remove and leave in any order agree in the end.
void groupsAgree(Crypto& c) {
  std::mt19937 rng(11);
  int most = 0;
  for (int round = 0; round < 60; ++round) {
    const int n = 3 + static_cast<int>(rng() % 5);
    std::vector<Group> g;
    for (int i = 0; i < n; ++i) g.push_back(alone(c, 10 + i));
    for (int i = 1; i < n; ++i) meet(g[rng() % static_cast<unsigned>(i)], g[i]);
    auto pick = [&] { return rng() % static_cast<unsigned>(n); };
    for (int step = 0; step < 60; ++step) {
      const auto i = pick(), k = pick();
      if (i == k) continue;
      const unsigned what = rng() % 20;
      if (what == 0) g[i].remove(g[k].self().device.id);
      else if (what == 1) g[i].leave();  // and the others do not hear of it
      else if (what == 2) meet(g[i], g[k]);
      else if (linked(c, g[i], g[k])) {  // a message in one direction only, perhaps an old one
        const Bytes message = g[i].list();
        if (rng() % 3 == 0) g[k].remove(g[pick()].self().device.id);
        g[k].merge(g[i].self().device.id, message);
      }
      if (rng() % 10 == 0) g[i] = *Group::load(c, g[i].save());
    }
    // The user adds what is missing at one device. An older removal that it had
    // not heard of may still arrive then, so this can take more than one time.
    auto complete = [&] {
      for (int i = 1; i < n; ++i) {
        if (!linked(c, g[0], g[i])) return false;
      }
      return true;
    };
    int added = 0;
    do {
      for (int i = 1; i < n; ++i) {
        if (!linked(c, g[0], g[i])) meet(g[0], g[i]);
      }
      for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < n; ++i) {
          for (int k = 0; k < n; ++k) {
            if (i != k && linked(c, g[i], g[k])) exchange(g[i], g[k]);
          }
        }
      }
    } while (!complete() && ++added < 5);
    most = std::max(most, added);
    bool same = true;
    for (int i = 0; i < n; ++i) {
      same = same && g[i].list() == g[0].list() && g[i].members().size() == static_cast<std::size_t>(n - 1);
      for (int k = 0; k < i; ++k) same = same && linked(c, g[i], g[k]);
    }
    check(same, "all agree, round " + std::to_string(round));
    const std::string out = g[1].self().device.id;
    g[2].remove(out);
    for (int pass = 0; pass < 2; ++pass) {
      for (int i = 0; i < n; ++i) {
        for (int k = 0; k < n; ++k) {
          if (i != k && i != 1 && k != 1) exchange(g[i], g[k]);
        }
      }
    }
    bool away = true;
    for (int i = 0; i < n; ++i) away = away && (i == 1 || (g[i].key(c, out, kId).empty() && g[i].list() == g[0].list()));
    check(away, "a removed device is out everywhere, round " + std::to_string(round));
  }
  check(most <= 2, "three times at most: " + std::to_string(most));
}

}  // namespace

Bytes picture(std::size_t size, std::uint8_t fill = 7) {
  Bytes out(size, fill);
  const std::uint8_t head[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::copy(std::begin(head), std::end(head), out.begin());
  return out;
}

void imageParts() {
  using Result = ImageReceiver::Result;
  const auto image = std::make_shared<const Bytes>(picture(kImagePart * 3 + 17));
  ImageSender s;
  ImageReceiver r;
  Bytes got;
  int parts = 0;
  Result last = Result::More;
  check(s.start(image), "image starts");
  while (s.active()) {
    last = r.take(s.next(), got);
    ++parts;
  }
  check(parts == 4 && last == Result::Done && got == *image && s.next().empty(), "image in parts");
  s.start(image);
  r.take(s.next(), got);
  s.start(std::make_shared<const Bytes>(picture(100)));
  check(r.take(s.next(), got) == Result::Done && got == picture(100), "a new image replaces an unfinished one");
  s.start(image);
  r.take(s.next(), got);
  r.reset();
  check(r.take(s.next(), got) == Result::More, "parts left over are skipped");
  for (const Bytes& bad : {Bytes{}, Bytes{2, 1}, Bytes{0, 0, 0, 0, 2, 1, 2, 3}, Bytes{0, 0xFF, 0, 0, 0, 1},
                           Bytes{0, 0, 0, 0, 3, 1, 2, 3}, Bytes{0, 0, 0, 0, 0, 1}}) {
    check(r.take(bad, got) == Result::Bad, "broken part");
  }
  check(!usableImage(raw("GIF89a")) && !usableImage({}) && !usableImage(picture(kMaxImage + 1)) &&
            usableImage(picture(kMaxImage)) && usableImage({0xFF, 0xD8, 0xFF, 0xE0}), "usable images");
}

void images(Crypto& c, const Bytes& key) {
  End a(Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
  End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), false));
  Link l{a, b};
  b.take(b.ch.start());
  const auto big = std::make_shared<const Bytes>(picture(1000000));
  check(!a.ch.startImage(big), "no image before the connection is ready");
  l.toB = a.take(a.ch.start());
  l.run();
  check(a.ch.images() && b.ch.images() && !a.ch.imagePending(), "both know images");
  auto part = [&] {
    l.toB = a.take(a.ch.sendImagePart());
    l.run();
  };
  check(a.ch.startImage(big), "image is accepted");
  part();
  l.toB = a.take(a.ch.sendWords(Bytes{1}));
  l.run();
  check(b.count(Kind::Words) == 1 && b.count(Kind::Image) == 0, "words do not wait for an image");
  while (a.ch.imagePending()) part();
  check(b.count(Kind::Image) == 1 && b.find(Kind::Image)->data == *big, "image arrives");
  b.events.clear();
  a.ch.startImage(big);
  part();
  l.toB = a.take(a.ch.sendText("neuer"));
  l.run();
  check(!a.ch.imagePending() && b.count(Kind::Text) == 1 && a.ch.sendImagePart().send.empty(), "a newer text ends the image");
  a.ch.startImage(big);
  part();
  b.ch.dropImages();
  while (a.ch.imagePending()) part();
  check(b.count(Kind::Image) == 0 && !b.ch.failed(), "an image that is not wanted any more is skipped");
  check(!a.ch.startImage(std::make_shared<const Bytes>(raw("text"))) && !a.ch.startImage(nullptr), "not an image");
}

void imageGate() {
  auto share = [](Bytes b) { return std::make_shared<const Bytes>(std::move(b)); };
  ClipboardGate g;
  check(g.onLocalImage(share(picture(20))) && !g.onLocalImage(share(picture(20))), "the same image is sent once");
  check(g.onRemoteImage(picture(30)) && !g.onLocalImage(share(picture(30))) && !g.onRemoteImage(picture(30)),
        "a received image is not sent back");
  check(!g.localImage(), "a received image is not kept");
  check(g.onLocal("text", false) && g.onRemoteImage(picture(30)) && g.onLocal("text", false), "text and images replace each other");
  check(g.onLocalImage(share(picture(20)), {"p", "q"}) && g.catchUp("p").empty() && g.catchUpImage("p") &&
            !g.catchUpImage("p") && *g.localImage() == picture(20), "p gets a missed image once");
  check(g.onLocal("neuer", false, {"p"}) && !g.catchUpImage("p") && !g.catchUpImage("q") && g.catchUp("p") == "neuer",
        "a newer text replaces the image");
  g.onLocalImage(share(picture(21)));
  g.lost("p");
  check(g.catchUpImage("p"), "an image that may be lost is sent again");
  g.lost("p");
  check(!g.onLocal("geheim", true) && !g.catchUpImage("p") && !g.localImage(), "nothing after a sensitive copy");
}

void protocols(Crypto& c, const Bytes& key) {
  // Both new: words go both ways.
  for (bool pairFirst : {false, true}) {
    End a(pairFirst ? Channel::pair(c, me(kA, "PC")) : Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}})));
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), true));
    Link l{a, b};
    b.take(b.ch.start());
    check(a.ch.silent(), "silent before anything arrived");
    l.toB = a.take(a.ch.start());
    l.run();
    check(!a.ch.silent(), "not silent after the answer");
    if (pairFirst) {
      l.toB = a.take(a.ch.confirm(true));
      l.toA = b.take(b.ch.confirm(true));
      l.run();
    }
    check(a.ch.ready() && b.ch.ready() && a.ch.words() && b.ch.words(), "the newest protocol on both sides");
    const Bytes words(70000, 0x42);
    l.toB = a.take(a.ch.sendWords(words));
    l.toA = b.take(b.ch.sendWords(Bytes{1, 2, 3}));
    l.run();
    check(b.count(Kind::Words) == 1 && b.find(Kind::Words)->data == words && a.count(Kind::Words) == 1 &&
              a.find(Kind::Words)->data == Bytes({1, 2, 3}),
          "words both ways");
    check(a.ch.sendWords({}).send.empty() && a.ch.sendWords(Bytes(kMaxText + 1, 1)).send.empty() && !a.ch.failed(),
          "unusable words are not sent");
    l.toB = a.take(a.ch.sendText("danach"));
    l.run();
    check(b.count(Kind::Text) == 1, "text after words");
  }
  // A device that dropped protocol 3 is reached with protocol 2: everything but words.
  for (bool pairFirst : {false, true}) {
    End a(pairFirst ? Channel::pair(c, me(kA, "PC"), kProtocolOld)
                    : Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}}), kProtocolOld));
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), true));
    Link l{a, b};
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    if (pairFirst) {
      l.toB = a.take(a.ch.confirm(true));
      l.toA = b.take(b.ch.confirm(true));
      l.run();
    }
    check(a.ch.ready() && b.ch.ready() && !a.ch.words() && !b.ch.words(), "protocol 2 on both sides");
    check(a.ch.sendWords(Bytes{1}).send.empty() && b.ch.sendWords(Bytes{1}).send.empty() && !a.ch.failed(),
          "no words with protocol 2");
    l.toB = a.take(a.ch.sendText("hallo"));
    l.toA = b.take(b.ch.sendGroup(Bytes{0}));
    l.run();
    check(b.count(Kind::Text) == 1 && a.count(Kind::Group) == 1, "text and list with protocol 2");
  }
  {  // A device that knows only words.
    End a(Channel::connect(c, me(kA, "PC"), kB, kId, store({{kB, key}}), kProtocolWords));
    End b(Channel::accept(c, me(kB, "Phone"), store({{kA, key}}), false));
    Link l{a, b};
    b.take(b.ch.start());
    l.toB = a.take(a.ch.start());
    l.run();
    check(a.ch.words() && b.ch.words() && !a.ch.images() && !b.ch.images() && a.ch.protocol() == 3, "protocol 3 on both sides");
    check(!b.ch.startImage(std::make_shared<const Bytes>(picture(50))) && b.ch.sendImagePart().send.empty() && !b.ch.failed(),
          "no images with protocol 3");
  }
  Channel bad = Channel::connect(c, me(kA, "A"), kB, kId, store({{kB, key}}), 7);
  Output o = bad.start();
  check(bad.failed() && o.send.empty(), "unknown protocol is refused");
}

int main() {
  auto crypto = mk::win::makeCrypto();
  check(crypto != nullptr, "crypto library");
  if (!crypto) return 1;
  Crypto& c = *crypto;
  cryptoVectors(c);
  const Bytes key(32, 0x5A);
  for (int chunk : {0, 1, 50}) {
    for (int order : {0, 1}) pairing(c, chunk, order);
  }
  connecting(c, key);
  refused(c, key);
  tampering(c, key);
  byHand(c, key);
  garbage(c, key);
  protocols(c, key);
  imageParts();
  images(c, key);
  imageGate();
  gate();
  groupBasics(c);
  groupOldFormat(c);
  groupLists(c);
  groupLimits(c);
  groupsAgree(c);
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
