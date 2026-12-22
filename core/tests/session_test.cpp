#include "mk/session.h"

#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace mk;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << "\n";
}

void same(const std::string& got, const std::string& want, const std::string& name) {
  check(got == want, name + ": got \"" + got + "\", want \"" + want + "\"");
}

Candidate zh(const char* text, std::size_t consumed) { return {text, Lang::Chinese, consumed, 1.0}; }
Candidate de(const char* text, std::size_t consumed) { return {text, Lang::German, consumed, 1.0}; }

Candidate en(const char* text, std::size_t consumed) { return {text, Lang::English, consumed, 1.0}; }

struct Fake : CandidateSource {
  std::map<std::string, std::vector<Candidate>> answers;
  Lang last = Lang::None;
  int calls = 0;
  std::vector<Candidate> query(std::string_view input, std::size_t, Lang l) override {
    ++calls;
    last = l;
    auto it = answers.find(std::string(input));
    return it == answers.end() ? std::vector<Candidate>{} : it->second;
  }
};

// Every key goes through here, so wouldHandle is compared in every state.
KeyResult press(Session& s, Fake& f, Key key, char32_t ch = 0) {
  int calls = f.calls;
  bool would = s.wouldHandle(key, ch);
  check(f.calls == calls, "wouldHandle does not query");
  KeyResult r = s.onKey(key, ch);
  check(would == r.handled, "wouldHandle agrees, key " + std::to_string(static_cast<int>(key)) +
                                " char " + std::to_string(static_cast<unsigned>(ch)));
  if (!r.handled) check(r.commit.empty(), "unhandled key commits nothing");
  return r;
}

std::string type(Session& s, Fake& f, const std::u32string& text) {
  std::string out;
  for (char32_t c : text) {
    KeyResult r = press(s, f, c == U' ' ? Key::Space : Key::Char, c == U' ' ? 0 : c);
    if (r.handled) out += r.commit;
    else out += static_cast<char>(c);  // the application inserts it
  }
  return out;
}

void fill(Fake& f) {
  f.answers["nihao"] = {zh("你好", 5), zh("拟好", 5), zh("你", 2)};
  f.answers["hao"] = {zh("好", 3), zh("号", 3)};
  f.answers["haus"] = {de("Haus", 4), de("haus", 4), zh("哈", 2)};
  f.answers["us"] = {};
  f.answers["ich"] = {de("ich", 3)};
  f.answers["Ich"] = {de("ich", 3)};
  f.answers["gehe"] = {de("gehe", 4)};
  f.answers["über"] = {de("über", 5)};
  f.answers["Über"] = {de("über", 5), de("Über", 5)};
  std::vector<Candidate> many;
  static const std::vector<std::string> names{"a1", "a2", "a3", "a4", "a5", "a6",
                                              "a7", "a8", "a9", "b1", "b2", "b3"};
  for (const auto& n : names) many.push_back(zh(n.c_str(), 2));
  f.answers["ma"] = many;
}

void typing() {
  Fake f;
  fill(f);
  Session s(f);
  same(type(s, f, U"nihao "), "你好", "space takes the first candidate");
  check(!s.composing() && s.page().empty() && s.pageCount() == 0, "nothing left");
  same(type(s, f, U"ich gehe "), "ich gehe ", "German words get their space");
  same(type(s, f, U"nihao haus "), "你好Haus ", "mixed without switching");
  same(type(s, f, U"haus."), "Haus.", "punctuation directly after a word");
  same(type(s, f, U"nihao,"), "你好，", "Chinese punctuation after Chinese");
  same(type(s, f, U"haus,nihao?"), "Haus,你好？", "punctuation follows the language");
  same(type(s, f, U"Ich "), "Ich ", "typed capital is kept");
  same(type(s, f, U"über Über "), "über Über ", "umlaut input");
  same(type(s, f, U"qwx "), "qwx ", "unknown word is typed as it is");
  same(type(s, f, U"haus1"), "Haus ", "a German word taken with a digit gets its space too");
  same(type(s, f, U"nihao3"), "你", "partial candidate");
  same(s.input(), "hao", "rest stays in the composition");
  same(type(s, f, U" "), "好", "rest can be taken");
  same(type(s, f, U"nihao3)"), "你好）", "punctuation takes everything");
}

