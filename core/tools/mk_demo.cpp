#include "mk/engine.h"

#include <fstream>
#include <iostream>
#include <string>

namespace {

const char* langName(mk::Lang lang) {
  switch (lang) {
    case mk::Lang::Chinese:
      return "Chinese";
    case mk::Lang::German:
      return "German";
    case mk::Lang::English:
      return "English";
    case mk::Lang::Raw:
      return "Raw";
    case mk::Lang::None:
    default:
      return "None";
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: mk_demo <pinyin.tsv> <german.tsv>\n";
    return 1;
  }

  mk::Engine engine;
  {
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
      std::cerr << "cannot open " << argv[1] << "\n";
      return 1;
    }
    std::string error;
    if (!engine.loadPinyin(in, &error)) {
      std::cerr << argv[1] << ": " << error << "\n";
      return 1;
    }
  }
  {
    std::ifstream in(argv[2], std::ios::binary);
    if (!in) {
      std::cerr << "cannot open " << argv[2] << "\n";
      return 1;
    }
    std::string error;
    if (!engine.loadGerman(in, &error)) {
      std::cerr << argv[2] << ": " << error << "\n";
      return 1;
    }
  }

  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    auto cands = engine.query(line);
    for (const auto& c : cands) {
      std::cout << c.text << '\t' << langName(c.lang) << '\t' << c.consumed << '\n';
    }
  }
  return 0;
}
