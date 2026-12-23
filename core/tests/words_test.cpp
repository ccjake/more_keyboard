// The user's words: learning, removing, the engine's candidates, Session's
// learned words, and merging between devices.
#include "mk/engine.h"
#include "mk/session.h"
#include "mk/user_words.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace mk;

namespace {

int checks = 0;
int failures = 0;

std::string show(const std::vector<Candidate>& list) {
  std::string out;
  for (const auto& c : list) out += " [" + c.text + " " + c.code + "]";
  return out;
}

void check(bool ok, const std::string& name, const std::vector<Candidate>& list = {}) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << show(list) << "\n";
}

int rank(const std::vector<Candidate>& list, const std::string& text) {
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i].text == text) return static_cast<int>(i);
  }
  return -1;
}

const Candidate* find(const std::vector<Candidate>& list, const std::string& text) {
  int i = rank(list, text);
  return i < 0 ? nullptr : &list[static_cast<std::size_t>(i)];
}

const std::string kA = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const std::string kB = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
const std::string kC = "cccccccccccccccccccccccccccccccc";

WordKey zh(const char* text, const char* code) { return {Lang::Chinese, code, text}; }
WordKey de(const char* text, const char* code) { return {Lang::German, code, text}; }

bool live(const UserWords& w, const WordKey& k) {
  auto all = w.words();
  return std::any_of(all.begin(), all.end(), [&](const UserWords::Word& x) { return x.key == k; });
}

std::uint32_t weight(const UserWords& w, const WordKey& k) {
  for (const auto& x : w.words()) {
    if (x.key == k) return x.weight;
  }
  return 0;
}

// ---------------------------------------------------------------- UserWords

void learning() {
  UserWords w(kA);
  check(w.size() == 0 && w.words().empty(), "starts empty");
  check(w.learn(zh("躺平", "tang ping"), 1000), "new word");
  check(live(w, zh("躺平", "tang ping")) && weight(w, zh("躺平", "tang ping")) == 1, "weight 1");
  check(w.learn(zh("躺平", "tang ping"), 1001) && weight(w, zh("躺平", "tang ping")) == 2, "used again");
  check(!live(w, zh("躺平", "tang")), "the code is part of the word");
  for (int i = 0; i < 2000; ++i) w.learn(de("Termin", "termin"), 2000 + i);
  check(weight(w, de("Termin", "termin")) == kMaxWordWeight, "weight is bounded");
  check(!w.learn({Lang::Raw, "x", "x"}, 1) && !w.learn({Lang::None, "x", "x"}, 1), "raw and none are refused");
  check(!w.learn(zh("", "a"), 1) && !w.learn(zh("a", ""), 1), "empty is refused");
  check(!w.learn(zh(std::string(kMaxWordBytes + 1, 'a').c_str(), "a"), 1), "too long is refused");
  check(!w.learn({Lang::German, "x", "\xFF"}, 1) && !w.learn({Lang::German, "\xC0\x80", "x"}, 1),
        "invalid UTF-8 is refused");
  check(w.size() == 2, "two words");
}

void removing() {
  UserWords w(kA);
  w.learn(zh("躺平", "tang ping"), 1000);
  check(w.remove(zh("躺平", "tang ping"), 1001), "remove a learned word");
  check(!live(w, zh("躺平", "tang ping")) && w.removed(zh("躺平", "tang ping")) && w.size() == 0, "gone");
  check(!w.remove(zh("躺平", "tang ping"), 1002), "removing twice changes nothing");
  check(w.remove(zh("是", "shi"), 1003) && w.removed(zh("是", "shi")) && !live(w, zh("是", "shi")),
        "a dictionary word is hidden");
  check(w.learn(zh("躺平", "tang ping"), 1004) && live(w, zh("躺平", "tang ping")) &&
            weight(w, zh("躺平", "tang ping")) == 1 && !w.removed(zh("躺平", "tang ping")),
        "learned again after it was removed");
  // The clock of a device may go back: changes keep their order anyway.
  check(w.remove(zh("躺平", "tang ping"), 5) && w.removed(zh("躺平", "tang ping")), "removed with an older clock");
}

void storing() {
  UserWords w(kA);
  w.learn(zh("躺平", "tang ping"), 1000);
  w.learn(zh("躺平", "tang ping"), 1001);
  w.learn(de("Grüß", "grüß"), 1002);
  w.remove(zh("是", "shi"), 1003);
  UserWords::Bytes saved = w.save();
  auto back = UserWords::load(kA, saved);
  check(back.has_value(), "loads");
  if (back) {
    check(back->size() == 2 && weight(*back, zh("躺平", "tang ping")) == 2 && live(*back, de("Grüß", "grüß")) &&
              back->removed(zh("是", "shi")),
          "same words after loading");
    check(back->save() == saved, "same bytes");
  }
  check(!UserWords::load(kA, {}).has_value() || UserWords::load(kA, {})->size() == 0, "empty input");
  for (std::size_t cut = 1; cut < saved.size(); cut += 3) {
    UserWords::Bytes part(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(cut));
    auto loaded = UserWords::load(kA, part);
    check(!loaded.has_value(), "cut at " + std::to_string(cut) + " is damaged");
  }
  UserWords::Bytes flipped = saved;
  flipped[flipped.size() / 2] ^= 0x5A;
  auto f = UserWords::load(kA, flipped);
  check(!f.has_value() || f->size() <= 2, "a changed byte does not crash");
  check(!UserWords::load("nothex", saved).has_value(), "invalid id");
  // The clock is kept: a change after loading is newer than the ones before.
  if (back) {
    back->remove(zh("躺平", "tang ping"), 1);
    check(back->removed(zh("躺平", "tang ping")), "clock survives saving");
  }
}

