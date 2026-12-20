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
  if (!zh || !de || !e.loadPinyin(zh, &error) || !e.loadGerman(de, &error)) {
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
                               {"man", "慢"}, {"da", "da"}, {"da", "大"}, {"bei", "bei"},
                               {"bei", "被"}, {"du", "du"}, {"du", "读"}}) {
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

  // Every key press asks the engine; the keyboard waits 100 ms at most.
  double slowest = 0.0;
  std::string slowInput;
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
  ++checks;
  std::cout << "slowest query " << slowest << " ms: " << slowInput << "\n";
  if (slowest > 40.0) {
    ++failures;
    std::cout << "FAIL too slow\n";
  }

  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
