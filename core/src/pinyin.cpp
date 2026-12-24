#include "pinyin.h"

#include "shuangpin.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mk {
namespace detail {
namespace {

constexpr std::uint8_t kUe = 26;

bool chineseUnitsOk(const std::vector<Unit>& units) {
  for (const Unit& u : units) {
    if (u.kind == UnitKind::Other || u.kind == UnitKind::UmlA || u.kind == UnitKind::UmlO ||
        u.kind == UnitKind::SharpS) {
      return false;
    }
  }
  return true;
}

std::string normalizeSyllable(std::string_view raw) {
  std::string out;
  std::size_t i = 0;
  while (i < raw.size()) {
    unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c < 0x80) {
      if (!isAsciiLetter(c)) return {};
      out.push_back(asciiLower(c));
      ++i;
      continue;
    }
    if (c == 0xC3 && i + 1 < raw.size()) {
      unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      if (c1 == 0xBC || c1 == 0x9C) {
        out.append("\xC3\xBC");
        i += 2;
        continue;
      }
    }
    return {};
  }
  return out;
}

bool packSyllable(const std::string& syl, std::vector<std::uint8_t>& out) {
  out.clear();
  std::size_t i = 0;
  while (i < syl.size()) {
    unsigned char c = static_cast<unsigned char>(syl[i]);
    if (c < 0x80) {
      if (!isAsciiLetter(c)) return false;
      char low = asciiLower(c);
      out.push_back(low == 'v' ? kUe : static_cast<std::uint8_t>(low - 'a'));
      ++i;
      continue;
    }
    if (c == 0xC3 && i + 1 < syl.size()) {
      unsigned char c1 = static_cast<unsigned char>(syl[i + 1]);
      if (c1 == 0xBC || c1 == 0x9C) {
        out.push_back(kUe);
        i += 2;
        continue;
      }
    }
    return false;
  }
  return !out.empty();
}

bool unitMatchesLetter(std::uint8_t letter, const Unit& u) {
  if (letter == kUe) {
    return u.kind == UnitKind::UmlU || (u.kind == UnitKind::Letter && u.letter == 'v');
  }
  return u.kind == UnitKind::Letter && u.letter == static_cast<char>('a' + letter);
}

bool coversWhole(const std::vector<Unit>& units, std::size_t endUnit) {
  if (endUnit == units.size()) return true;
  for (std::size_t p = endUnit; p < units.size(); ++p) {
    if (units[p].kind != UnitKind::Sep) return false;
  }
  return true;
}

constexpr double kInitialFactor = 1.0 / 20.0;
constexpr double kSwapFactor = 1.0 / 50.0;
constexpr int kFuzzyStateCap = 1024;
// For a whole query: odd input such as 64 times "z" must not make a key slow.
constexpr int kFuzzyQueryBudget = 8000;
constexpr std::uint32_t kFuzzyWords = 4;
// In a sentence, choosing a word once counts like this many uses in the dictionary's texts.
constexpr double kLearnedCount = 1000.0;
constexpr std::size_t kWordsPerSpan = 16;
constexpr std::size_t kBeam = 8;

char packedLetter(std::uint8_t packed) {
  return packed == kUe ? 'v' : static_cast<char>('a' + packed);
}

bool vowelOnlyLetter(char c) { return c == 'a' || c == 'e' || c == 'o'; }

double fuzzyPenalty(int initials, int swaps) {
  double p = 0.0;
  if (initials > 0) p += static_cast<double>(initials) * std::log(kInitialFactor);
  if (swaps > 0) p += static_cast<double>(swaps) * std::log(kSwapFactor);
  return p;
}

int fuzzyCost(int initials, int swaps) { return initials * 300 + swaps * 391; }

bool spanHasSep(const std::vector<Unit>& units, std::size_t pos, std::size_t len) {
  for (std::size_t i = 0; i < len; ++i) {
    if (units[pos + i].kind == UnitKind::Sep) return true;
  }
  return false;
}

bool matchSwapLetters(const std::vector<Unit>& units, std::size_t pos, const std::uint8_t* letters,
                      std::uint8_t len) {
  if (len < 2 || pos + len > units.size() || spanHasSep(units, pos, len)) return false;
  bool used = false;
  std::uint8_t i = 0;
  while (i < len) {
    if (unitMatchesLetter(letters[i], units[pos + i])) {
      ++i;
      continue;
    }
    if (used || static_cast<std::uint8_t>(i + 1) >= len) return false;
    if (letters[i] == letters[i + 1]) return false;
    if (!unitMatchesLetter(letters[i + 1], units[pos + i]) ||
        !unitMatchesLetter(letters[i], units[pos + i + 1])) {
      return false;
    }
    used = true;
    i = static_cast<std::uint8_t>(i + 2);
  }
  return used;
}

bool syllableInitial1(const std::uint8_t* letters, std::uint8_t len, char c) {
  if (len == 0 || vowelOnlyLetter(c)) return false;
  return packedLetter(letters[0]) == c;
}

bool syllableInitial2(const std::uint8_t* letters, std::uint8_t len, char c) {
  if (len < 2) return false;
  if (c != 'z' && c != 'c' && c != 's') return false;
  return packedLetter(letters[0]) == c && packedLetter(letters[1]) == 'h';
}

constexpr std::uint64_t kHashBase = 1099511628211ull;

std::uint64_t extendHash(std::uint64_t hash, std::string_view text) {
  for (unsigned char c : text) hash = hash * kHashBase + c;
  return hash;
}

}  // namespace