void limits() {
  UserWords w(kA);
  std::uint64_t now = 1;
  for (std::size_t i = 0; i < kMaxUserWords + 50; ++i) {
    w.learn(de(("wort" + std::to_string(i)).c_str(), ("wort" + std::to_string(i)).c_str()), now++);
  }
  check(w.size() == kMaxUserWords, "at most kMaxUserWords");
  w.learn(de("oft", "oft"), now++);
  w.learn(de("oft", "oft"), now++);
  for (std::size_t i = 0; i < 100; ++i) {
    w.learn(de(("neu" + std::to_string(i)).c_str(), ("neu" + std::to_string(i)).c_str()), now++);
  }
  check(live(w, de("oft", "oft")), "a word used twice stays when new ones come");
  check(live(w, de("neu99", "neu99")), "the newest stays");
  for (std::size_t i = 0; i < kMaxRemovedWords + 50; ++i) {
    w.remove(zh(("字" + std::to_string(i)).c_str(), "zi"), now++);
  }
  check(w.removed(zh(("字" + std::to_string(kMaxRemovedWords + 49)).c_str(), "zi")), "the newest removal stays");
  check(!w.removed(zh("字0", "zi")), "the oldest removal is forgotten");
  check(w.save().size() < 4u * 1024 * 1024, "stored size stays reasonable");
}

// ---------------------------------------------------------------- sync

// Delivers everything between the devices until nothing is left to send.
struct Net {
  std::vector<std::pair<std::string, UserWords*>> devices;
  int messages = 0;
  void run(const std::vector<std::pair<int, int>>& links) {
    for (int round = 0; round < 1000; ++round) {
      bool sent = false;
      for (auto [i, j] : links) {
        for (int dir = 0; dir < 2; ++dir) {
          auto& from = devices[static_cast<std::size_t>(dir ? j : i)];
          auto& to = devices[static_cast<std::size_t>(dir ? i : j)];
          UserWords::Bytes m = from.second->pending(to.first);
          if (m.empty()) continue;
          check(m.size() <= kMaxWordsMessage, "message size");
          sent = true;
          ++messages;
          UserWords::Receive r = to.second->receive(from.first, m);
          check(r.valid, "valid message");
          if (!r.reply.empty()) {
            UserWords::Receive back = from.second->receive(to.first, r.reply);
            check(back.valid && back.reply.empty(), "acknowledgement");
          }
        }
      }
      if (!sent) return;
    }
    check(false, "sync ends");
  }
};

void syncing() {
  UserWords a(kA), b(kB), c(kC);
  Net net{{{kA, &a}, {kB, &b}, {kC, &c}}};
  a.learn(zh("躺平", "tang ping"), 1000);
  b.learn(de("Grüß", "grüß"), 1000);
  net.run({{0, 1}});
  check(live(a, de("Grüß", "grüß")) && live(b, zh("躺平", "tang ping")), "both ways");
  int before = net.messages;
  net.run({{0, 1}});
  check(net.messages == before, "nothing is sent twice");
  // c never meets a: b passes a's word on.
  net.run({{1, 2}});
  check(live(c, zh("躺平", "tang ping")) && live(c, de("Grüß", "grüß")), "passed on by another member");
  // a and c meet for the first time: a does not know that c has its words yet.
  net.run({{0, 1}, {1, 2}, {0, 2}});
  before = net.messages;
  net.run({{0, 1}, {1, 2}, {0, 2}});
  check(net.messages == before, "no echo between three devices");

  // A removal while c is away reaches c later and wins over c's older state.
  a.remove(zh("躺平", "tang ping"), 2000);
  net.run({{0, 1}});
  check(b.removed(zh("躺平", "tang ping")), "removal reaches b");
  net.run({{1, 2}});
  check(c.removed(zh("躺平", "tang ping")) && !live(c, zh("躺平", "tang ping")), "removal reaches c later");
  // c used the word before it heard of the removal, but after it in time: it stays.
  UserWords d(kC);
  d.learn(zh("躺平", "tang ping"), 1000);
  a.learn(zh("躺平", "tang ping"), 3000);
  b.remove(zh("躺平", "tang ping"), 2500);
  Net n2{{{kA, &a}, {kB, &b}}};
  n2.run({{0, 1}});
  check(live(a, zh("躺平", "tang ping")) && live(b, zh("躺平", "tang ping")), "the newer change wins");
  // Same time stamp on two devices: both end with the same result.
  UserWords x(kA), y(kB);
  x.learn(de("Hallo", "hallo"), 5000);
  y.learn(de("Hallo", "hallo"), 4000);
  y.remove(de("Hallo", "hallo"), 5000);
  Net n3{{{kA, &x}, {kB, &y}}};
  n3.run({{0, 1}});
  check(live(x, de("Hallo", "hallo")) == live(y, de("Hallo", "hallo")), "a tie ends the same on both");
}

void syncingMany() {
  UserWords a(kA), b(kB);
  for (int i = 0; i < 15000; ++i) {
    a.learn(de(("langeswort" + std::to_string(i)).c_str(), ("langeswort" + std::to_string(i)).c_str()), 1 + i);
  }
  Net net{{{kA, &a}, {kB, &b}}};
  net.run({{0, 1}});
  check(b.size() == 15000, "many words in several messages");
  check(net.messages > 1, "split into messages");
  // An acknowledgement that never arrived: sent again, merged without change.
  a.learn(de("nochmal", "nochmal"), 99999);
  UserWords::Bytes m = a.pending(kB);
  UserWords::Receive r = b.receive(kA, m);
  check(r.valid && r.changed && !r.reply.empty(), "merged");
  UserWords::Bytes again = a.pending(kB);
  check(again == m, "unacknowledged: the same again");
  UserWords::Receive r2 = b.receive(kA, again);
  check(r2.valid && !r2.changed, "a repeat changes nothing");
  a.receive(kB, r2.reply);
  check(a.pending(kB).empty(), "acknowledged");
  // A member that left is forgotten; when it comes back it gets everything.
  check(a.forget(kB), "forget");
  check(!a.pending(kB).empty(), "everything again for a new member");
}