void contextPassing() {
  Fake f;
  fill(f);
  Session s(f);
  type(s, f, U"n");
  check(f.last == Lang::None, "no language at first");
  press(s, f, Key::Escape);
  type(s, f, U"nihao h");
  check(f.last == Lang::Chinese, "Chinese is passed on");
  press(s, f, Key::Escape);
  type(s, f, U"haus h");
  check(f.last == Lang::German, "German is passed on");
  press(s, f, Key::Escape);
  type(s, f, U"nihao h");
  s.reset();
  check(!s.composing(), "reset drops the composition");
  type(s, f, U"n");
  check(f.last == Lang::None, "reset forgets the language");
}

void editing() {
  Fake f;
  fill(f);
  Session s(f);
  type(s, f, U"haü");
  press(s, f, Key::Backspace);
  same(s.input(), "ha", "backspace removes a whole character");
  press(s, f, Key::Backspace);
  press(s, f, Key::Backspace);
  check(!s.composing(), "backspace to empty");
  check(!press(s, f, Key::Backspace).handled, "then it belongs to the application");
  type(s, f, U"nihao");
  KeyResult r = press(s, f, Key::Escape);
  check(r.handled && r.commit.empty() && !s.composing(), "escape drops the input");
  check(!press(s, f, Key::Escape).handled, "escape while idle");
  type(s, f, U"NiHao");
  r = press(s, f, Key::Enter);
  check(r.handled && !s.composing(), "enter ends the composition");
  same(r.commit, "NiHao", "enter commits the input as typed");
  check(!press(s, f, Key::Enter).handled, "enter while idle");
  type(s, f, U"xi'an");
  same(s.input(), "xi'an", "separator while composing");
  s.reset();
  check(!press(s, f, Key::Char, U'\'').handled, "apostrophe while idle");
  for (Key k : {Key::Space, Key::Left, Key::Right, Key::Up, Key::Down, Key::PageUp, Key::PageDown, Key::Tab}) {
    check(!press(s, f, k).handled, "navigation while idle");
  }
  type(s, f, std::u32string(70, U'a'));
  check(s.input().size() == Session::kMaxInput, "input is limited");
  s.reset();
  type(s, f, std::u32string(63, U'a') + U"ü");
  check(s.input().size() == 63, "no half character at the limit");
  s.reset();
  type(s, f, U"a");
  r = press(s, f, Key::Char, U'\x01');
  check(r.handled && r.commit.empty() && s.input() == "a", "control character is ignored");
}

void paging() {
  Fake f;
  fill(f);
  Session s(f);
  type(s, f, U"ma");
  check(s.pageCount() == 3 && s.page().size() == 5 && s.pageIndex() == 0, "13 candidates, 3 pages");
  press(s, f, Key::PageUp);
  check(s.pageIndex() == 0 && s.selected() == 0, "no page before the first");
  for (int i = 0; i < 5; ++i) press(s, f, Key::Right);
  check(s.pageIndex() == 1 && s.selected() == 0, "right moves across pages");
  press(s, f, Key::Left);
  check(s.pageIndex() == 0 && s.selected() == 4, "left moves back");
  press(s, f, Key::Down);
  check(s.pageIndex() == 1 && s.selected() == 0, "down goes to the next page");
  press(s, f, Key::PageDown);
  check(s.pageIndex() == 2 && s.page().size() == 3, "last page is short");
  check(s.page().back().text == "ma" && s.page().back().lang == Lang::Raw, "raw input is added last");
  press(s, f, Key::PageDown);
  check(s.pageIndex() == 2, "no page after the last");
  KeyResult r = press(s, f, Key::Char, U'5');
  check(r.handled && r.commit.empty() && s.composing(), "missing candidate is ignored");
  for (char32_t c : {U'6', U'9', U'0'}) {
    r = press(s, f, Key::Char, c);
    check(r.handled && r.commit.empty() && s.composing(), "other digits are ignored");
  }
  check(!s.choose(3).handled && !s.choose(99).handled, "choose out of range");
  for (int i = 0; i < 5; ++i) press(s, f, Key::Right);
  check(s.pageIndex() == 2 && s.selected() == 2, "right stops at the end");
  press(s, f, Key::Tab);
  check(s.pageIndex() == 0 && s.selected() == 0, "tab wraps around");
  press(s, f, Key::PageDown);
  same(s.choose(1).commit, "a7", "choose on the second page");
  check(!s.choose(0).handled, "choose while idle");
  type(s, f, U"ma");
  s.setPageKeys(true);
  r = press(s, f, Key::Char, U'=');
  check(r.handled && r.commit.empty() && s.pageIndex() == 1 && s.selected() == 0, "= is the next page");
  press(s, f, Key::Char, U'=');
  press(s, f, Key::Char, U'=');
  check(s.pageIndex() == 2 && s.composing(), "= stops at the last page");
  r = press(s, f, Key::Char, U'-');
  check(r.handled && r.commit.empty() && s.pageIndex() == 1 && s.selected() == 0, "- is the previous page");
  press(s, f, Key::Char, U'-');
  press(s, f, Key::Char, U'-');
  check(s.pageIndex() == 0 && s.composing(), "- stops at the first page");
  same(s.input(), "ma", "- and = are not typed");
  s.reset();
  s.setPageKeys(false);
  type(s, f, U"ma");
  press(s, f, Key::PageDown);
  type(s, f, U"x");
  check(s.pageIndex() == 0 && s.selected() == 0, "new input goes back to the first candidate");
}

