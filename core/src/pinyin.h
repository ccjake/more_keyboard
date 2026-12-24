#pragma once

#include "lm.h"
#include "mk/engine.h"
#include "utf8.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mk {
namespace detail {

enum class ZhKind { Exact, Sentence, Completion, Fuzzy, Partial };

struct ChineseHit {
  std::string text;
  std::string code;
  std::uint64_t count = 0;
  double prob = 0.0;  // of a word, after the previous word if that is known
  std::size_t consumed = 0;
  ZhKind kind = ZhKind::Exact;
  double pathScore = 0.0;
};

class PinyinDict {
 public:
  struct Incoming {
    std::string text;
    std::vector<std::string> syllables;
    std::uint64_t count = 0;
  };

  // Adds one word; rebuild() merges the same word given twice.
  void add(std::string_view text, const std::vector<std::string>& syllables, std::uint64_t count);
  void ingest(const std::vector<Incoming>& extra);
  void rebuild();
  std::uint64_t total() const { return total_; }
  bool empty() const { return entries_.empty(); }

  void query(const std::vector<Unit>& units, std::size_t inputSize, std::size_t limit,
             std::vector<ChineseHit>& out, const LanguageModel* model = nullptr,
             int previousWord = -1, const PinyinDict* learned = nullptr,
             PinyinScheme scheme = PinyinScheme::Full) const;
  // Only words, no sentences.
  void queryWords(const std::vector<Unit>& units, std::size_t inputSize, std::vector<ChineseHit>& out,
                  PinyinScheme scheme = PinyinScheme::Full) const;

  static bool parseSyllables(std::string_view field, std::vector<std::string>& out);

  std::string codeOf(int entry) const;
  void collectKeys(std::vector<std::string>& keys) const;
  // Representative entry index of this text, or -1. Same text shares one id.
  int wordId(std::string_view text) const;
  std::size_t entryCount() const { return entries_.size(); }
  std::string_view textOf(int entry) const;

 private:
  struct Entry {
    std::uint32_t textOff = 0;
    std::uint32_t count = 0;
    std::uint32_t sylOff = 0;
    std::uint16_t sylCount = 0;
    std::uint16_t textLen = 0;
  };

  // Nodes are stored breadth first, so the edges and words of a node end where
  // those of the next node start, and edge i leads to node i + 1.
  struct NodeStart {
    std::uint32_t edgeOff = 0;
    std::uint32_t wordOff = 0;
  };

  struct Node {
    std::uint32_t edgeOff = 0;
    std::uint32_t wordOff = 0;
    std::uint32_t edgeCount = 0;
    std::uint32_t wordCount = 0;
  };

  struct Edge {
    std::uint16_t syl = 0;
    std::uint32_t child = 0;
  };

  Node nodeAt(std::size_t i) const {
    const NodeStart& a = nodes_[i];
    const NodeStart& b = nodes_[i + 1];
    return Node{a.edgeOff, a.wordOff, b.edgeOff - a.edgeOff, b.wordOff - a.wordOff};
  }
  Edge edgeAt(std::uint32_t i) const { return Edge{edges_[i], i + 1}; }

  struct SylMatch {
    std::uint16_t id = 0;
    std::uint32_t end = 0;
  };

  struct Match {
    int entry = 0;
    std::size_t endUnit = 0;
    bool incomplete = false;
    int initials = 0;
    int swaps = 0;
  };

  // Which syllables fit at each position of the input.
  struct Tables {
    std::vector<std::vector<SylMatch>> complete;
    std::vector<std::vector<SylMatch>> swapped;
    std::vector<std::vector<std::uint16_t>> prefixes;
    std::vector<char> suffixClean;
    bool guesses = true;  // initials and swapped letters
  };
  Tables tablesFor(const std::vector<Unit>& units, PinyinScheme scheme) const;
  Tables shuangpinTables(const std::vector<Unit>& units) const;
  void addWords(const std::vector<Unit>& units, std::size_t inputSize, const std::vector<Match>& matches,
                std::vector<ChineseHit>& out, const LanguageModel* model = nullptr, int previousWord = -1) const;
  int childOf(int node, std::uint16_t syl) const;
  void buildTextIndex();
  void collectFrom(const std::vector<Unit>& units, std::size_t start, bool allowIncomplete,
                   const Tables& tables, int& fuzzyBudget, std::vector<Match>& out) const;
  std::size_t consumedBytes(const std::vector<Unit>& units, std::size_t endUnit,
                            std::size_t inputSize) const;
  std::vector<Entry> entries_;
  std::string texts_;
  std::vector<std::uint32_t> textIndex_;  // one entry per distinct text, sorted by text
  std::vector<float> readingShare_;  // how often the text is read as in this entry
  std::vector<std::uint16_t> entrySyls_;
  std::vector<std::string> syllables_;
  std::unordered_map<std::string, std::uint16_t> sylIds_;
  std::vector<std::uint8_t> sylLetters_;
  std::vector<std::uint8_t> sylLen_;
  std::vector<std::uint32_t> sylOff_;
  std::vector<std::array<char, 2>> sylKeys_;  // in double pinyin
  std::vector<NodeStart> nodes_;  // one more than there are nodes
  std::vector<std::uint16_t> edges_;  // syllable ids
  std::vector<int> words_;
  std::uint64_t total_ = 0;
};

}  // namespace detail
}  // namespace mk
