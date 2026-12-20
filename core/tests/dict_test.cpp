// Checks the mixed ranking with the real dictionaries in data/dict.
#include "mk/engine.h"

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

  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
