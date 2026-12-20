// Query latency. Without arguments it uses large synthetic dictionaries,
// with a pinyin and a german file it uses those.
#include "mk/engine.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  using Clock = std::chrono::steady_clock;
  std::cout << std::unitbuf;  // keep finished lines if the run is stopped
  std::mt19937 rng(42);
  auto pick = [&](std::size_t n) { return static_cast<std::size_t>(rng() % n); };

  const std::vector<std::string> initials{"b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h",
                                          "j", "q", "x", "zh", "ch", "sh", "r", "z", "c", "s"};
  const std::vector<std::string> finals{"a", "ai", "an", "ang", "ao", "e", "ei", "en", "eng",
                                        "i", "ian", "iang", "ie", "in", "ing", "ong", "u", "uo"};
  const std::vector<std::string> german{"ver", "ge", "be", "ein", "aus", "schön", "haus", "stra",
                                        "ße", "ung", "lich", "keit", "über", "mann", "tag", "en"};

  const bool files = argc == 3;
  std::ostringstream zh;
  for (int i = 0; i < 100000 && !files; ++i) {
    std::size_t n = i < 8000 ? 1 : 2 + pick(3);
    std::string pinyin;
    for (std::size_t k = 0; k < n; ++k) {
      if (k) pinyin += ' ';
      pinyin += initials[pick(initials.size())] + finals[pick(finals.size())];
    }
    zh << "词" << i << '\t' << pinyin << '\t' << 1 + pick(100000) << '\n';
  }
  std::ostringstream de;
  for (int i = 0; i < 300000 && !files; ++i) {
    std::string word;
    for (std::size_t k = 0, n = 2 + pick(4); k < n; ++k) word += german[pick(german.size())];
    de << word << static_cast<char>('a' + pick(26)) << static_cast<char>('a' + pick(26)) << '\t'
       << 1 + pick(100000) << '\n';
  }

  mk::Engine e;
  std::istringstream zhText(zh.str()), deText(de.str());
  std::ifstream zhFile, deFile;
  if (files) {
    zhFile.open(argv[1], std::ios::binary);
    deFile.open(argv[2], std::ios::binary);
    if (!zhFile || !deFile) {
      std::cout << "cannot open dictionaries\n";
      return 2;
    }
  }
  std::istream& zhIn = files ? static_cast<std::istream&>(zhFile) : zhText;
  std::istream& deIn = files ? static_cast<std::istream&>(deFile) : deText;
  std::string error;
  auto t0 = Clock::now();
  if (!e.loadPinyin(zhIn, &error) || !e.loadGerman(deIn, &error)) {
    std::cout << "load failed: " << error << "\n";
    return 2;
  }
  std::cout << "load ms: " << std::chrono::duration<double, std::milli>(Clock::now() - t0).count()
            << "\n";

  std::string sentence;
  while (sentence.size() < 60) sentence += "shang";
  std::string longInput;
  while (longInput.size() < 1000) longInput += "xian";
  bool ok = true;
  for (const std::string& q : {std::string("s"), std::string("v"), std::string("g"),
                               std::string("sch"), std::string("schoen"), std::string("xian"),
                               std::string("verge"), sentence, longInput}) {
    std::vector<double> times;
    std::size_t found = 0;
    const auto begin = Clock::now();
    // Stop early when something is far too slow.
    while (times.size() < 50 && (times.size() < 3 || Clock::now() - begin < std::chrono::seconds(2))) {
      auto start = Clock::now();
      found += e.query(q).size();
      times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    const std::size_t runs = times.size();
    std::sort(times.begin(), times.end());
    const double median = times[runs / 2];
    std::cout << q.substr(0, 12) << " (" << q.size() << " bytes) median " << median << " ms, max "
              << times.back() << " ms, candidates " << found / runs << "\n";
    if (q.size() <= 64 && median > 5.0) ok = false;
  }
  std::cout << (ok ? "within target\n" : "TOO SLOW\n");
  return ok ? 0 : 1;
}