void damagedMessages() {
  UserWords a(kA), b(kB);
  a.learn(zh("躺平", "tang ping"), 1000);
  UserWords::Bytes m = a.pending(kB);
  std::mt19937 rng(7);
  for (int i = 0; i < 2000; ++i) {
    UserWords::Bytes bad = m;
    if (i % 3 == 0) bad.resize(rng() % bad.size());
    else bad[rng() % bad.size()] ^= static_cast<std::uint8_t>(1 + rng() % 255);
    UserWords copy = b;
    UserWords::Receive r = copy.receive(kA, bad);
    if (!r.valid) check(!r.changed && copy.save() == b.save(), "a damaged message changes nothing");
  }
  check(!b.receive(kA, {}).valid, "empty message");
  for (const auto& w : b.words()) check(!w.key.text.empty(), "no empty word");
}

// ---------------------------------------------------------------- engine

Engine sample(const std::string& dir) {
  Engine e;
  std::ifstream p(dir + "/pinyin.tsv"), g(dir + "/german.tsv");
  if (!e.loadPinyin(p) || !e.loadGerman(g)) {
    std::cout << "FAIL sample dictionaries in " << dir << "\n";
    ++failures;
  }
  return e;
}

void codes(const Engine& e) {
  auto r = e.query("nihao");
  const Candidate* c = find(r, "你好");
  check(c && c->code == "ni hao", "code of a dictionary word", r);
  r = e.query("nh");
  c = find(r, "你好");
  check(c && c->code == "ni hao", "abbreviated input, full code", r);
  r = e.query("nihoa");
  c = find(r, "你好");
  check(c && c->code == "ni hao", "swapped letters, full code", r);
  r = e.query("mingtianqu");
  c = find(r, "明天去");
  check(c && c->code == "ming tian qu", "code of a sentence", r);
  r = e.query("schoen");
  c = find(r, "schön");
  check(c && c->code == "schön" && c->key().lang == Lang::German, "German code", r);
  r = e.query("Haus");
  c = find(r, "Haus");
  check(c && c->code == "haus", "German code in lower case", r);
  r = e.query("xyzq");
  c = find(r, "xyzq");
  check(c && c->lang == Lang::Raw && c->code == "xyzq" && c->key().lang == Lang::German, "raw code", r);
}

void engineWords(const std::string& dir) {
  Engine e = sample(dir);
  codes(e);
  UserWords w(kA);

  // A new word appears and comes first, also abbreviated.
  w.learn(zh("躺平", "tang ping"), 1000);
  e.setUserWords(w);
  auto r = e.query("tangping");
  check(rank(r, "躺平") == 0, "learned word comes first", r);
  check(find(r, "躺平") && find(r, "躺平")->code == "tang ping" && find(r, "躺平")->consumed == 8,
        "learned word covers the input", r);
  r = e.query("tp");
  check(rank(r, "躺平") >= 0 && rank(r, "躺平") < 3, "learned word abbreviated", r);
  r = e.query("tangpingle");
  check(rank(r, "躺平") >= 0, "learned word as the start of a longer input", r);

  // Choosing a dictionary word moves it up: into the first three at once, first after two.
  auto before = e.query("dan");
  int base = rank(before, "单");
  check(base > 0, "单 is not first by itself", before);
  w.learn(zh("单", "dan"), 1001);
  e.setUserWords(w);
  r = e.query("dan");
  check(rank(r, "单") >= 0 && rank(r, "单") <= std::min(base, 2), "used once: among the first three", r);
  w.learn(zh("单", "dan"), 1002);
  e.setUserWords(w);
  r = e.query("dan");
  check(rank(r, "单") == 0, "used twice: first", r);
  check(std::count_if(r.begin(), r.end(), [](const Candidate& c) { return c.text == "单"; }) == 1, "no duplicate", r);

  // A word learned for the start of the input does not move before whole-input words.
  w.learn(zh("你", "ni"), 1010);
  w.learn(zh("你", "ni"), 1011);
  w.learn(zh("你", "ni"), 1012);
  e.setUserWords(w);
  r = e.query("ni");
  check(rank(r, "你") == 0, "learned single character first for its own syllable", r);
  r = e.query("nihao");
  check(rank(r, "你好") == 0 && rank(r, "你") > rank(r, "你好"), "whole-input word stays before a learned start", r);
  w.remove(zh("你", "ni"), 1013);
  e.setUserWords(w);

  // A German word typed as it is.
  w.learn(de("Kaffeeklatsch", "kaffeeklatsch"), 1003);
  e.setUserWords(w);
  r = e.query("kaffeeklatsch");
  check(rank(r, "Kaffeeklatsch") == 0 && find(r, "Kaffeeklatsch")->lang == Lang::German, "learned German word", r);
  r = e.query("kaffeek");
  check(rank(r, "Kaffeeklatsch") >= 0 && rank(r, "Kaffeeklatsch") < 3, "learned German word completed", r);

  // Removing: a learned word leaves; a dictionary word only loses what was learned about it.
  w.remove(zh("躺平", "tang ping"), 1004);
  w.remove(zh("单", "dan"), 1005);
  w.remove(zh("你好", "ni hao"), 1006);
  e.setUserWords(w);
  r = e.query("tangping", 50);
  check(rank(r, "躺平") < 0, "removed learned word", r);
  r = e.query("dan", 50);
  check(rank(r, "单") == base && rank(r, "但") == 0, "dictionary word back at its own place", r);
  r = e.query("nihao", 50);
  check(rank(r, "你好") == 0, "a removed dictionary word that was never learned stays", r);
  // Changing the caller's copy afterwards does not change the engine.
  w.learn(zh("晚安", "wan an"), 1008);
  r = e.query("wanan", 50);
  check(rank(r, "晚安") < 0, "engine has its own copy", r);
  e.setUserWords(UserWords(kA));
  r = e.query("dan", 50);
  check(rank(r, "单") >= 0, "empty words: everything is back", r);
}