std::string_view PinyinDict::textOf(int entry) const {
  if (entry < 0 || static_cast<std::size_t>(entry) >= entries_.size()) return {};
  const Entry& e = entries_[static_cast<std::size_t>(entry)];
  if (e.textLen == 0 || e.textOff > texts_.size() ||
      e.textLen > texts_.size() - e.textOff) {
    return {};
  }
  return std::string_view(texts_.data() + e.textOff, e.textLen);
}

void PinyinDict::buildTextIndex() {
  textIndex_.clear();
  if (entries_.empty()) return;
  std::vector<std::uint32_t> order(entries_.size());
  for (std::uint32_t i = 0; i < entries_.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
    const std::string_view ta = textOf(static_cast<int>(a));
    const std::string_view tb = textOf(static_cast<int>(b));
    if (ta != tb) return ta < tb;
    return a < b;
  });
  textIndex_.reserve(order.size());
  readingShare_.assign(entries_.size(), 1.0f);
  for (std::size_t i = 0; i < order.size();) {
    textIndex_.push_back(order[i]);
    double sum = 0.0;
    std::size_t j = i;
    for (; j < order.size() && textOf(static_cast<int>(order[j])) == textOf(static_cast<int>(order[i])); ++j) {
      sum += static_cast<double>(entries_[order[j]].count);
    }
    if (j > i + 1 && sum > 0.0) {
      for (std::size_t k = i; k < j; ++k) {
        readingShare_[order[k]] = static_cast<float>(static_cast<double>(entries_[order[k]].count) / sum);
      }
    }
    i = j;
  }
  std::vector<std::uint32_t>().swap(order);
  textIndex_.shrink_to_fit();
}

int PinyinDict::wordId(std::string_view text) const {
  std::size_t lo = 0;
  std::size_t hi = textIndex_.size();
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (textOf(static_cast<int>(textIndex_[mid])) < text) lo = mid + 1;
    else hi = mid;
  }
  if (lo >= textIndex_.size()) return -1;
  const int id = static_cast<int>(textIndex_[lo]);
  if (textOf(id) != text) return -1;
  return id;
}

std::string PinyinDict::codeOf(int entry) const {
  if (entry < 0 || static_cast<std::size_t>(entry) >= entries_.size()) return {};
  const Entry& e = entries_[static_cast<std::size_t>(entry)];
  std::string out;
  for (std::uint16_t s = 0; s < e.sylCount; ++s) {
    if (s != 0) out.push_back(' ');
    const std::uint16_t id = entrySyls_[e.sylOff + s];
    if (id < syllables_.size()) out += syllables_[id];
  }
  return out;
}

void PinyinDict::collectKeys(std::vector<std::string>& keys) const {
  keys.clear();
  keys.reserve(entries_.size());
  for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
    keys.push_back(codeOf(i) + '\t' + std::string(textOf(i)));
  }
}

bool PinyinDict::parseSyllables(std::string_view field, std::vector<std::string>& out) {
  out.clear();
  std::size_t i = 0;
  while (i < field.size()) {
    while (i < field.size() && (field[i] == ' ' || field[i] == '\t')) ++i;
    if (i >= field.size()) break;
    std::size_t j = i;
    while (j < field.size() && field[j] != ' ' && field[j] != '\t') ++j;
    std::string syl = normalizeSyllable(field.substr(i, j - i));
    if (syl.empty()) return false;
    out.push_back(std::move(syl));
    i = j;
  }
  return !out.empty();
}

void PinyinDict::add(std::string_view text, const std::vector<std::string>& syllables, std::uint64_t count) {
  Entry e;
  e.textOff = static_cast<std::uint32_t>(texts_.size());
  e.textLen = static_cast<std::uint16_t>(std::min<std::size_t>(text.size(), 65535));
  texts_.append(text.data(), e.textLen);
  e.sylOff = static_cast<std::uint32_t>(entrySyls_.size());
  e.sylCount = static_cast<std::uint16_t>(syllables.size());
  e.count = static_cast<std::uint32_t>(std::min<std::uint64_t>(count, UINT32_MAX));
  for (const std::string& syl : syllables) {
    const auto it = sylIds_.emplace(syl, static_cast<std::uint16_t>(syllables_.size()));
    if (it.second) syllables_.push_back(syl);
    entrySyls_.push_back(it.first->second);
  }
  entries_.push_back(e);
  if (total_ > UINT64_MAX - count) total_ = UINT64_MAX;
  else total_ += count;
}

void PinyinDict::ingest(const std::vector<Incoming>& extra) {
  for (const Incoming& in : extra) add(in.text, in.syllables, in.count);
}

int PinyinDict::childOf(int node, std::uint16_t syl) const {
  const Node n = nodeAt(static_cast<std::size_t>(node));
  int lo = 0;
  int hi = static_cast<int>(n.edgeCount);
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    const Edge e = edgeAt(n.edgeOff + static_cast<std::uint32_t>(mid));
    if (e.syl < syl) lo = mid + 1;
    else hi = mid;
  }
  if (lo < static_cast<int>(n.edgeCount)) {
    const Edge e = edgeAt(n.edgeOff + static_cast<std::uint32_t>(lo));
    if (e.syl == syl) return static_cast<int>(e.child);
  }
  return -1;
}

