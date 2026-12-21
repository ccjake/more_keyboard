#pragma once

#include "utf8.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
namespace detail {

enum class ZhKind { Exact, Sentence, Completion, Fuzzy, Partial };

struct ChineseHit {
  std::string text;
  std::string code;
  std::uint64_t count = 0;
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

  void ingest(std::vector<Incoming> extra);
  void rebuild();
  std::uint64_t total() const { return total_; }
  bool empty() const { return entries_.empty(); }

  void query(const std::vector<Unit>& units, std::size_t inputSize, std::size_t limit,
             std::vector<ChineseHit>& out) const;

  static bool parseSyllables(std::string_view field, std::vector<std::string>& out);

  std::string codeOf(int entry) const;
  void collectKeys(std::vector<std::string>& keys) const;

 private:
  struct Entry {
    std::string text;
    std::uint32_t sylOff = 0;
    std::uint64_t count = 0;
    std::uint16_t sylCount = 0;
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

  int childOf(int node, std::uint16_t syl) const;
  void collectFrom(const std::vector<Unit>& units, std::size_t start, bool allowIncomplete,
                   const std::vector<std::vector<SylMatch>>& complete,
                   const std::vector<std::vector<SylMatch>>& swapped,
                   const std::vector<std::vector<std::uint16_t>>& prefixes,
                   const std::vector<char>& suffixClean, int& fuzzyBudget, std::vector<Match>& out) const;
  std::size_t consumedBytes(const std::vector<Unit>& units, std::size_t endUnit,
                            std::size_t inputSize) const;
  std::vector<Entry> entries_;
  std::vector<std::uint16_t> entrySyls_;
  std::vector<std::string> syllables_;
  std::vector<std::uint8_t> sylLetters_;
  std::vector<std::uint8_t> sylLen_;
  std::vector<std::uint32_t> sylOff_;
  std::vector<Node> nodes_;
  std::vector<Edge> edges_;
  std::vector<int> words_;
  std::uint64_t total_ = 0;
};

}  // namespace detail
}  // namespace mk