void concurrent(const std::string& dir) {
  Engine e = sample(dir);
  UserWords w(kA);
  w.learn(zh("躺平", "tang ping"), 1);
  std::thread t([&] {
    for (int i = 0; i < 300; ++i) {
      auto r = e.query(i % 2 ? "tangping" : "nihao");
      check(!r.empty(), "query while words change");
    }
  });
  for (int i = 0; i < 300; ++i) {
    w.learn(de(("w" + std::to_string(i)).c_str(), ("w" + std::to_string(i)).c_str()), 2 + i);
    e.setUserWords(w);
  }
  t.join();
}

// ---------------------------------------------------------------- session

struct Source : CandidateSource {
  Engine* engine;
  explicit Source(Engine* e) : engine(e) {}
  std::vector<Candidate> query(std::string_view input, std::size_t limit, Lang) override {
    return engine->query(input, limit);
  }
};

std::vector<WordKey> all;

KeyResult key(Session& s, Key k, char32_t ch = 0) {
  KeyResult r = s.onKey(k, ch);
  all.insert(all.end(), r.learned.begin(), r.learned.end());
  return r;
}

void typeLetters(Session& s, const std::string& letters) {
  for (char ch : letters) key(s, Key::Char, static_cast<char32_t>(ch));
}

int pos(const Session& s, const std::string& text) { return rank(s.candidates(), text); }

bool learnedKey(const WordKey& k) { return std::find(all.begin(), all.end(), k) != all.end(); }

void sessionLearning(const std::string& dir) {
  Engine e = sample(dir);
  Source src(&e);

  // Space takes the first candidate: it is learned.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "nihao");
    KeyResult r = key(s, Key::Space);
    check(r.commit == "你好" && r.learned.size() == 1 && r.learned[0] == zh("你好", "ni hao"), "space learns");
  }
  // Two words chosen one after the other become one word, plus each part.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "mingtianchifan");
    int i = pos(s, "明天");
    KeyResult r1 = s.chooseAny(static_cast<std::size_t>(i));
    all.insert(all.end(), r1.learned.begin(), r1.learned.end());
    check(r1.commit == "明天" && r1.learned.size() == 1 && r1.learned[0] == zh("明天", "ming tian"),
          "a part is learned when chosen");
    int j = pos(s, "吃饭");
    check(j >= 0, "吃饭 offered for the rest", s.candidates());
    KeyResult r2 = s.chooseAny(static_cast<std::size_t>(j));
    all.insert(all.end(), r2.learned.begin(), r2.learned.end());
    check(r2.commit == "吃饭", "rest chosen");
    check(learnedKey(zh("吃饭", "chi fan")) && learnedKey(zh("明天吃饭", "ming tian chi fan")),
          "the parts make one new word");
    check(!s.composing(), "composition ended");
  }
  // Only one choice for the whole input: no extra word.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "mingtian");
    KeyResult r = key(s, Key::Space);
    check(r.learned.size() == 1, "one word, learned once");
  }
  // Punctuation takes the best candidates for the user: they are learned, but no new word is made.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "nihao");
    KeyResult r = key(s, Key::Char, U',');
    check(r.commit.rfind("你好", 0) == 0, "punctuation commits");
    check(learnedKey(zh("你好", "ni hao")), "punctuation learns the word");
  }
  // A word typed as it is: Enter learns it as German when it is long enough.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "Kaffeeklatsch");
    KeyResult r = key(s, Key::Enter);
    check(r.commit == "Kaffeeklatsch" && r.learned.size() == 1 &&
              r.learned[0] == de("Kaffeeklatsch", "kaffeeklatsch"),
          "enter learns the typed word");
  }
  {
    Session s(src);
    all.clear();
    typeLetters(s, "qx");
    KeyResult r = key(s, Key::Enter);
    check(r.commit == "qx" && r.learned.empty(), "too short to learn");
  }
  {
    Session s(src);
    all.clear();
    typeLetters(s, "abc");
    key(s, Key::Char, U'1');
    check(std::none_of(all.begin(), all.end(), [](const WordKey& k) { return k.text.find('1') != std::string::npos; }),
          "digits are not learned");
  }
  // The raw candidate chosen from the list is learned too.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "zzwort");
    int i = pos(s, "zzwort");
    check(i >= 0, "raw offered", s.candidates());
    if (i >= 0) {
      KeyResult r = s.chooseAny(static_cast<std::size_t>(i));
      check(r.learned.size() == 1 && r.learned[0] == de("zzwort", "zzwort"), "raw choice learned");
    }
  }
  // Backspace, escape and moving around learn nothing.
  {
    Session s(src);
    all.clear();
    typeLetters(s, "nihao");
    key(s, Key::Backspace);
    key(s, Key::Escape);
    check(all.empty(), "no learning without a commit");
  }
}