void punctuation() {
  Fake f;
  fill(f);
  Session s(f);
  check(!press(s, f, Key::Char, U',').handled, "no mapping at first");
  type(s, f, U"nihao ");
  same(type(s, f, U",.?!:;()"), "，。？！：；（）", "all mapped characters");
  check(!press(s, f, Key::Char, U'-').handled, "unmapped character");
  same(type(s, f, U"3.14"), "3.14", "decimal point stays");
  same(type(s, f, U" ."), " 。", "digit rule ends with the next key");
  same(type(s, f, U"10:30,5"), "10:30,5", "time and comma stay");
  same(type(s, f, U"5!"), "5！", "other marks after a digit");
  type(s, f, U"haus ");
  check(!press(s, f, Key::Char, U'.').handled, "no mapping after German");
  type(s, f, U"nihao ");
  press(s, f, Key::Enter);
  check(!press(s, f, Key::Char, U'.').handled, "a new line starts fresh");
  same(type(s, f, U"nihao-"), "你好-", "unmapped character ends a composition");
}

void badSource() {
  Fake f;
  f.answers["haü"] = {zh("坏", 3), zh("空", 0), zh("长", 9), zh("", 2), zh("哈", 2), zh("哈", 2)};
  Session s(f);
  type(s, f, U"haü");
  auto p = s.page();
  check(p.size() == 2 && p[0].text == "哈" && p[1].text == "haü", "broken candidates are dropped");
  same(type(s, f, U"1"), "哈", "valid one works");
  same(s.input(), "ü", "rest is whole characters");
  s.reset();
  same(type(s, f, U"abc def."), "abc def.", "typing works without a server");
}

void realEngine() {
  struct Local : CandidateSource {
    Engine& e;
    explicit Local(Engine& engine) : e(engine) {}
    std::vector<Candidate> query(std::string_view i, std::size_t n, Lang l) override {
      e.setLastLang(l);
      return e.query(i, n);
    }
  };
  Engine e;
  Local source(e);
  Session s(source);
  for (int n = 0; n < 2000; ++n) {
    s.onKey(Key::Char, static_cast<char32_t>(U'a' + n % 26));
    if (n % 7 == 0) s.onKey(Key::Space);
  }
  check(s.input().size() <= Session::kMaxInput, "empty engine is harmless");
}

void textBefore() {
  struct Seen : CandidateSource {
    std::string before;
    std::vector<Candidate> query(std::string_view, std::size_t, Lang) override { return {}; }
    std::vector<Candidate> query(std::string_view input, std::size_t, const Context& c) override {
      before = c.before;
      if (input == "nihao") return {zh("你好", 5), zh("你", 2)};
      return {};
    }
  };
  Seen f;
  Session s(f);
  s.onKey(Key::Char, U'n');
  check(f.before.empty(), "no text at first");
  s.reset();
  s.setBefore("Das ");
  for (char32_t c : std::u32string(U"nihao")) s.onKey(Key::Char, c);
  same(f.before, "Das ", "the text before reaches the source");
  s.onKey(Key::Char, U'2');
  same(f.before, "Das 你", "a part taken from the input stands before the rest");
  s.reset();
  s.onKey(Key::Char, U'n');
  check(f.before.empty(), "reset forgets it");
  s.reset();
  std::string longText;
  for (int i = 0; i < 100; ++i) longText += "\xE4\xBD\xA0";
  s.setBefore(longText);
  s.onKey(Key::Char, U'n');
  same(f.before, longText.substr(0, 255), "only whole characters of the end are kept");
}