void PinyinDict::rebuild() {
  nodes_.clear();
  edges_.clear();
  words_.clear();
  sylLetters_.clear();
  sylLen_.clear();
  sylOff_.clear();
  sylKeys_.clear();

  std::vector<std::uint8_t> packed;
  for (const std::string& syl : syllables_) {
    packSyllable(syl, packed);
    sylOff_.push_back(static_cast<std::uint32_t>(sylLetters_.size()));
    sylLen_.push_back(static_cast<std::uint8_t>(packed.size()));
    sylLetters_.insert(sylLetters_.end(), packed.begin(), packed.end());
    std::string letters;
    for (std::uint8_t letter : packed) letters.push_back(packedLetter(letter));
    sylKeys_.push_back(xiaoheKeys(letters));
  }

  if (entries_.empty()) {
    textIndex_.clear();
    return;
  }

  std::vector<int> order(entries_.size());
  for (int i = 0; i < static_cast<int>(entries_.size()); ++i) order[static_cast<std::size_t>(i)] = i;
  auto keyLess = [&](int a, int b) {
    const Entry& ea = entries_[static_cast<std::size_t>(a)];
    const Entry& eb = entries_[static_cast<std::size_t>(b)];
    std::uint16_t n = std::min(ea.sylCount, eb.sylCount);
    for (std::uint16_t i = 0; i < n; ++i) {
      std::uint16_t sa = entrySyls_[ea.sylOff + i];
      std::uint16_t sb = entrySyls_[eb.sylOff + i];
      if (sa != sb) return sa < sb;
    }
    if (ea.sylCount != eb.sylCount) return ea.sylCount < eb.sylCount;
    const std::string_view ta = textOf(a);
    const std::string_view tb = textOf(b);
    if (ta != tb) return ta < tb;
    return a < b;
  };
  std::sort(order.begin(), order.end(), keyLess);

  // The same word given twice counts once, with both counts.
  std::size_t kept = 0;
  for (std::size_t i = 0; i < order.size(); ++i) {
    if (kept > 0) {
      Entry& last = entries_[static_cast<std::size_t>(order[kept - 1])];
      Entry& e = entries_[static_cast<std::size_t>(order[i])];
      if (last.sylCount == e.sylCount && textOf(order[kept - 1]) == textOf(order[i]) &&
          std::equal(entrySyls_.begin() + last.sylOff, entrySyls_.begin() + last.sylOff + last.sylCount,
                     entrySyls_.begin() + e.sylOff)) {
        const std::uint64_t sum = static_cast<std::uint64_t>(last.count) + e.count;
        last.count = static_cast<std::uint32_t>(std::min<std::uint64_t>(sum, UINT32_MAX));
        e.count = 0;  // dropped below
        e.sylCount = 0;
        continue;
      }
    }
    order[kept++] = order[i];
  }
  if (kept < order.size()) {
    order.resize(kept);
    std::vector<int> moved(entries_.size(), -1);
    std::size_t to = 0;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].sylCount == 0) continue;
      moved[i] = static_cast<int>(to);
      entries_[to++] = entries_[i];
    }
    entries_.resize(to);
    for (int& i : order) i = moved[static_cast<std::size_t>(i)];
  }

  struct Frame {
    int node;
    int begin;
    int end;
    int depth;
  };
  nodes_.push_back(NodeStart{});
  std::vector<Frame> queue;
  queue.push_back(Frame{0, 0, static_cast<int>(order.size()), 0});

  for (std::size_t qi = 0; qi < queue.size(); ++qi) {
    Frame fr = queue[qi];
    const std::uint32_t edgeOff = static_cast<std::uint32_t>(edges_.size());
    const std::uint32_t wordOff = static_cast<std::uint32_t>(words_.size());
    int i = fr.begin;
    while (i < fr.end) {
      const Entry& e = entries_[static_cast<std::size_t>(order[static_cast<std::size_t>(i)])];
      if (static_cast<int>(e.sylCount) == fr.depth) {
        words_.push_back(order[static_cast<std::size_t>(i)]);
        ++i;
        continue;
      }
      std::uint16_t syl = entrySyls_[e.sylOff + static_cast<std::uint32_t>(fr.depth)];
      int j = i + 1;
      while (j < fr.end) {
        const Entry& e2 = entries_[static_cast<std::size_t>(order[static_cast<std::size_t>(j)])];
        if (static_cast<int>(e2.sylCount) <= fr.depth) break;
        if (entrySyls_[e2.sylOff + static_cast<std::uint32_t>(fr.depth)] != syl) break;
        ++j;
      }
      int child = static_cast<int>(nodes_.size());
      nodes_.push_back(NodeStart{});
      edges_.push_back(syl);
      queue.push_back(Frame{child, i, j, fr.depth + 1});
      i = j;
    }
    std::sort(words_.begin() + static_cast<std::ptrdiff_t>(wordOff), words_.end(),
              [&](int a, int b) {
                const Entry& ea = entries_[static_cast<std::size_t>(a)];
                const Entry& eb = entries_[static_cast<std::size_t>(b)];
                if (ea.count != eb.count) return ea.count > eb.count;
                return textOf(a) < textOf(b);
              });
    nodes_[static_cast<std::size_t>(fr.node)] = NodeStart{edgeOff, wordOff};
  }
  nodes_.push_back(NodeStart{static_cast<std::uint32_t>(edges_.size()), static_cast<std::uint32_t>(words_.size())});

  std::vector<int>().swap(order);
  std::vector<Frame>().swap(queue);
  nodes_.shrink_to_fit();
  edges_.shrink_to_fit();
  words_.shrink_to_fit();
  entries_.shrink_to_fit();
  texts_.shrink_to_fit();
  entrySyls_.shrink_to_fit();
  buildTextIndex();
}