void sessionRequery(const std::string& dir) {
  Engine e = sample(dir);
  Source src(&e);
  UserWords w(kA);
  w.learn(zh("单", "dan"), 1);
  w.learn(zh("单", "dan"), 2);
  e.setUserWords(w);
  Session s(src);
  typeLetters(s, "dan");
  check(pos(s, "单") == 0, "单 first after learning", s.candidates());
  w.remove(s.candidates()[0].key(), 3);
  e.setUserWords(w);
  s.requery();
  check(pos(s, "单") > 0 && pos(s, "但") == 0 && s.composing() && s.input() == "dan", "requery after removing",
        s.candidates());
  check(s.selected() == 0, "selection back to the first");
}

// Sentences from learned words compete fairly with those from the dictionary.
void learnedInSentences(const std::string& dir) {
  Engine e;
  std::ifstream p(dir + "/../dict/pinyin.tsv", std::ios::binary), m(dir + "/../dict/chinese.lm", std::ios::binary);
  check(e.loadPinyin(p) && e.loadLanguageModel(m), "large dictionaries load");
  const char* inputs[] = {"zhezmkn", "zhezenmekeneng", "woxhn", "jintianwanshangwomenquchifan"};
  std::vector<std::string> before;
  for (const char* q : inputs) before.push_back(e.query(q, 5)[0].text);
  check(before[0] == "这怎么可能", "abbreviated sentence without learned words: " + before[0]);
  UserWords w(kA);
  std::uint64_t now = 10;
  for (const auto& k : {zh("这周", "zhe zhou"), zh("门口", "men kou"), zh("你", "ni"), zh("嗯", "n"), zh("能", "neng"),
                        zh("这", "zhe"), zh("张", "zhang"), zh("们", "men"), zh("看", "kan"), zh("您", "nin"),
                        zh("我", "wo"), zh("想", "xiang"), zh("好", "hao"), zh("今天", "jin tian"), zh("去", "qu"),
                        zh("玩", "wan"), zh("上", "shang")}) {
    w.learn(k, ++now);
  }
  e.setUserWords(w);
  for (std::size_t i = 0; i < before.size(); ++i) {
    const auto r = e.query(inputs[i], 5);
    check(r[0].text == before[i], std::string("learned words do not make worse sentences: ") + inputs[i], r);
  }
  // A learned word that only fits with swapped or missing letters does not pass the word that was typed.
  for (int i = 0; i < 5; ++i) {
    w.learn(zh("时候", "shi hou"), ++now);
    w.learn(zh("真", "zhen"), ++now);
    w.learn(zh("怎么", "zen me"), ++now);
  }
  e.setUserWords(w);
  check(rank(e.query("shuo", 9), "说") == 0, "说 for shuo", e.query("shuo", 9));
  check(rank(e.query("shihou", 9), "时候") == 0, "时候 for shihou");
  check(rank(e.query("zhe", 9), "这") == 0, "这 for zhe", e.query("zhe", 9));
  check(rank(e.query("zm", 9), "怎么") == 0, "learned word for its initials");
  // A word that only the user has works inside a sentence.
  w.learn(zh("柏朝", "bai chao"), ++now);
  w.learn(zh("柏朝", "bai chao"), ++now);
  e.setUserWords(w);
  const auto r = e.query("jintianbaichaolaile", 5);
  check(rank(r, "今天柏朝来了") >= 0, "a learned word inside a sentence", r);
}

// Learned words when three languages are on.
void threeLanguages() {
  Engine e;
  std::istringstream z("和\the\t900\n喝\the\t90\n你\tni\t900\n");
  std::istringstream g("Haus\t50\nHose\t50\n");
  std::istringstream n("he\t500\nher\t100\nhouse\t50\nmeeting\t50\n");
  check(e.loadPinyin(z) && e.loadGerman(g) && e.loadEnglish(n), "small dictionaries load");
  const Context zhLast{Lang::Chinese, ""}, enLast{Lang::English, ""}, deLast{Lang::German, ""};
  UserWords w(kA);
  for (int i = 0; i < 5; ++i) w.learn(de("he", "he"), 10 + i);
  for (int i = 0; i < 3; ++i) w.learn(zh("和", "he"), 20 + i);
  w.learn(de("meeting", "meeting"), 30);
  e.setUserWords(w);
  auto r = e.query("he", 9, zhLast);
  check(rank(r, "和") == 0, "English off: a learned English word does not stay before Chinese", r);
  check(rank(e.query("meeting", 9, zhLast), "meeting") == 0, "but it stays where Chinese has nothing");
  e.setLanguages({true, true, true});
  r = e.query("he", 9, zhLast);
  check(rank(r, "和") == 0 && rank(r, "he") > 0 && rank(r, "he") < 3, "after Chinese the Chinese word leads", r);
  r = e.query("he", 9, enLast);
  check(rank(r, "he") == 0 && rank(r, "和") > 0 && rank(r, "和") < 3, "after English the English word leads", r);
  check(r[0].lang == Lang::English && r[0].key() == de("he", "he"), "stored as a word in Latin letters", r);
  r = e.query("meeting", 9, deLast);
  check(rank(r, "meeting") == 0 && r[0].lang == Lang::English, "language of a learned word from the dictionary", r);
  e.setLanguages({false, false, true});
  check(rank(e.query("he", 9, enLast), "和") < 0, "learned Chinese words go with Chinese");
  e.setLanguages({true, false, false});
  check(rank(e.query("he", 9, zhLast), "he") == static_cast<int>(e.query("he", 9, zhLast).size()) - 1,
        "learned Latin words go when neither German nor English is on");

  // Another thread switches the languages while queries run.
  std::thread t([&] {
    for (int i = 0; i < 2000; ++i) e.setLanguages({true, i % 2 == 0, i % 3 == 0});
  });
  bool ok = true;
  for (int i = 0; i < 2000; ++i) ok &= rank(e.query("he", 9, zhLast), "和") == 0;
  t.join();
  check(ok, "queries while the languages change");
}

// ---------------------------------------------------------------- phrases