void autoSpaceAndPunct() {
  Fake f;
  fill(f);
  {
    Session s(f);
    type(s, f, U"haus");
    KeyResult r = s.chooseAny(0);
    same(r.commit, "Haus ", "a touched German word gets its space");
    type(s, f, U"haus");
    same(s.choose(0).commit, "Haus ", "a clicked German word gets its space");
    type(s, f, U"nihao");
    same(s.chooseAny(0).commit, "你好", "Chinese words get no space");
    type(s, f, U"haus ");
    check(!press(s, f, Key::Char, U'.').handled, "without smart space the application types the full stop");
  }
  {
    Session s(f);
    s.setSmartSpace(true);
    type(s, f, U"haus ");
    KeyResult r = press(s, f, Key::Char, U'.');
    check(r.handled && r.deleteBefore == 1 && r.commit == ". ", "the full stop and the space change places");
    r = press(s, f, Key::Char, U'.');
    check(r.handled && r.deleteBefore == 1 && r.commit == ". ", "a second mark goes before the space too");
    r = press(s, f, Key::Space);
    check(r.handled && r.deleteBefore == 1 && r.commit == " ", "a space typed out of habit is not a second one");
    check(!press(s, f, Key::Space).handled, "one more space is wanted");
    check(!press(s, f, Key::Char, U'.').handled, "only right after the word's own space");
    type(s, f, U"haus ");
    check(!press(s, f, Key::Space).handled, "a space without a mark is wanted");
    type(s, f, U"haus ,");
    same(type(s, f, U"ich "), "ich ", "the next word follows the mark and its space");
    type(s, f, U"haus ,");
    s.reset();
    check(!press(s, f, Key::Space).handled, "a reset ends it for the space too");
    type(s, f, U"haus ,");
    press(s, f, Key::Backspace);
    check(!press(s, f, Key::Space).handled, "and so does a backspace");
    type(s, f, U"haus");
    s.chooseAny(0);
    r = press(s, f, Key::Char, U',');
    check(r.handled && r.deleteBefore == 1 && r.commit == ", ", "also after a touch");
    for (char32_t c : std::u32string(U"?!:;)")) {
      type(s, f, U"haus ");
      r = press(s, f, Key::Char, c);
      check(r.handled && r.deleteBefore == 1 && r.commit == std::string(1, static_cast<char>(c)) + " ",
            "mark " + std::to_string(static_cast<unsigned>(c)));
    }
    type(s, f, U"haus ");
    check(!press(s, f, Key::Char, U'-').handled, "other characters keep the space");
    type(s, f, U"haus ");
    press(s, f, Key::Backspace);
    check(!press(s, f, Key::Char, U'.').handled, "a backspace ends it");
    type(s, f, U"haus ");
    s.reset();
    check(!press(s, f, Key::Char, U'.').handled, "a reset ends it");
    type(s, f, U"haus ");
    same(type(s, f, U"ich "), "ich ", "the next word as usual");
    r = press(s, f, Key::Char, U'.');
    check(r.handled && r.deleteBefore == 1, "after the next word");
    type(s, f, U"nihao ");
    r = press(s, f, Key::Char, U'.');
    check(r.deleteBefore == 0 && r.commit == "\xE3\x80\x82", "Chinese words have no space to replace");
  }
  {
    Session s(f);
    s.setEnglishPunct(true);
    type(s, f, U"nihao ");
    check(!press(s, f, Key::Char, U',').handled, "English punctuation: typed as it is after Chinese");
    same(type(s, f, U"nihao,"), "你好,", "and when it ends a composition");
    same(type(s, f, U"nihao3)"), "你好)", "also after a partial choice");
    s.setEnglishPunct(false);
    type(s, f, U"nihao ");
    same(type(s, f, U","), "，", "off again");
  }
}

void touch() {
  Fake f;
  f.answers["nihao"] = {zh("你好", 5), zh("你", 2), zh("泥", 2), zh("尼", 2), zh("拟", 2), zh("逆", 2), zh("腻", 2)};
  f.answers["hao"] = {zh("好", 3), zh("号", 3)};
  Session s(f);
  check(!s.chooseAny(0).handled && !s.finish().handled && s.candidates().empty(), "nothing to take");
  type(s, f, U"nihao");
  check(s.candidates().size() == 8, "all candidates and the input itself");
  check(!s.chooseAny(8).handled && s.input() == "nihao", "index past the end");
  KeyResult r = s.chooseAny(6);
  check(r.handled && s.composing(), "candidate of the second page");
  same(r.commit, "腻", "candidate of the second page");
  same(s.input(), "hao", "rest stays");
  r = s.finish();
  same(r.commit, "好", "finish takes the best");
  check(r.handled && !s.composing() && s.candidates().empty(), "finished");
  type(s, f, U"nihao");
  press(s, f, Key::Right);
  same(s.finish().commit, "你好", "finish begins with the selected one");
}