void PinyinDict::collectFrom(const std::vector<Unit>& units, std::size_t start, bool allowIncomplete,
                             const Tables& tables, int& fuzzyBudget, std::vector<Match>& out) const {
  const auto& complete = tables.complete;
  const auto& swapped = tables.swapped;
  const auto& prefixes = tables.prefixes;
  const auto& suffixClean = tables.suffixClean;
  out.clear();
  if (nodes_.empty() || start >= units.size()) return;
  if (units[start].kind == UnitKind::Sep) return;

  struct State {
    int node;
    std::size_t pos;
    int syllables;
    bool afterSep;
    int nInit;
    int nSwap;
  };
  std::vector<State> queue;
  auto keyOf = [&](int node, std::size_t pos, bool afterSep) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(node)) << 32) |
           (static_cast<std::uint64_t>(pos) << 1) | (afterSep ? 1ull : 0ull);
  };
  std::unordered_map<std::uint64_t, int> bestCost;
  std::vector<int> fuzzyAt(units.size() + 1, 0);

  auto pushState = [&](State st) {
    const bool fuzzy = st.nInit > 0 || st.nSwap > 0;
    const std::uint64_t key = keyOf(st.node, st.pos, st.afterSep);
    const int cost = fuzzyCost(st.nInit, st.nSwap);
    auto it = bestCost.find(key);
    if (it != bestCost.end() && it->second <= cost) return;
    const bool isNew = it == bestCost.end();
    if (fuzzy && isNew && (fuzzyBudget <= 0 || (st.pos <= units.size() && fuzzyAt[st.pos] >= kFuzzyStateCap))) return;
    bestCost[key] = cost;
    if (fuzzy && isNew) {
      --fuzzyBudget;
      if (st.pos <= units.size()) ++fuzzyAt[st.pos];
    }
    queue.push_back(st);
  };

  auto emitWords = [&](int node, std::size_t endUnit, bool incomplete, int nInit, int nSwap) {
    const Node nd = nodeAt(static_cast<std::size_t>(node));
    // Words of a node are sorted by count. A guess only needs the common ones;
    // all of them would make queries of initials slow.
    const std::uint32_t words = (nInit > 0 || nSwap > 0) ? std::min(nd.wordCount, kFuzzyWords) : nd.wordCount;
    for (std::uint32_t w = 0; w < words; ++w) {
      Match m;
      m.entry = words_[nd.wordOff + w];
      m.endUnit = endUnit;
      m.incomplete = incomplete;
      m.initials = nInit;
      m.swaps = nSwap;
      out.push_back(m);
    }
  };

  pushState(State{0, start, 0, false, 0, 0});

  for (std::size_t qi = 0; qi < queue.size(); ++qi) {
    const State st = queue[qi];
    const std::uint64_t key = keyOf(st.node, st.pos, st.afterSep);
    auto it = bestCost.find(key);
    if (it == bestCost.end() || it->second < fuzzyCost(st.nInit, st.nSwap)) continue;

    if (st.syllables > 0 && !st.afterSep) {
      emitWords(st.node, st.pos, false, st.nInit, st.nSwap);
    }

    if (st.pos == units.size()) continue;

    if (units[st.pos].kind == UnitKind::Sep) {
      if (st.syllables > 0 && !st.afterSep) {
        pushState(State{st.node, st.pos + 1, st.syllables, true, st.nInit, st.nSwap});
      }
      continue;
    }

    auto follow = [&](const SylMatch& m, int addInit, int addSwap) {
      int child = childOf(st.node, m.id);
      if (child >= 0) {
        pushState(State{child, m.end, st.syllables + 1, false, st.nInit + addInit, st.nSwap + addSwap});
      }
    };
    for (const SylMatch& m : complete[st.pos]) follow(m, 0, 0);
    for (const SylMatch& m : swapped[st.pos]) follow(m, 0, 1);

    auto addUnfinished = [&] {
      if (!allowIncomplete || !suffixClean[st.pos]) return;
      for (std::uint16_t syl : prefixes[st.pos]) {
        int child = childOf(st.node, syl);
        if (child < 0) continue;
        emitWords(child, units.size(), true, st.nInit, st.nSwap);
      }
    };
    if (!tables.guesses) {
      addUnfinished();
      continue;
    }

    const Node node = nodeAt(static_cast<std::size_t>(st.node));
    if (units[st.pos].kind == UnitKind::Letter) {
      const char lead = units[st.pos].letter;
      const bool twoInit = (lead == 'z' || lead == 'c' || lead == 's') && st.pos + 1 < units.size() &&
                           units[st.pos + 1].kind == UnitKind::Letter && units[st.pos + 1].letter == 'h';
      for (std::uint32_t ei = 0; ei < node.edgeCount; ++ei) {
        const Edge edge = edgeAt(node.edgeOff + ei);
        const std::uint8_t len = sylLen_[edge.syl];
        const std::uint8_t* letters = sylLetters_.data() + sylOff_[edge.syl];
        if (syllableInitial1(letters, len, lead)) {
          pushState(State{static_cast<int>(edge.child), st.pos + 1, st.syllables + 1, false,
                          st.nInit + 1, st.nSwap});
        }
        if (twoInit && syllableInitial2(letters, len, lead)) {
          pushState(State{static_cast<int>(edge.child), st.pos + 2, st.syllables + 1, false,
                          st.nInit + 1, st.nSwap});
        }
      }
    }

    for (std::uint32_t ei = 0; ei < node.edgeCount; ++ei) {
      const Edge ea = edgeAt(node.edgeOff + ei);
      const std::uint8_t lenA = sylLen_[ea.syl];
      const std::uint32_t offA = sylOff_[ea.syl];
      if (lenA == 0) continue;
      if (lenA >= 2) {
        if (st.pos + static_cast<std::size_t>(lenA) - 1 >= units.size()) continue;
        if (spanHasSep(units, st.pos, static_cast<std::size_t>(lenA) - 1)) continue;
        bool prefixOk = true;
        for (std::uint8_t k = 0; k + 1 < lenA; ++k) {
          if (!unitMatchesLetter(sylLetters_[offA + k], units[st.pos + k])) {
            prefixOk = false;
            break;
          }
        }
        if (!prefixOk) continue;
      }
      const Node mid = nodeAt(ea.child);
      for (std::uint32_t ej = 0; ej < mid.edgeCount; ++ej) {
        const Edge eb = edgeAt(mid.edgeOff + ej);
        const std::uint8_t lenB = sylLen_[eb.syl];
        const std::uint32_t offB = sylOff_[eb.syl];
        if (lenB == 0) continue;
        const std::size_t len = static_cast<std::size_t>(lenA) + static_cast<std::size_t>(lenB);
        if (st.pos + len > units.size() || spanHasSep(units, st.pos, len)) continue;
        const std::uint8_t lastA = sylLetters_[offA + lenA - 1];
        const std::uint8_t firstB = sylLetters_[offB];
        if (lastA == firstB) continue;
        bool ok = unitMatchesLetter(firstB, units[st.pos + lenA - 1]) &&
                  unitMatchesLetter(lastA, units[st.pos + lenA]);
        for (std::uint8_t k = 1; k < lenB && ok; ++k) {
          if (!unitMatchesLetter(sylLetters_[offB + k], units[st.pos + lenA + k])) ok = false;
        }
        if (!ok) continue;
        pushState(State{static_cast<int>(eb.child), st.pos + len, st.syllables + 2, false, st.nInit,
                        st.nSwap + 1});
      }
    }

    addUnfinished();
  }
}