std::string joined(const UserWords& w) {
  std::string out;
  for (const auto& p : w.phrases()) out += p.code + ":" + p.text + (p.consumed ? "/" + std::to_string(p.consumed) : "") + ";";
  return out;
}

void phrases() {
  check(UserWords::phraseCode("DiZhi") == "dizhi" && UserWords::phraseCode("ÜBß") == "übß", "code in lower case");
  check(UserWords::phraseCode("xi'an") == "xi'an" && UserWords::phraseCode("'a").empty(), "apostrophe inside");
  check(UserWords::phraseCode("").empty() && UserWords::phraseCode("a b").empty() &&
            UserWords::phraseCode("a=b").empty() && UserWords::phraseCode("é").empty(), "only what can be typed");
  check(!UserWords::phraseCode(std::string(48, 'a')).empty() && UserWords::phraseCode(std::string(49, 'a')).empty(), "longest code");
  check(UserWords::phraseCode("DZ12b") == "dz12b" && UserWords::phraseCode("1Dz") == "1dz" && UserWords::phraseCode("123") == "123", "digits");
  check(UserWords::validPhraseText("Str. 5, 上海") && !UserWords::validPhraseText("") && !UserWords::validPhraseText(" \xE3\x80\x80") &&
            !UserWords::validPhraseText("a\nb") && !UserWords::validPhraseText("\xFF") &&
            UserWords::validPhraseText(std::string(kMaxPhraseBytes, 'x')) &&
            !UserWords::validPhraseText(std::string(kMaxPhraseBytes + 1, 'x')), "usable texts");
  check(UserWords::phraseKey("1 a", "x").lang == Lang::None && UserWords::phraseKey("ab", "x", 3).lang == Lang::None, "no key");

  UserWords w(kA);
  const WordKey one = UserWords::phraseKey("dz", "上海市");
  check(!w.addPhrase(zh("上海", "shang hai"), 1) && !w.addPhrase(WordKey{}, 1), "only phrase keys");
  check(w.addPhrase(one, 10) && w.addPhrase(UserWords::phraseKey("DZ", "Hauptstr. 5"), 11), "two on one code");
  check(joined(w) == "dz:Hauptstr. 5;dz:上海市;", "newest first");
  check(w.addPhrase(one, 12) && joined(w) == "dz:上海市;dz:Hauptstr. 5;", "adding again brings it to the front");
  check(w.words().empty() && w.size() == 0, "not among the learned words");
  check(!w.learn(one, 13), "never learned");

  std::string text;
  for (int i = 0; i < 199; ++i) text += "长";  // 597 bytes, no piece ends at 64
  check(w.addPhrase(UserWords::phraseKey("abc", text), 20) && w.phrases().front().text == text, "long text");
  check(w.addPhrase(UserWords::phraseKey("nihao", "你", 2), 21) && w.phrases().front().consumed == 2, "part of the input");
  check(w.addPhrase(UserWords::phraseKey("nihao", "你"), 22) && w.phrases().size() == 4 && w.phrases().front().consumed == 0,
        "one text only once on a code");

  auto loaded = UserWords::load(kA, w.save());
  check(loaded && joined(*loaded) == joined(w), "stored");
  UserWords b(kB);
  bool sent = false;
  UserWords::Bytes bytes = w.pending(kB);
  if (!bytes.empty()) sent = b.receive(kA, bytes).changed;
  check(sent && joined(b) == joined(w), "sent to another device");
  check(b.remove(UserWords::phraseKey("abc", text), 40) && b.phrases().size() == 3, "long text removed");
  check(!b.remove(UserWords::phraseKey("abc", text), 41) && !b.remove(UserWords::phraseKey("abc", "x"), 41), "nothing left to remove");
  check(b.remove(UserWords::phraseKey("nihao", "你", 2), 42), "removed whatever it replaces");
  bytes = b.pending(kA);
  check(w.receive(kB, bytes).changed && joined(w) == "dz:上海市;dz:Hauptstr. 5;", "removal arrives");

  UserWords full(kA);
  full.addPhrase(one, 1);
  for (std::size_t i = 0; i < kMaxUserWords + 5; ++i) full.learn(de(("w" + std::to_string(i)).c_str(), "w"), 2 + i);
  check(full.phrases().size() == 1 && full.size() == kMaxUserWords - 1, "learned words make room, not phrases");
  UserWords many(kA);
  auto code = [](std::size_t i) { return std::string(1, char('a' + i / 676)) + char('a' + i / 26 % 26) + char('a' + i % 26); };
  for (std::size_t i = 0; i < kMaxPhrases; ++i) many.addPhrase(UserWords::phraseKey(code(i), "x"), i + 1);
  check(many.phrases().size() == kMaxPhrases && !many.addPhrase(UserWords::phraseKey("zzz", "x"), 5000), "as many as there may be");
  check(many.addPhrase(UserWords::phraseKey("aaa", "x"), 5001) && many.phrases().front().code == "aaa", "known ones still move");
}

