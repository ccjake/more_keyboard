#include "make_model.h"
#include "mk/engine.h"
#include "mk/user_words.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using mk::Candidate;
using mk::Engine;
using mk::Lang;

namespace {

int checks = 0;
int failures = 0;

std::string show(const std::vector<Candidate>& list) {
  std::string out;
  for (const auto& c : list) {
    out += " [" + c.text + " " + std::to_string(static_cast<int>(c.lang)) + " " +
           std::to_string(c.consumed) + "]";
  }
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

bool has(const std::vector<Candidate>& list, const std::string& text) {
  return rank(list, text) >= 0;
}

void first(const Engine& e, const std::string& input, const std::string& want) {
  auto r = e.query(input);
  check(!r.empty() && r[0].text == want, input + " -> first " + want, r);
}

void contains(const Engine& e, const std::string& input, const std::string& want) {
  auto r = e.query(input);
  check(has(r, want), input + " -> contains " + want, r);
}

void lacks(const Engine& e, const std::string& input, const std::string& text) {
  auto r = e.query(input, 50);
  check(!has(r, text), input + " -> lacks " + text, r);
}

void german(const Engine& e) {
  first(e, "danke", "danke");
  first(e, "gut", "gut");
  first(e, "haus", "Haus");
  first(e, "HAUS", "Haus");
  first(e, "hund", "Hund");
  first(e, "strasse", "Straße");
  first(e, "straße", "Straße");
  contains(e, "stras", "Straße");
  contains(e, "strass", "Straße");
  first(e, "schoen", "schön");
  first(e, "schön", "schön");
  first(e, "SCHÖN", "schön");
  contains(e, "schon", "schön");
  contains(e, "schon", "schon");
  lacks(e, "schön", "schon");
  first(e, "ueber", "über");
  first(e, "uber", "über");
  contains(e, "maedch", "Mädchen");
  contains(e, "madch", "Mädchen");
  contains(e, "mädch", "Mädchen");
  auto r = e.query("termin");
  check(rank(r, "Termin") == 0 && rank(r, "Termine") > 0, "termin: exact before completion", r);
  for (const auto& c : r) {
    if (c.lang == Lang::German) check(c.consumed == 6, "german consumes everything", r);
  }
}

void chinese(const Engine& e) {
  first(e, "nihao", "你好");
  first(e, "NiHao", "你好");
  contains(e, "nih", "你好");
  first(e, "women", "我们");
  first(e, "womenmingtianqu", "我们明天去");
  first(e, "wo'men", "我们");
  contains(e, "xian", "先");
  contains(e, "xian", "西安");
  contains(e, "xi'an", "西安");
  lacks(e, "xi'an", "先");
  contains(e, "nv", "女");
  contains(e, "nü", "女");
  lacks(e, "nu", "女");
  contains(e, "lvxing", "旅行");
  contains(e, "lüxing", "旅行");

  auto r = e.query("nihaogut");
  int i = rank(r, "你好");
  check(i >= 0 && r[i].consumed == 5, "nihaogut: 你好 consumes 5", r);
  r = e.query("wo'haus");
  i = rank(r, "我");
  check(i >= 0 && r[i].consumed == 3, "wo'haus: separator is consumed", r);
  r = e.query("womenmingtianqu");
  check(!r.empty() && r[0].consumed == 15 && r[0].lang == Lang::Chinese, "sentence consumes all", r);
  i = rank(r, "我们");
  check(i > 0 && r[i].consumed == 5, "sentence also offers its first word", r);
}

void shuangpin(Engine& e) {
  e.setPinyinScheme(mk::PinyinScheme::Xiaohe);
  check(e.pinyinScheme() == mk::PinyinScheme::Xiaohe, "Xiaohe is on");
  first(e, "nihc", "你好");
  first(e, "NiHc", "你好");
  first(e, "womf", "我们");
  first(e, "womfmktmqu", "我们明天去");
  first(e, "wo'mf", "我们");
  contains(e, "nih", "你好");
  contains(e, "nv", "女");
  contains(e, "nü", "女");
  contains(e, "lvxk", "旅行");
  contains(e, "xm", "先");
  contains(e, "xian", "西安");
  lacks(e, "xian", "先");
  lacks(e, "nihao", "你好");  // one scheme at a time
  lacks(e, "nh", "你好");     // no initials
  lacks(e, "inhc", "你好");   // no swapped letters
  first(e, "schoen", "schön");
  first(e, "danke", "danke");
  auto r = e.query("nihcgut");
  const int i = rank(r, "你好");
  check(i >= 0 && r[i].consumed == 4 && r[i].code == "ni hao", "nihcgut: 你好 consumes 4 and is stored in full pinyin", r);

  mk::UserWords words("0123456789abcdef0123456789abcdef");
  words.learn(mk::WordKey{Lang::Chinese, "tang ping", "躺平"}, 1);
  e.setUserWords(words);
  first(e, "thpk", "躺平");
  e.setPinyinScheme(mk::PinyinScheme::Full);
  first(e, "tangping", "躺平");
  lacks(e, "thpk", "躺平");
  e.setUserWords(mk::UserWords("0123456789abcdef0123456789abcdef"));
}

void ranking(Engine& e) {
  auto r = e.query("danke");
  check(rank(r, "但可") > 0, "danke: 但可 offered after danke", r);

  struct Pair {
    const char* input;
    const char* zh;
    const char* de;
  };
  for (const Pair& p : {Pair{"die", "跌", "die"}, Pair{"man", "满", "man"}, Pair{"wo", "我", "wo"}}) {
    for (Lang lang : {Lang::None, Lang::German, Lang::Chinese}) {
      e.setLastLang(lang);
      r = e.query(p.input);
      int zh = rank(r, p.zh);
      int de = rank(r, p.de);
      std::string name = std::string(p.input) + " lang " + std::to_string(static_cast<int>(lang));
      check(zh >= 0 && zh < 3 && de >= 0 && de < 3, name + ": both in top 3", r);
      if (lang == Lang::German) check(de == 0, name + ": german first", r);
      // The boost is bounded: 跌 is too rare to pass "die".
      if (lang == Lang::Chinese && std::string(p.input) != "die") check(zh == 0, name + ": chinese first", r);
    }
  }

  e.setLastLang(Lang::Chinese);
  first(e, "danke", "danke");
  first(e, "haus", "Haus");
  e.setLastLang(Lang::German);
  first(e, "nihao", "你好");
  first(e, "women", "我们");
  e.setLastLang(Lang::None);
  first(e, "wo", "我");
  first(e, "die", "die");
}

void rawAndLimits(const Engine& e) {
  auto r = e.query("qqqq");
  check(r.size() == 1 && r[0].lang == Lang::Raw && r[0].text == "qqqq" && r[0].consumed == 4,
        "unknown input is raw only", r);
  check(e.query("").empty(), "empty input");
  check(e.query("haus", 0).empty(), "limit 0");
  check(has(e.query("s", static_cast<std::size_t>(-1)), "Straße"), "largest limit");
  check(rank(e.query("womenmingtianqu", static_cast<std::size_t>(-1)), "我们明天去") == 0,
        "largest limit with a sentence");

  for (const char* input : {"w", "d", "s", "nihao", "womenmingtianqu", "HAUS", "xian", "die", "schon"}) {
    for (std::size_t limit : {1u, 2u, 3u, 9u, 50u}) {
      r = e.query(input, limit);
      std::string name = std::string(input) + " limit " + std::to_string(limit);
      check(!r.empty() && r.size() <= limit, name + ": size", r);
      check(has(r, input), name + ": raw text present", r);
      std::set<std::string> texts;
      for (std::size_t i = 0; i < r.size(); ++i) {
        texts.insert(r[i].text);
        check(r[i].consumed > 0 && r[i].consumed <= std::string(input).size(), name + ": consumed", r);
        if (i > 0) check(r[i - 1].score >= r[i].score, name + ": scores descend", r);
        if (r[i].lang == Lang::Raw) check(i + 1 == r.size(), name + ": raw is last", r);
      }
      check(texts.size() == r.size(), name + ": no duplicates", r);
    }
  }
}

void loading() {
  for (const char* bad : {"nur ein feld", "wort\t0", "wort\t-3", "wort\tabc", "wort\t12x", "\t5",
                          "wort\t99999999999999999999999999"}) {
    Engine e;
    std::istringstream good("alt\t10\n");
    check(e.loadGerman(good), "good line loads");
    std::istringstream in(std::string("# comment\nneu\t5\n") + bad + "\n");
    std::string error;
    check(!e.loadGerman(in, &error), std::string("rejects: ") + bad);
    check(error.find('3') != std::string::npos, "error names line 3: " + error);
    check(has(e.query("alt"), "alt"), "old entries kept");
    auto r = e.query("neu");
    check(r.size() == 1 && r[0].lang == Lang::Raw, "nothing from the failed load", r);
    std::istringstream again(bad);
    check(!e.loadGerman(again, nullptr), "null error pointer is fine");
  }

  Engine zh;
  std::istringstream badPinyin("好\thao\t5\n坏\t\t5\n");
  std::string error;
  check(!zh.loadPinyin(badPinyin, &error) && error.find('2') != std::string::npos,
        "empty pinyin rejected: " + error);

  Engine e;
  std::istringstream crlf("# c\r\n\r\nalpha\t10\r\nalphb\t15\r\n");
  check(e.loadGerman(crlf), "CRLF accepted");
  auto r = e.query("alph");
  check(rank(r, "alphb") == 0 && rank(r, "alpha") == 1, "order by count", r);
  std::istringstream more("alpha\t10\n");
  check(e.loadGerman(more), "second load");
  r = e.query("alph");
  check(rank(r, "alpha") == 0, "counts of repeated entries add up", r);
}

void robustness(const Engine& e) {
  for (const std::string& s :
       {std::string("\xff\xfe"), std::string("\xc3"), std::string("a\xc3"), std::string("\0a", 2),
        std::string("'"), std::string("''''"), std::string("ni''hao"), std::string("'nihao'"),
        std::string("\xe4\xbd\xa0"), std::string("12 3"), std::string(1000, 'a'),
        std::string(1000, '\'')}) {
    auto r = e.query(s);
    check(r.size() <= 9 && has(r, s), "odd input keeps the raw text");
  }
  std::string longInput;
  while (longInput.size() < 1000) longInput += "xian";
  auto r = e.query(longInput);
  check(!r.empty() && r[0].consumed == longInput.size(), "1000 byte sentence");
}

// Many homophones, as in a real dictionary: sentences must not crowd out words.
void homophones() {
  std::string data;
  for (const char* syllable : {"shang", "hai", "ren"}) {
    for (int i = 0; i < 20; ++i) {
      data += std::string(syllable) + std::to_string(i) + "\t" + syllable + "\t" +
              std::to_string(1000 - i) + "\n";
    }
  }
  data += "上海\tshang hai\t5000\n";
  Engine e;
  std::istringstream in(data);
  check(e.loadPinyin(in), "homophones load");
  for (const std::string& q : {std::string("shanghairen"), std::string("shang'hai'ren"),
                               std::string("shanghairen'"), std::string("shanghaire")}) {
    for (std::size_t limit : {9u, 50u}) {
      auto r = e.query(q, limit);
      int sentences = 0;
      for (const auto& c : r) sentences += c.lang == Lang::Chinese && c.consumed == q.size();
      check(sentences == 3, q + ": three sentences", r);
      check(!r.empty() && r[0].text == "上海ren0", q + ": best sentence first", r);
      check(has(r, "上海"), q + ": first word offered", r);
      check(has(r, "shang0"), q + ": first character offered", r);
    }
  }
  // Repeated separators still split syllables, but no word spans them.
  first(e, "shang''hai''ren''", "shang0hai0ren0");

  auto r = e.query("shanghai", 50);
  int whole = 0;
  for (const auto& c : r) whole += c.lang == Lang::Chinese && c.consumed == 8;
  check(rank(r, "上海") == 0 && whole == 4, "shanghai: exact word plus three sentences", r);

  // More whole-input words than the beam is wide must not hide the sentences.
  Engine many;
  std::string words = "上\tshang\t10\n海\thai\t10\n";
  for (int i = 0; i < 8; ++i) words += "w" + std::to_string(i) + "\tshang hai\t5000\n";
  std::istringstream in2(words);
  check(many.loadPinyin(in2), "whole words load");
  check(has(many.query("shanghai", 50), "上海"), "sentence next to many whole words",
        many.query("shanghai", 50));
}

void threads(const Engine& e) {
  const std::vector<std::string> inputs{"nihao", "danke", "womenmingtianqu", "s", "xian"};
  std::vector<std::string> want;
  for (const auto& i : inputs) want.push_back(show(e.query(i)));
  std::vector<int> bad(4, 0);
  std::vector<std::thread> pool;
  for (std::size_t t = 0; t < bad.size(); ++t) {
    pool.emplace_back([&, t] {
      for (int n = 0; n < 500; ++n) {
        std::size_t k = (n + t) % inputs.size();
        if (show(e.query(inputs[k])) != want[k]) ++bad[t];
      }
    });
  }
  for (auto& t : pool) t.join();
  check(std::count(bad.begin(), bad.end(), 0) == 4, "parallel queries give the same result");
}

void languageModel() {
  const std::string words =
      "给出\tgei chu\t1000\n给处\tgei chu\t900\n给\tgei\t500\n出\tchu\t400\n处\tchu\t300\n"
      "问题\twen ti\t5000\n衣服\tyi fu\t5000\n今天\tjin tian\t2000\n天其\ttian qi\t1100\n"
      "天气\ttian qi\t1000\n";
  Engine e;
  std::istringstream in(words);
  check(e.loadPinyin(in), "model: words load");
  const mk::Context none{Lang::None, ""};
  const mk::Context afterClothes{Lang::Chinese, "衣服"};
  const mk::Context afterQuestion{Lang::Chinese, "问题"};
  const mk::Context afterToday{Lang::Chinese, "今天"};
  const mk::Context unknown{Lang::Chinese, "火星"};

  // Without a model the previous word changes nothing.
  const std::string plain = show(e.query("geichu"));
  check(show(e.query("geichu", 9, afterClothes)) == plain, "no model: same result", e.query("geichu", 9, afterClothes));
  check(show(e.query("geichu", 9, none)) == plain, "no model: empty context is the old query");
  check(rank(e.query("tianqi"), "天其") == 0, "no model: unigram order", e.query("tianqi"));
  check(rank(e.query("jintiantianqi"), "今天天其") == 0, "no model: sentence by unigrams", e.query("jintiantianqi"));

  // 火星 is not a word of the dictionary. Damaged files change nothing.
  const std::string file = makeModel({{{"衣服", "给处"}, 0.1},
                                      {{"问题", "给出"}, 0.1},
                                      {{"今天", "天气"}, 0.05},
                                      {{"问题", "火星"}, 0.01},
                                      {{"给", "出"}, 0.001},
                                      {{"衣服", "给"}, 0.001}});
  std::string error;
  for (std::size_t size = 0; size < file.size(); ++size) {
    std::istringstream cut(file.substr(0, size));
    if (e.loadLanguageModel(cut, &error) || error.empty()) check(false, "model cut at " + std::to_string(size));
    error.clear();
  }
  for (std::size_t at = 0; at < 28; ++at) {  // sizes that are far too large must not take all the memory
    std::string bad = file;
    bad[at] = static_cast<char>(0x7f);
    std::istringstream badIn(bad);
    if (at != 24) check(!e.loadLanguageModel(badIn, &error), "model with a damaged head at " + std::to_string(at));
  }
  check(show(e.query("geichu", 9, afterClothes)) == plain, "failed load leaves the engine as it was");

  std::istringstream good(file);
  check(e.loadLanguageModel(good, &error), "model loads: " + error);

  check(rank(e.query("geichu", 9, afterClothes), "给处") == 0, "after 衣服: 给处 first", e.query("geichu", 9, afterClothes));
  check(rank(e.query("geichu", 9, afterQuestion), "给出") == 0, "after 问题: 给出 first", e.query("geichu", 9, afterQuestion));
  check(show(e.query("geichu", 9, none)) == plain, "no previous word: as before", e.query("geichu", 9, none));
  check(show(e.query("geichu", 9, unknown)) == plain, "unknown previous word: as before", e.query("geichu", 9, unknown));
  check(show(e.query("geichu")) == plain, "old query: as before", e.query("geichu"));
  check(rank(e.query("gei", 9, afterClothes), "给") == 0, "tiers stay: the whole match 给 first", e.query("gei", 9, afterClothes));
  check(rank(e.query("tianqi", 9, afterToday), "天气") == 0, "after 今天: 天气 first", e.query("tianqi", 9, afterToday));
  check(rank(e.query("tianqi", 9, none), "天其") == 0, "without context: 天其 first", e.query("tianqi", 9, none));
  check(rank(e.query("jintiantianqi", 9, none), "今天天气") == 0, "sentence uses the pair inside it",
        e.query("jintiantianqi", 9, none));
  check(rank(e.query("danke", 9, afterToday), "danke") == rank(e.query("danke"), "danke"), "German unchanged");

  // Two words before: the triple wins over the pair.
  Engine t;
  std::istringstream few("甲\tjia\t100\n乙\tyi\t100\n一\tyi\t90\n丙\tbing\t100\n病\tbing\t90\n");
  std::istringstream model(makeModel({{{"甲", "乙"}, 0.4}, {{"乙", "丙"}, 0.4}, {{"乙", "病"}, 0.1}, {{"甲", "乙", "病"}, 0.9}}));
  check(t.loadPinyin(few) && t.loadLanguageModel(model, &error), "small model loads: " + error);
  check(rank(t.query("yibing"), "乙丙") == 0, "the pair decides", t.query("yibing"));
  check(rank(t.query("jiayibing"), "甲乙病") == 0, "the triple decides", t.query("jiayibing"));
  std::istringstream again(words);
  check(t.loadPinyin(again) && !t.query("geichu").empty(), "a new dictionary drops the model");
}

mk::Context before(const std::string& text, Lang last = Lang::None) {
  mk::Context c;
  c.last = last;
  c.before = text;
  return c;
}

void textBefore() {
  Engine e;
  std::istringstream zh("慢\tman\t100\n看\tkan\t100\n我\two\t100\n中\tzhong\t700\n");
  std::istringstream de("man\t100\nkann\t100\nHaus\t100\nist\t100\ndas\t100\nhat\t100\nschön\t400\n");
  std::istringstream en("man\t100\nthe\t100\nhouse\t100\nis\t100\nhat\t10\nkangaroo\t690\n");
  check(e.loadPinyin(zh) && e.loadGerman(de) && e.loadEnglish(en), "text before: words load");
  auto top = [&](const char* input, const mk::Context& c) {
    auto r = e.query(input, 9, c);
    return r.empty() ? Candidate{} : r[0];
  };
  for (bool english : {false, true}) {
    e.setLanguages({true, true, english});
    const std::string on = english ? ", English on" : "";
    for (const char* text : {"我去中国", "我去中国。", "我去中国 ", "Haus。我们都去看中国的人很多", "我们今天都去看 Haus "}) {
      check(top("man", before(text)).text == "慢", std::string("Chinese before: ") + text + on);
    }
    for (const char* text : {"das Haus ist ", "DAS HAUS IST", "Das ist schön. ", "我去中国。\nDas Haus ist schön, das ist "}) {
      check(top("man", before(text)).lang == Lang::German, std::string("German before: ") + text + on);
      check(top("kan", before(text)).text == "kann", std::string("unfinished German word first: ") + text + on);
    }
    // The text wins over the word committed last, which may be from somewhere else.
    check(top("man", before("das Haus ist ", Lang::Chinese)).lang == Lang::German, "German text, last Chinese" + on);
    check(top("man", before("我去中国", Lang::German)).text == "慢", "Chinese text, last German" + on);
    // The other language stays close.
    check(rank(e.query("man", 9, before("das Haus ist ")), "慢") < 3 && rank(e.query("kan", 9, before("das Haus ist ")), "看") < 3 &&
              rank(e.query("man", 9, before("我去中国")), "man") < 3, "other languages stay in the first three" + on);
    // Nothing to learn from: as without the text.
    for (const char* text : {"", " ", "123, 45.", "\xF0\x9F\x98\x80", "\xff\xfe\xc3", "ひらがな"}) {
      for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
        for (const char* input : {"man", "kan", "wo"}) {
          check(show(e.query(input, 9, before(text, last))) == show(e.query(input, 9, before("", last))),
                std::string("no words before: ") + input + on);
        }
      }
    }
  }
  e.setLanguages({true, true, false});
  mk::UserWords words("0123456789abcdef0123456789abcdef");
  for (int i = 0; i < 3; ++i) {
    words.learn({Lang::German, "man", "man"}, 1000 + i);
    words.learn({Lang::Chinese, "kan", "看"}, 1000 + i);
  }
  e.setUserWords(words);
  check(top("man", before("我去中国")).text == "慢", "a learned German word does not lead in Chinese text");
  check(top("man", before("das Haus ist ")).text == "man", "but in German text");
  check(top("kan", before("das Haus ist ")).text == "kann", "a learned Chinese word does not lead in German text");
  check(top("kan", before("我去中国")).text == "看", "but in Chinese text");
  check(top("wo", before("das Haus ist ")).text == "我", "a word of one language only stays first");
  e.setUserWords(mk::UserWords("0123456789abcdef0123456789abcdef"));
  e.setLanguages({true, true, true});
  check(top("man", before("the house is ")).lang == Lang::English, "English before");
  check(top("man", before("the hat ")).lang == Lang::English, "one word tells the languages apart");
  check(top("kan", before("the house is ")).text == "kangaroo", "unfinished English word first");
  check(top("man", before("man ", Lang::English)).lang == Lang::English && top("man", before("man ", Lang::German)).lang == Lang::German,
        "a word of both languages: the last language decides");
  check(top("ka", before("das Haus ist ")).text != "kann", "two letters are too few for an unfinished word");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cout << "usage: mk_tests <sample data folder>\n";
    return 2;
  }
  const std::string dir = argv[1];
  Engine e;
  std::ifstream zh(dir + "/pinyin.tsv", std::ios::binary);
  std::ifstream de(dir + "/german.tsv", std::ios::binary);
  std::string error;
  if (!zh || !de || !e.loadPinyin(zh, &error) || !e.loadGerman(de, &error)) {
    std::cout << "cannot load sample data: " << error << "\n";
    return 2;
  }
  german(e);
  chinese(e);
  shuangpin(e);
  chinese(e);
  ranking(e);
  for (Lang lang : {Lang::Chinese, Lang::German, Lang::None}) {
    e.setLastLang(lang);
    rawAndLimits(e);
  }
  loading();
  robustness(e);
  homophones();
  languageModel();
  textBefore();
  threads(e);
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