std::size_t PinyinDict::consumedBytes(const std::vector<Unit>& units, std::size_t endUnit,
                                      std::size_t inputSize) const {
  if (endUnit >= units.size()) return inputSize;
  std::size_t bytes = units[endUnit].bytePos;
  if (units[endUnit].kind == UnitKind::Sep) {
    if (endUnit + 1 >= units.size()) return inputSize;
    bytes = units[endUnit + 1].bytePos;
  }
  return bytes;
}

PinyinDict::Tables PinyinDict::shuangpinTables(const std::vector<Unit>& units) const {
  const std::size_t n = units.size();
  Tables tables;
  tables.guesses = false;
  tables.complete.resize(n);
  tables.swapped.resize(n);
  tables.prefixes.resize(n);
  tables.suffixClean.assign(n, 0);
  if (n > 0) tables.suffixClean[n - 1] = 1;  // only one key can be left over
  for (std::size_t pos = 0; pos < n; ++pos) {
    if (units[pos].kind != UnitKind::Letter) continue;
    for (std::size_t sid = 0; sid < sylKeys_.size(); ++sid) {
      const std::array<char, 2>& keys = sylKeys_[sid];
      if (keys[0] != units[pos].letter) continue;
      const std::uint16_t id = static_cast<std::uint16_t>(sid);
      if (pos + 1 == n) {
        tables.prefixes[pos].push_back(id);
        continue;
      }
      const Unit& next = units[pos + 1];
      // A key that types ü is the final of nü and lü, but not the v of dui.
      const bool umlaut = next.kind == UnitKind::UmlU && keys[1] == 'v' && (keys[0] == 'n' || keys[0] == 'l');
      if (umlaut || (next.kind == UnitKind::Letter && next.letter == keys[1])) {
        tables.complete[pos].push_back(SylMatch{id, static_cast<std::uint32_t>(pos + 2)});
      }
    }
  }
  return tables;
}