void clearing() {
  UserWords w(kA), b(kB);
  auto send = [](UserWords& from, const std::string& id, UserWords& to, const std::string& toId) {
    const UserWords::Bytes bytes = from.pending(toId);
    if (!bytes.empty()) from.receive(toId, to.receive(id, bytes).reply);
  };
  check(!w.forgetLearned(1) && !w.removeAllPhrases(1), "nothing to clear");
  w.learn(zh("躺平", "tang ping"), 10);
  w.learn(de("Termin", "termin"), 11);
  w.addPhrase(UserWords::phraseKey("dz1", "上海市"), 12);
  std::string text;
  for (int i = 0; i < 100; ++i) text += "长";
  w.addPhrase(UserWords::phraseKey("abc", text), 13);
  send(w, kA, b, kB);
  check(b.size() == 2 && b.phrases().size() == 2, "both devices have them");
  check(w.forgetLearned(5) && w.size() == 0 && w.phrases().size() == 2, "learned words gone, phrases stay");
  check(!w.forgetLearned(20), "only once");
  send(w, kA, b, kB);
  check(b.size() == 0 && b.phrases().size() == 2, "on the other device too");
  check(w.learn(zh("躺平", "tang ping"), 30) && weight(w, zh("躺平", "tang ping")) == 1, "learned from the start again");
  check(w.removeAllPhrases(31) && w.phrases().empty() && w.size() == 1, "phrases gone, learned words stay");
  send(w, kA, b, kB);
  check(b.phrases().empty() && b.size() == 1, "phrases gone on the other device too");
  const auto loaded = UserWords::load(kA, w.save());
  check(loaded && loaded->phrases().empty() && loaded->size() == 1, "stored");
}

void phraseDigits(const std::string& dir) {
  Engine e = sample(dir);
  Source source(&e);
  Session s(source);
  auto typed = [&](const char* text) {
    s.reset();
    KeyResult last;
    for (const char* c = text; *c; ++c) last = s.onKey(Key::Char, static_cast<unsigned char>(*c));
    return last;
  };
  typed("nihao");
  const std::string first = s.candidates()[0].text;
  check(!s.takesDigit('1') && typed("nihao1").commit == first && !s.composing(), "without phrases a digit chooses");
  UserWords w(kA);
  w.addPhrase(UserWords::phraseKey("dz1", "上海市"), 1);
  w.addPhrase(UserWords::phraseKey("dz20", "北京市"), 2);
  w.addPhrase(UserWords::phraseKey("dz", "地址"), 3);
  e.setUserWords(w);
  check(typed("dz1").commit.empty() && s.input() == "dz1" && s.candidates()[0].text == "上海市", "a digit of the code", s.candidates());
  KeyResult k = s.onKey(Key::Space);
  check(k.commit == "上海市" && k.learned.empty() && !s.composing(), "taken like other phrases");
  check(typed("DZ2").commit.empty() && s.candidates()[0].text == "北京市" && s.candidates()[0].code == "=dz20",
        "offered before the code is complete", s.candidates());
  check(typed("dz20").commit.empty() && s.input() == "dz20" && s.candidates()[0].text == "北京市", "two digits", s.candidates());
  check(typed("dz3").commit != "" || s.input() == "dz", "another digit chooses as before", s.candidates());
  check(typed("nihao1").commit == first, "other input is not affected");
  typed("dz1");
  check(s.onKey(Key::Char, '1').commit == "上海市", "a digit after the code chooses");
  typed("dz1");
  s.onKey(Key::Backspace);
  check(s.input() == "dz" && s.candidates()[0].text == "地址", "back to the letters", s.candidates());
  typed("dz1");
  k = s.onKey(Key::Enter);
  check(k.commit == "dz1" && k.learned.empty(), "enter gives what was typed");
  s.reset();
  check(!s.onKey(Key::Char, '1').handled, "a digit alone is not input");
}

// Codes that start with digits: the digits go to the application, a phrase takes their place.
void codesOfDigits(const std::string& dir) {
  Engine e = sample(dir);
  Source source(&e);
  Session s(source);
  s.setSmartSpace(true);
  UserWords w(kA);
  w.addPhrase(UserWords::phraseKey("123", "上海市"), 1);
  w.addPhrase(UserWords::phraseKey("123", "Hauptstr. 5"), 2);
  w.addPhrase(UserWords::phraseKey("1dz", "地址一"), 3);
  w.addPhrase(UserWords::phraseKey("2dz3", "地址二"), 4);
  e.setUserWords(w);
  for (char32_t c : U"123") {
    if (c) check(!s.wouldHandle(Key::Char, c) && !s.onKey(Key::Char, c).handled, "digits stay with the application");
  }
  for (const char* before : {"", "1", "12", "1234", "0123", "123 ", "12 3", "1,23", "a123", "ü123", "123a"}) {
    check(!s.suggest(before) && s.suggestions().empty(), std::string("nothing for ") + before);
  }
  for (const char* before : {"123", "Tel. 123", "电话123", "(123", "'123"}) {
    check(s.suggest(before) && s.suggestions().size() == 2 && s.suggestions()[0].text == "Hauptstr. 5" &&
              s.suggestedFor() == "123", std::string("suggested for ") + before, s.suggestions());
  }
  check(!s.composing() && !s.wouldHandle(Key::Space) && !s.wouldHandle(Key::Enter) && !s.wouldHandle(Key::Tab),
        "every key still belongs to the application");
  check(!s.onKey(Key::Space).handled && s.suggestions().empty(), "the next key ends it");
  check(!s.takeSuggestion(0).handled, "then there is nothing to take");
  s.suggest("电话123");
  check(!s.takeSuggestion(2).handled, "no third one");
  KeyResult k = s.takeSuggestion(1);
  check(k.handled && k.commit == "上海市" && k.deleteBefore == 3 && k.deleteText == "123" && k.learned.empty(), "takes the place of the digits");
  check(s.suggestions().empty() && !s.composing(), "only once");

  auto typed = [&](const char* before, const char* text) {
    s.reset();
    s.setBefore(before);
    KeyResult last;
    for (const char* c = text; *c; ++c) last = s.onKey(Key::Char, static_cast<unsigned char>(*c));
    return last;
  };
  typed("Nr. 1", "dz");
  check(s.input() == "dz" && s.candidates()[0].text == "地址一", "letters after the digits", s.candidates());
  check(s.pinKey(0) == UserWords::phraseKey("1dz", "地址一"), "its key is that of the phrase");
  k = s.onKey(Key::Space);
  check(k.commit == "地址一" && k.deleteBefore == 1 && k.deleteText == "1" && k.learned.empty() && !s.composing(), "digits and letters replaced");
  typed("1", "dz");
  k = s.onKey(Key::Char, '!');
  check(k.commit.rfind("地址一", 0) == 0 && k.deleteText == "1", "also before punctuation");
  typed("1", "dz");
  k = s.onKey(Key::Enter);
  check(k.commit == "dz" && k.deleteBefore == 0 && k.deleteText.empty(), "enter keeps what was typed");
  for (const char* before : {"", "1 ", "11", "a1", "2"}) {
    typed(before, "dz");
    check(rank(s.candidates(), "地址一") < 0, std::string("not after ") + before, s.candidates());
  }
  typed("1", "dz");
  k = s.chooseAny(1);
  check(k.deleteBefore == 0 && k.deleteText.empty(), "other candidates leave the digits");
  typed("2", "dz3");
  check(s.input() == "dz3" && s.candidates()[0].text == "地址二", "digits on both sides", s.candidates());
  k = s.onKey(Key::Space);
  check(k.commit == "地址二" && k.deleteText == "2", "all of it replaced");
  const auto loaded = UserWords::load(kA, w.save());
  check(loaded && loaded->phrases().size() == 4, "stored");
}

