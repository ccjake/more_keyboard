// Checks the mixed ranking with the real dictionaries in data/dict.
#include "mk/engine.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using mk::Candidate;
using mk::Engine;
using mk::Lang;

namespace {

int checks = 0;
int failures = 0;

int rank(const std::vector<Candidate>& list, const std::string& text) {
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i].text == text) return static_cast<int>(i);
  }
  return -1;
}

// The wanted text must be among the first `places` candidates.
void within(const Engine& e, const std::string& input, const std::string& want, int places) {
  auto r = e.query(input);
  int at = rank(r, want);
  ++checks;
  if (at >= 0 && at < places) return;
  ++failures;
  std::cout << "FAIL " << input << " -> " << want << " within " << places << ", got";
  for (const auto& c : r) std::cout << " [" << c.text << "]";
  std::cout << "\n";
}

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << "\n";
}

using Pairs = std::vector<std::pair<const char*, const char*>>;

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cout << "usage: mk_dict_test <dictionary folder>\n";
    return 2;
  }
  const std::string dir = argv[1];
  Engine e;
  std::ifstream zh(dir + "/pinyin.tsv", std::ios::binary);
  std::ifstream de(dir + "/german.tsv", std::ios::binary);
  std::string error;
  std::ifstream en(dir + "/english.tsv", std::ios::binary);
  std::ifstream lm(dir + "/chinese.lm", std::ios::binary);
  if (!zh || !de || !en || !e.loadPinyin(zh, &error) || !e.loadGerman(de, &error) || !e.loadEnglish(en, &error) ||
      !e.loadLanguageModel(lm, &error)) {
    std::cout << "cannot load dictionaries: " << error << "\n";
    return 2;
  }

  const Pairs chinese{{"nihao", "你好"},       {"women", "我们"},     {"mingtian", "明天"},
                      {"zhongguo", "中国"},    {"xiexie", "谢谢"},    {"shurufa", "输入法"},
                      {"weixin", "微信"},      {"shouji", "手机"},    {"deguo", "德国"},
                      {"pengyouquan", "朋友圈"}, {"lvxing", "旅行"},  {"jintian", "今天"},
                      {"shenme", "什么"},      {"keyi", "可以"},      {"meiyou", "没有"},
                      {"xianzai", "现在"},     {"zhidao", "知道"},    {"gongzuo", "工作"},
                      {"womenmingtianqu", "我们明天去"}};
  for (const auto& p : Pairs{{"wzmzd", "我怎么知道"}, {"wbzd", "我不知道"}, {"zhezmkn", "这怎么可能"}, {"nihm", "你好吗"}}) {
    within(e, p.first, p.second, 1);
  }
  const Pairs german{{"danke", "danke"},     {"haus", "Haus"},         {"strasse", "Straße"},
                     {"schoen", "schön"},    {"termin", "Termin"},     {"rechnung", "Rechnung"},
                     {"berlin", "Berlin"},   {"muenchen", "München"},  {"deutschland", "Deutschland"},
                     {"gut", "gut"},         {"nicht", "nicht"},       {"ich", "ich"},
                     {"und", "und"},         {"arbeit", "Arbeit"},     {"angst", "Angst"},
                     {"zeit", "Zeit"},       {"nein", "nein"},         {"haben", "haben"},
                     {"machen", "machen"},   {"sagen", "sagen"},       {"gehen", "gehen"},
                     {"heute", "heute"},     {"fuer", "für"},          {"ueber", "über"},
                     {"wohnung", "Wohnung"}, {"bahnhof", "Bahnhof"},   {"krankenkasse", "Krankenkasse"},
                     {"mietvertrag", "Mietvertrag"}, {"einkaufen", "einkaufen"},
                     {"entschuldigung", "Entschuldigung"}};
  for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
    e.setLastLang(last);
    for (const auto& p : chinese) within(e, p.first, p.second, 1);
    for (const auto& p : german) within(e, p.first, p.second, 1);
    // Good in both languages: either may lead, both must be close.
    for (const auto& p : Pairs{{"die", "die"}, {"wo", "wo"}, {"wo", "我"}, {"man", "man"},
                               {"man", "满"}, {"da", "da"}, {"da", "大"}, {"bei", "bei"},
                               {"bei", "被"}, {"du", "du"}, {"du", "度"}}) {
      within(e, p.first, p.second, 3);
    }
  }
  e.setLastLang(Lang::None);

  // Unfinished words.
  within(e, "entschuld", "Entschuldigung", 3);
  within(e, "deutschl", "Deutschland", 3);
  within(e, "krankenk", "Krankenkasse", 3);
  within(e, "geh", "geht", 3);
  within(e, "nih", "你好", 3);
  within(e, "zhonggu", "中国", 3);
  within(e, "zenm", "怎么", 1);

  // Initials only, also mixed with full syllables.
  for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
    e.setLastLang(last);
    for (const auto& p : Pairs{{"zm", "怎么"}, {"nh", "你好"}, {"zmy", "怎么样"}, {"zme", "怎么"},
                               {"zenmy", "怎么样"}, {"wm", "我们"}, {"xx", "谢谢"}, {"jt", "今天"},
                               {"mt", "明天"}, {"sm", "什么"}, {"shm", "什么"}, {"bj", "北京"}}) {
      within(e, p.first, p.second, 3);
    }
  }
  e.setLastLang(Lang::None);
  for (const auto& p : Pairs{{"zm", "怎么"}, {"nh", "你好"}, {"zmy", "怎么样"}, {"wm", "我们"}}) within(e, p.first, p.second, 1);
  within(e, "wmzzl", "我们在这里", 5);
  within(e, "wmmtq", "我们明天去", 5);

  // Two neighbouring letters swapped inside a syllable.
  for (const auto& p : Pairs{{"nihoa", "你好"}, {"zneme", "怎么"}, {"zenem", "怎么"}, {"shneme", "什么"},
                             {"xeixie", "谢谢"}, {"mingtain", "明天"}, {"wmoen", "我们"}, {"jintain", "今天"}}) {
    within(e, p.first, p.second, 2);
  }
  // A correct syllable keeps its words in front.
  within(e, "xian", "先", 3);
  within(e, "hao", "好", 1);
  within(e, "nian", "年", 3);

  // English is off at first: no word that only the English dictionary has.
  for (const Candidate& c : e.query("mee", 45)) check(c.lang != Lang::English, "no English candidate while it is off");
  e.setLanguages({true, true, true});
  const Pairs english{{"the", "the"},         {"weekend", "weekend"},   {"meeting", "meeting"}, {"computer", "computer"},
                      {"because", "because"}, {"would", "would"},       {"thanks", "thanks"},   {"dont", "don't"},
                      {"don't", "don't"},     {"doesn't", "doesn't"},   {"youre", "you're"},    {"were", "were"},
                      {"well", "well"},       {"monday", "Monday"},     {"english", "English"}, {"email", "email"},
                      {"colour", "colour"},   {"color", "color"}};
  for (const auto& p : english) {
    e.setLastLang(Lang::English);
    within(e, p.first, p.second, 1);
    for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
      e.setLastLang(last);
      within(e, p.first, p.second, 3);
    }
  }
  // All three on: each language keeps its place after its own words.
  e.setLastLang(Lang::Chinese);
  for (const auto& p : chinese) within(e, p.first, p.second, 1);
  for (const auto& p : Pairs{{"he", "和"}, {"wo", "我"}, {"shi", "是"}, {"hen", "很"}, {"long", "龙"}, {"gong", "公"}}) {
    within(e, p.first, p.second, 2);
  }
  e.setLastLang(Lang::German);
  for (const auto& p : german) within(e, p.first, p.second, 1);
  for (const auto& p : Pairs{{"die", "die"}, {"was", "was"}, {"hat", "hat"}, {"also", "also"}, {"hand", "Hand"},
                             {"gift", "Gift"}, {"in", "in"}, {"war", "war"}}) {
    within(e, p.first, p.second, 1);
    check(e.query(p.first).front().lang == Lang::German, std::string(p.first) + " stays German after German");
  }
  e.setLastLang(Lang::English);
  for (const auto& p : Pairs{{"was", "was"}, {"hat", "hat"}, {"also", "also"}, {"hand", "hand"}, {"gift", "gift"},
                             {"in", "in"}, {"he", "he"}, {"me", "me"}, {"i", "I"}, {"im", "I'm"}}) {
    within(e, p.first, p.second, 1);
    check(e.query(p.first).front().lang == Lang::English, std::string(p.first) + " stays English after English");
  }
  // The language of the text before the input goes first, whoever wrote it.
  auto firstAfter = [&](const char* text, const char* input, const char* want) {
    mk::Context c;
    c.before = text;
    const auto r = e.query(input, 9, c);
    check(!r.empty() && r[0].text == want, std::string(text) + "+ " + input + " -> " + want + ", got " + (r.empty() ? "" : r[0].text));
  };
  const char* deText = "Ich habe heute leider keine Zeit, aber ";
  const char* zhText = "我今天没有时间，但是";
  const char* enText = "I don't have time today, but ";
  for (const auto& p : Pairs{{"man", "man"}, {"die", "die"}, {"wir", "wir"}, {"kan", "kann"}, {"morg", "morgen"},
                             {"viell", "vielleicht"}}) {
    firstAfter(deText, p.first, p.second);
  }
  for (const auto& p : Pairs{{"wo", "我"}, {"ni", "你"}, {"man", "满"}, {"hai", "还"}, {"mingtian", "明天"}}) {
    firstAfter(zhText, p.first, p.second);
  }
  for (const auto& p : Pairs{{"he", "he"}, {"me", "me"}, {"she", "she"}, {"tomor", "tomorrow"}, {"becau", "because"}}) {
    firstAfter(enText, p.first, p.second);
  }
  firstAfter(deText, "nihao", "你好");
  firstAfter(zhText, "danke", "danke");
  // One language only.
  e.setLastLang(Lang::None);
  e.setLanguages({false, false, true});
  within(e, "women", "women", 1);
  for (const Candidate& c : e.query("women", 45)) {
    check(c.lang == Lang::English || c.lang == Lang::Raw, "only English candidates");
  }
  e.setLanguages({true, false, false});
  for (const Candidate& c : e.query("die", 45)) {
    check(c.lang == Lang::Chinese || c.lang == Lang::Raw, "only Chinese candidates");
  }
  e.setLanguages({false, false, false});
  check(e.languages() == mk::Languages{true, false, false}, "no language at all is ignored");
  e.setLanguages({true, true, true});

  // Xiaohe double pinyin with the same dictionaries: German stays in front of Chinese made of the same keys.
  e.setPinyinScheme(mk::PinyinScheme::Xiaohe);
  e.setLanguages({true, true, false});
  for (Lang last : {Lang::None, Lang::Chinese, Lang::German}) {
    e.setLastLang(last);
    for (const auto& p : Pairs{{"nihc", "你好"},   {"womf", "我们"},   {"mktm", "明天"},   {"vsgo", "中国"},
                               {"xpxp", "谢谢"},   {"uurufa", "输入法"}, {"wwxb", "微信"},  {"uzji", "手机"},
                               {"pgyzqr", "朋友圈"}, {"lvxk", "旅行"},  {"jbtm", "今天"},   {"ufme", "什么"},
                               {"keyi", "可以"},   {"mwyz", "没有"},   {"xmzd", "现在"},   {"vidc", "知道"},
                               {"gszo", "工作"},   {"vege", "这个"},   {"womfmktmqu", "我们明天去"}}) {
      within(e, p.first, p.second, 1);
    }
    for (const auto& p : german) within(e, p.first, p.second, 1);
    for (const auto& p : Pairs{{"dann", "dann"}, {"also", "also"}, {"aber", "aber"}, {"wenn", "wenn"}}) {
      within(e, p.first, p.second, 1);
    }
    for (const auto& p : Pairs{{"ui", "是"}, {"vs", "中"}, {"wo", "我"}, {"wo", "wo"}, {"da", "大"}, {"da", "da"},
                               {"nih", "你好"}}) {
      within(e, p.first, p.second, 3);
    }
  }
  e.setLastLang(Lang::None);
  e.setLanguages({true, true, true});
  e.setPinyinScheme(mk::PinyinScheme::Full);

  // Every key press asks the engine; the keyboard waits 100 ms at most.
  double slowest = 0.0;
  std::string slowInput;
  for (mk::PinyinScheme scheme : {mk::PinyinScheme::Full, mk::PinyinScheme::Xiaohe}) {
    e.setPinyinScheme(scheme);
    for (const char* input : {"zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz",
                              "shshshshshshshshshshshshshshshshshshshshshshshshshshshshshshshsh",
                              "wmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzzlwmzz",
                              "bpmfdtnlgkhjqxrzcsywbpmfdtnlgkhjqxrzcsywbpmfdtnlgkhjqxrzcsywbpmf",
                              "nihoanihoanihoanihoanihoanihoanihoanihoanihoanihoanihoanihoaniho",
                              "jintiantianqizenmeyangwomenmingtianquzhongguoxuexizhongwenhaobuh",
                              "aoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoeaoea"}) {
      for (std::size_t n : {std::size_t{8}, std::size_t{16}, std::size_t{32}, std::size_t{64}}) {
        const std::string part = std::string(input).substr(0, n);
        double ms = 1e9;  // best of three, so that a cold start does not count
        for (int run = 0; run < 3; ++run) {
          const auto t = std::chrono::steady_clock::now();
          e.query(part);
          ms = std::min(ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        }
        if (ms > slowest) {
          slowest = ms;
          slowInput = part;
        }
      }
    }
  }
  ++checks;
  std::cout << "slowest query " << slowest << " ms: " << slowInput << "\n";
  if (slowest > 40.0) {
    ++failures;
    std::cout << "FAIL too slow\n";
  }

  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