PinyinDict::Tables PinyinDict::tablesFor(const std::vector<Unit>& units, PinyinScheme scheme) const {
  if (scheme == PinyinScheme::Xiaohe) return shuangpinTables(units);
  const std::size_t n = units.size();
  Tables tables;
  tables.complete.resize(n);
  tables.swapped.resize(n);
  tables.prefixes.resize(n);
  tables.suffixClean.assign(n, 0);
  auto& complete = tables.complete;
  auto& swapped = tables.swapped;
  auto& prefixes = tables.prefixes;
  auto& suffixClean = tables.suffixClean;
  bool clean = true;
  for (std::size_t pos = n; pos-- > 0;) {
    if (units[pos].kind == UnitKind::Sep) clean = false;
    suffixClean[pos] = clean ? 1 : 0;
  }
  for (std::size_t pos = 0; pos < n; ++pos) {
    if (units[pos].kind == UnitKind::Sep) continue;
    for (std::size_t sid = 0; sid < sylLen_.size(); ++sid) {
      std::uint16_t id = static_cast<std::uint16_t>(sid);
      std::uint8_t len = sylLen_[sid];
      std::uint32_t off = sylOff_[sid];
      const std::uint8_t* letters = sylLetters_.data() + off;
      bool full = true;
      if (pos + len > n) full = false;
      std::size_t matched = 0;
      for (; matched < len && pos + matched < n; ++matched) {
        if (units[pos + matched].kind == UnitKind::Sep) {
          full = false;
          break;
        }
        if (!unitMatchesLetter(sylLetters_[off + matched], units[pos + matched])) {
          full = false;
          break;
        }
      }
      if (full && matched == len) {
        complete[pos].push_back(SylMatch{id, static_cast<std::uint32_t>(pos + len)});
      } else if (suffixClean[pos] && matched > 0 && matched < len && pos + matched == n) {
        prefixes[pos].push_back(id);
      }
      if (!(full && matched == len) && matchSwapLetters(units, pos, letters, len)) {
        swapped[pos].push_back(SylMatch{id, static_cast<std::uint32_t>(pos + len)});
      }
    }
  }
  return tables;
}

void PinyinDict::addWords(const std::vector<Unit>& units, std::size_t inputSize, const std::vector<Match>& matches,
                          std::vector<ChineseHit>& out, const LanguageModel* model,
                          int previousWord) const {
  const int before = model != nullptr ? model->idOf(previousWord) : -1;
  const double total = total_ > 0 ? static_cast<double>(total_) : 1.0;
  for (const Match& m : matches) {
    const Entry& e = entries_[static_cast<std::size_t>(m.entry)];
    ChineseHit hit;
    hit.text = std::string(textOf(m.entry));
    hit.code = codeOf(m.entry);
    hit.count = e.count;
    hit.prob = static_cast<double>(e.count) / total;
    if (before >= 0) {
      const double share = readingShare_[static_cast<std::size_t>(m.entry)];
      hit.prob = model->probability(-1, before, model->idOf(wordId(textOf(m.entry))), hit.prob / share) * share;
    }
    hit.consumed = inputSize;
    const bool fuzzy = m.initials > 0 || m.swaps > 0;
    hit.pathScore = std::log(hit.prob) + fuzzyPenalty(m.initials, m.swaps);
    if (m.incomplete) {
      if (fuzzy) {
        hit.kind = ZhKind::Fuzzy;
        hit.pathScore += std::log(0.5);
      } else {
        hit.kind = ZhKind::Completion;
      }
      out.push_back(std::move(hit));
    } else if (coversWhole(units, m.endUnit)) {
      hit.kind = fuzzy ? ZhKind::Fuzzy : ZhKind::Exact;
      out.push_back(std::move(hit));
    } else {
      hit.kind = ZhKind::Partial;
      hit.consumed = consumedBytes(units, m.endUnit, inputSize);
      // A guess for only a part of the input is noise ("nu" would give 女 for n).
      if (fuzzy) continue;
      if (hit.consumed > 0 && hit.consumed < inputSize) out.push_back(std::move(hit));
    }
  }
}

void PinyinDict::queryWords(const std::vector<Unit>& units, std::size_t inputSize,
                            std::vector<ChineseHit>& out, PinyinScheme scheme) const {
  out.clear();
  if (entries_.empty() || units.empty() || !chineseUnitsOk(units) || nodes_.empty()) return;
  std::vector<Match> matches;
  int fuzzyBudget = kFuzzyQueryBudget;
  collectFrom(units, 0, true, tablesFor(units, scheme), fuzzyBudget, matches);
  addWords(units, inputSize, matches, out);
}