void phraseCandidates(const std::string& dir) {
  Engine e = sample(dir);
  const auto plain = e.query("nihao", 9);
  UserWords w(kA);
  w.addPhrase(UserWords::phraseKey("nihao", "您好，请问"), 1);
  w.addPhrase(UserWords::phraseKey("qqq", "Mit freundlichen Grüßen"), 2);
  e.setUserWords(w);
  auto r = e.query("nihao", 9);
  check(rank(r, "您好，请问") == 0 && r[0].consumed == 5 && r[0].lang == Lang::Chinese, "phrase first", r);
  check(r.size() == plain.size() + 1 && r[1].text == plain[0].text && r[2].text == plain[1].text, "the others keep their order", r);
  UserWords without = w;
  check(without.remove(r[0].key(), 3) && without.phrases().size() == 1, "its key removes it", r);
  check(rank(e.query("nihaoo", 9), "您好，请问") < 0 && rank(e.query("niha", 9), "您好，请问") < 0, "only the whole code");
  check(rank(e.query("QQQ", 9), "Mit freundlichen Grüßen") == 0, "capitals do not matter");
  e.setLanguages({true, false, false});
  check(rank(e.query("qqq", 9), "Mit freundlichen Grüßen") == 0, "whatever languages are on");
  e.setLanguages({true, true, false});

  // Putting candidates first, through the session as the front ends do.
  Source source(&e);
  Session s(source);
  s.setSmartSpace(true);
  auto typed = [&](const char* text) { s.reset(); for (const char* c = text; *c; ++c) s.onKey(Key::Char, static_cast<unsigned char>(*c)); };
  auto indexOf = [&](const std::string& text) { return static_cast<std::size_t>(rank(s.candidates(), text)); };
  w.remove(UserWords::phraseKey("nihao", "您好，请问"), 5);
  e.setUserWords(w);
  typed("nihao");
  check(s.pinKey(99).lang == Lang::None, "no such candidate");
  const std::size_t at = indexOf("你");
  check(at > 0 && at < s.candidates().size(), "a candidate for a part of the input", s.candidates());
  if (at < s.candidates().size()) {
    const Candidate wanted = s.candidates()[at];
    check(w.addPhrase(s.pinKey(at), 10), "put first");
    e.setUserWords(w);
    s.requery();
    check(s.candidates()[0].text == wanted.text && s.candidates()[0].consumed == wanted.consumed &&
              s.candidates()[0].key() == wanted.key(), "it stays the same word", s.candidates());
    check(rank(s.candidates(), "你好") == 1, "the former first is second", s.candidates());
    KeyResult k = s.onKey(Key::Space);
    check(k.commit == wanted.text && !k.learned.empty() && k.learned[0] == wanted.key(), "and is still learned");
    typed("nihao");
    check(w.remove(s.pinKey(0), 11), "taken back with the same key");
    e.setUserWords(w);
    s.requery();
    check(s.candidates()[0].text == "你好", "as before", s.candidates());
  }
  typed("Haus");
  check(s.pinKey(indexOf("HAUS")).lang == Lang::None, "not a candidate");
  typed("Ich");
  {
    check(s.pinKey(indexOf("Ich")) == UserWords::phraseKey("ich", "ich"), "without the capital of the input", s.candidates());
  }
  typed("qxz");
  check(w.addPhrase(s.pinKey(indexOf("qxz")), 20), "the input itself can go first");
  e.setUserWords(w);
  s.requery();
  check(s.candidates()[0].text == "qxz" && UserWords::isPhrase(s.candidates()[0].key()), "and be removed again", s.candidates());

  typed("Qqq");
  check(s.candidates()[0].text == "Mit freundlichen Grüßen", "through the session", s.candidates());
  KeyResult k = s.onKey(Key::Space);
  check(k.commit == "Mit freundlichen Grüßen" && k.learned.empty(), "inserted as it is: no space, not learned");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : "data/sample";
  learning();
  removing();
  storing();
  limits();
  syncing();
  syncingMany();
  damagedMessages();
  engineWords(dir);
  concurrent(dir);
  sessionLearning(dir);
  sessionRequery(dir);
  learnedInSentences(dir);
  threeLanguages();
  phrases();
  phraseCandidates(dir);
  clearing();
  phraseDigits(dir);
  codesOfDigits(dir);
  std::cout << checks << " checks, " << failures << " failures\n";
  return failures == 0 ? 0 : 1;
}