void previousWord() {
  struct Ctx : CandidateSource {
    std::map<std::string, std::vector<Candidate>> answers;
    Context seen;
    int contextCalls = 0;
    std::vector<Candidate> query(std::string_view, std::size_t, Lang) override { return {}; }
    std::vector<Candidate> query(std::string_view input, std::size_t, const Context& c) override {
      ++contextCalls;
      seen = c;
      auto it = answers.find(std::string(input));
      return it == answers.end() ? std::vector<Candidate>{} : it->second;
    }
  };
  Ctx f;
  f.answers["wenti"] = {zh("问题", 5)};
  f.answers["geichu"] = {zh("给出", 6), zh("给处", 6)};
  f.answers["g"] = {zh("个", 1)};
  f.answers["nihao"] = {zh("你", 2)};
  f.answers["hao"] = {zh("好", 3)};
  f.answers["haus"] = {de("Haus", 4)};
  f.answers["jintiantianqi"] = {zh("今天天气", 13)};
  Session s(f);
  auto key = [&](Key k, char32_t ch = 0) {
    bool would = s.wouldHandle(k, ch);
    KeyResult r = s.onKey(k, ch);
    check(would == r.handled, "previous word: wouldHandle agrees");
    return r;
  };
  auto type = [&](const std::u32string& text) {
    for (char32_t c : text) key(c == U' ' ? Key::Space : Key::Char, c == U' ' ? 0 : c);
  };
  auto previousForG = [&]() {
    type(U"g");
    std::string p = f.seen.previous;
    key(Key::Escape);
    return p;
  };

  type(U"g");
  check(f.contextCalls > 0, "the session asks with the context");
  same(f.seen.previous, "", "nothing before the first word");
  key(Key::Escape);

  type(U"wenti ");
  type(U"g");
  same(f.seen.previous, "问题", "the word just taken is passed on");
  check(f.seen.last == Lang::Chinese, "the language is passed on too");
  key(Key::Escape);
  same(previousForG(), "问题", "escape takes nothing, the word stays");

  type(U"geichu");
  key(Key::Char, U'2');
  same(previousForG(), "给处", "a word taken with a digit");

  type(U"nihao ");
  same(f.seen.previous, "你", "the rest of the input is asked after the part taken");
  key(Key::Escape);

  type(U"jintiantianqi ");
  same(previousForG(), "今天天气", "a sentence is passed as a whole");

  type(U"wenti ");
  key(Key::Char, U',');
  same(previousForG(), "", "punctuation ends it");

  type(U"wenti ");
  type(U"haus ");
  same(previousForG(), "", "a German word ends it");
  check(f.seen.last == Lang::German, "German was last");

  type(U"wenti ");
  key(Key::Space);
  same(previousForG(), "", "a space typed after it ends it");

  type(U"wenti ");
  key(Key::Enter);
  same(previousForG(), "", "enter ends it");

  type(U"wenti ");
  key(Key::Backspace);
  same(previousForG(), "", "backspace ends it");

  type(U"wenti ");
  s.reset();
  same(previousForG(), "", "reset ends it");
}

}  // namespace

namespace {
void english() {
  Fake f;
  fill(f);
  f.answers["house"] = {en("house", 5)};
  f.answers["House"] = {en("house", 5)};
  f.answers["don't"] = {en("don't", 5)};
  f.answers["xyz"] = {};
  Session s(f);
  s.setSmartSpace(true);
  same(type(s, f, U"house "), "house ", "an English word gets its space");
  KeyResult r = press(s, f, Key::Char, U',');
  check(r.handled && r.deleteBefore == 1 && r.commit == ", ", "comma and space change places after English");
  type(s, f, U"haus");
  check(f.last == Lang::English, "the next query knows the last word was English");
  press(s, f, Key::Escape);
  same(type(s, f, U"House "), "House ", "capital kept");
  same(type(s, f, U"don't "), "don't ", "apostrophe inside a word");
  type(s, f, U"xyz ");
  type(s, f, U"haus");
  check(f.last == Lang::English, "raw text keeps English as the last language");
  press(s, f, Key::Escape);
  type(s, f, U"house");
  r = press(s, f, Key::Space);
  check(r.learned.size() == 1 && r.learned[0] == WordKey{Lang::German, r.learned[0].code, "house"},
        "learned as a word in Latin letters");
  type(s, f, U"nihao ");
  type(s, f, U"xyz ");
  type(s, f, U"haus");
  check(f.last == Lang::German, "raw text after Chinese counts as German");
}
}  // namespace

int main() {
  english();
  touch();
  textBefore();
  autoSpaceAndPunct();
  typing();
  contextPassing();
  editing();
  paging();
  punctuation();
  badSource();
  realEngine();
  previousWord();
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