void PinyinDict::query(const std::vector<Unit>& units, std::size_t inputSize, std::size_t limit,
                       std::vector<ChineseHit>& out, const LanguageModel* model,
                       int previousWord, const PinyinDict* learned, PinyinScheme scheme) const {
  out.clear();
  if (entries_.empty() || units.empty() || !chineseUnitsOk(units) || nodes_.empty()) return;

  const std::size_t n = units.size();
  const Tables tables = tablesFor(units, scheme);
  const double total = total_ > 0 ? static_cast<double>(total_) : 1.0;
  std::vector<Match> matches;
  int fuzzyBudget = kFuzzyQueryBudget;
  collectFrom(units, 0, true, tables, fuzzyBudget, matches);
  addWords(units, inputSize, matches, out, model, previousWord);

  (void)limit;
  constexpr std::size_t beam = kBeam;
  constexpr std::size_t maxSentences = 3;

  struct DpMatch {
    int entry = 0;
    std::size_t endUnit = 0;
    double logp = 0.0;  // without the words before it, for the choice of words
    double own = 0.0;   // probability of the text, all readings
    double fixed = 0.0;  // logarithm of the part that does not depend on the words before it
    int word = -1;      // id in the language model
    bool guessedSingle = false;  // one syllable, given by an initial or a swap
  };
  // Learned words take part in sentences too. Their entries are numbered after those of this dictionary.
  const bool useLearned = learned != nullptr && !learned->nodes_.empty();
  const int own = static_cast<int>(entries_.size());
  auto entryAt = [&](int id) -> const Entry& {
    return id < own ? entries_[static_cast<std::size_t>(id)] : learned->entries_[static_cast<std::size_t>(id - own)];
  };
  auto textAt = [&](int id) { return id < own ? textOf(id) : learned->textOf(id - own); };
  auto codeAt = [&](int id) { return id < own ? codeOf(id) : learned->codeOf(id - own); };
  const Tables learnedTables = useLearned ? learned->tablesFor(units, scheme) : Tables{};
  int learnedBudget = kFuzzyQueryBudget;
  std::vector<std::vector<DpMatch>> from(n);
  auto pruneMatches = [&](const std::vector<Match>& src, std::vector<DpMatch>& dst) {
    dst.clear();
    std::vector<Match> kept;
    for (const Match& m : src) {
      if (!m.incomplete) kept.push_back(m);
      else if (m.endUnit == n) kept.push_back(m);
    }
    std::sort(kept.begin(), kept.end(), [](const Match& a, const Match& b) {
      if (a.endUnit != b.endUnit) return a.endUnit < b.endUnit;
      return a.entry < b.entry;
    });
    for (std::size_t i = 0; i < kept.size();) {
      std::size_t j = i + 1;
      while (j < kept.size() && kept[j].endUnit == kept[i].endUnit) ++j;
      std::vector<DpMatch> group;
      group.reserve(j - i);
      for (std::size_t k = i; k < j; ++k) {
        const Match& m = kept[k];
        const Entry& e = entryAt(m.entry);
        const double count = m.entry < own ? static_cast<double>(e.count) : kLearnedCount * static_cast<double>(e.count);
        DpMatch d;
        d.entry = m.entry;
        d.endUnit = m.endUnit;
        d.fixed = fuzzyPenalty(m.initials, m.swaps);
        d.logp = std::log(count / total) + d.fixed;
        d.guessedSingle = e.sylCount == 1 && (m.initials > 0 || m.swaps > 0);
        group.push_back(d);
      }
      // A learned word that the dictionary has as well: its count grows.
      for (std::size_t k = 0; k < group.size(); ++k) {
        if (group[k].entry < own) continue;
        for (DpMatch& g : group) {
          if (g.entry >= own || textAt(g.entry) != textAt(group[k].entry)) continue;
          g.logp = std::log(std::exp(g.logp) + std::exp(group[k].logp));
          break;
        }
      }
      std::sort(group.begin(), group.end(), [&](const DpMatch& a, const DpMatch& b) {
        if (a.logp != b.logp) return a.logp > b.logp;
        if (entryAt(a.entry).count != entryAt(b.entry).count) return entryAt(a.entry).count > entryAt(b.entry).count;
        return textAt(a.entry) < textAt(b.entry);
      });
      std::unordered_set<std::string> seenText;
      std::size_t taken = 0;
      for (const DpMatch& m : group) {
        if (!seenText.insert(std::string(textAt(m.entry))).second) continue;
        dst.push_back(m);
        if (model != nullptr) {
          DpMatch& d = dst.back();
          if (d.entry < own) d.fixed += std::log(static_cast<double>(readingShare_[static_cast<std::size_t>(d.entry)]));
          d.own = std::exp(d.logp - d.fixed);
          d.word = model->idOf(wordId(textAt(d.entry)));
        }
        if (++taken >= kWordsPerSpan) break;
      }
      i = j;
    }
  };

  std::vector<char> reachable(n + 1, 0);
  reachable[0] = 1;
  std::vector<Match> scratch;
  std::vector<Match> learnedScratch;
  for (std::size_t i = 0; i < n; ++i) {
    if (!reachable[i]) continue;
    if (units[i].kind == UnitKind::Sep) {
      if (i + 1 <= n) reachable[i + 1] = 1;
      continue;
    }
    if (i == 0) scratch = matches;
    else collectFrom(units, i, true, tables, fuzzyBudget, scratch);
    if (useLearned) {
      learned->collectFrom(units, i, true, learnedTables, learnedBudget, learnedScratch);
      for (Match m : learnedScratch) {
        m.entry += own;
        scratch.push_back(m);
      }
    }
    pruneMatches(scratch, from[i]);
    for (const DpMatch& m : from[i]) {
      if (m.endUnit <= n) reachable[m.endUnit] = 1;
    }
  }

  std::vector<char> canReach(n + 1, 0);
  canReach[n] = 1;
  for (std::size_t i = n; i-- > 0;) {
    if (units[i].kind == UnitKind::Sep && canReach[i + 1]) canReach[i] = 1;
    for (const DpMatch& m : from[i]) {
      if (m.endUnit <= n && canReach[m.endUnit]) canReach[i] = 1;
    }
  }

  struct Hyp {
    double score = 0.0;
    int entry = -1;
    int word = -1;    // the last word and the one before it, ids in the language model
    int before = -1;
    int prevPos = -1;
    int prevIndex = -1;
    int entries = 0;
    int guessedSingles = 0;
    int longWords = 0;
    int order = 0;
    std::uint32_t textLen = 0;
    std::uint64_t hash = 0;
  };
  std::vector<std::vector<Hyp>> hyps(n + 1);
  int nextOrder = 1;
  hyps[0].push_back(Hyp{});
  if (model != nullptr) hyps[0].back().word = model->idOf(previousWord);

  auto betterHyp = [](const Hyp& a, const Hyp& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.entries != b.entries) return a.entries < b.entries;
    return a.order < b.order;
  };

  auto walkIds = [&](const Hyp& h) {
    std::vector<int> ids;
    Hyp cur = h;
    while (cur.entry >= 0) {
      ids.push_back(cur.entry);
      if (cur.prevPos < 0 || cur.prevIndex < 0) break;
      const std::vector<Hyp>& prevList = hyps[static_cast<std::size_t>(cur.prevPos)];
      if (static_cast<std::size_t>(cur.prevIndex) >= prevList.size()) break;
      cur = prevList[static_cast<std::size_t>(cur.prevIndex)];
    }
    return ids;
  };

  auto buildText = [&](const Hyp& h) {
    const std::vector<int> ids = walkIds(h);
    std::string text;
    for (int i = static_cast<int>(ids.size()) - 1; i >= 0; --i) {
      text += textAt(ids[static_cast<std::size_t>(i)]);
    }
    return text;
  };

  auto buildCode = [&](const Hyp& h) {
    const std::vector<int> ids = walkIds(h);
    std::string code;
    for (int i = static_cast<int>(ids.size()) - 1; i >= 0; --i) {
      const std::string part = codeAt(ids[static_cast<std::size_t>(i)]);
      if (part.empty()) continue;
      if (!code.empty()) code.push_back(' ');
      code += part;
    }
    return code;
  };

  auto insertSorted = [&](std::vector<Hyp>& list, Hyp h) {
    std::size_t at = list.size();
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (betterHyp(h, list[i])) {
        at = i;
        break;
      }
    }
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), h);
  };

  auto addHyp = [&](std::size_t pos, Hyp h) {
    if (!canReach[pos]) return;
    if (pos == n && h.entries == 1) return;
    auto& list = hyps[pos];
    if (list.size() >= beam) {
      const Hyp& worst = list.back();
      if (h.score < worst.score) return;
      if (h.score == worst.score && h.entries >= worst.entries) return;
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (list[i].textLen != h.textLen || list[i].hash != h.hash) continue;
      if (buildText(list[i]) != buildText(h)) continue;
      if (h.score > list[i].score || (h.score == list[i].score && h.entries < list[i].entries)) {
        h.order = list[i].order;
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        insertSorted(list, h);
      }
      return;
    }
    h.order = nextOrder++;
    insertSorted(list, h);
    if (list.size() > beam) list.pop_back();
  };

  for (std::size_t i = 0; i < n; ++i) {
    if (!canReach[i] || hyps[i].empty()) continue;
    if (units[i].kind == UnitKind::Sep && i > 0) {
      const std::size_t hypCount = hyps[i].size();
      for (std::size_t hi = 0; hi < hypCount; ++hi) addHyp(i + 1, hyps[i][hi]);
    }
    for (const DpMatch& m : from[i]) {
      std::size_t j = m.endUnit;
      if (j > n || !canReach[j]) continue;
      const Entry& e = entryAt(m.entry);
      const std::size_t hypCount = hyps[i].size();
      for (std::size_t hi = 0; hi < hypCount; ++hi) {
        const Hyp prev = hyps[i][hi];
        Hyp nh;
        double add = m.logp;
        if (model != nullptr) {
          add = m.fixed + std::log(model->probability(prev.before, prev.word, m.word, m.own));
        }
        nh.score = prev.score + add;
        nh.entry = m.entry;
        nh.word = m.word;
        nh.before = prev.word;
        nh.prevPos = static_cast<int>(i);
        nh.prevIndex = static_cast<int>(hi);
        nh.entries = prev.entries + 1;
        nh.guessedSingles = prev.guessedSingles + (m.guessedSingle ? 1 : 0);
        nh.longWords = prev.longWords + (e.sylCount >= 2 ? 1 : 0);
        nh.textLen = prev.textLen + static_cast<std::uint32_t>(e.textLen);
        nh.hash = extendHash(prev.hash, textAt(m.entry));
        addHyp(j, nh);
      }
    }
  }

  std::size_t sentences = 0;
  for (const Hyp& h : hyps[n]) {
    if (h.entries < 2) continue;
    // Single characters guessed from initials only make sense between real words ("qqqq" is no sentence).
    if (h.guessedSingles > h.longWords) continue;
    ChineseHit hit;
    hit.text = buildText(h);
    if (hit.text.empty()) continue;
    hit.code = buildCode(h);
    hit.count = 0;
    hit.consumed = inputSize;
    hit.kind = ZhKind::Sentence;
    hit.pathScore = h.score;
    out.push_back(std::move(hit));
    if (++sentences >= maxSentences) break;
  }

  std::sort(out.begin(), out.end(), [](const ChineseHit& a, const ChineseHit& b) {
    if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
    if (a.pathScore != b.pathScore) return a.pathScore > b.pathScore;
    if (a.consumed != b.consumed) return a.consumed > b.consumed;
    if (a.count != b.count) return a.count > b.count;
    return a.text < b.text;
  });
}

}  // namespace detail
}  // namespace mk
