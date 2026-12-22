#pragma once

// Writes a small language model in the format of tools/build_lm.py.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

struct ModelRow {
  std::vector<std::string> words;  // two or three; the pair of a triple's first two must be there as well
  double probability;
};

inline std::string makeModel(const std::vector<ModelRow>& rows, double backoff = 0.4) {
  auto quantize = [](double p) { return static_cast<char>(static_cast<unsigned char>(std::lround(-std::log10(p) * 32))); };
  auto number = [](std::string& out, std::size_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>(static_cast<unsigned char>(v >> (8 * i) & 255)));
  };
  std::map<std::string, std::size_t> ids;
  for (const ModelRow& r : rows)
    for (const std::string& w : r.words) ids[w] = 0;
  std::string text;
  std::size_t next = 0;
  for (auto& [word, id] : ids) {
    id = next++;
    text += word + "\n";
  }
  using Pair = std::pair<std::size_t, std::size_t>;
  std::map<Pair, double> pairs;
  std::map<Pair, std::map<std::size_t, double>> triples;
  for (const ModelRow& r : rows) {
    const Pair p{ids[r.words[0]], ids[r.words[1]]};
    if (r.words.size() == 2) pairs[p] = r.probability;
    else triples[p][ids[r.words[2]]] = r.probability;
  }
  std::string starts, second, secondProb, contexts, contextBackoff, contextStarts, third, thirdProb;
  std::size_t index = 0, thirds = 0;
  for (std::size_t w = 0; w < ids.size(); ++w) {
    number(starts, index, 4);
    for (const auto& [pair, p] : pairs) {
      if (pair.first != w) continue;
      number(second, pair.second, 3);
      secondProb.push_back(quantize(p));
      const auto it = triples.find(pair);
      if (it != triples.end()) {
        number(contexts, index, 4);
        contextBackoff.push_back(quantize(backoff));
        number(contextStarts, thirds, 4);
        for (const auto& [last, q] : it->second) {
          number(third, last, 3);
          thirdProb.push_back(quantize(q));
          ++thirds;
        }
      }
      ++index;
    }
  }
  number(starts, index, 4);
  number(contextStarts, thirds, 4);
  std::string out = "MKLM0001";
  for (std::size_t v : {ids.size(), pairs.size(), contextBackoff.size(), thirds, text.size()}) number(out, v, 4);
  return out + text + std::string(ids.size(), quantize(backoff)) + starts + second + secondProb + contexts +
         contextBackoff + contextStarts + third + thirdProb;
}
