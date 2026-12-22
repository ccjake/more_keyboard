#pragma once

#include "utf8.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
namespace detail {

struct GermanHit {
  std::string text;
  std::string code;
  std::uint64_t count = 0;
  bool exact = false;
  bool skipped = false;  // found only by leaving out an apostrophe
};

class GermanDict {
 public:
  struct Incoming {
    std::string word;
    std::uint64_t count = 0;
  };

  struct Entry {
    std::uint32_t textOff = 0;
    std::uint32_t count = 0;
    std::uint16_t textLen = 0;
  };

  void ingest(std::vector<Incoming> extra);
  void rebuild();
  std::uint64_t total() const { return total_; }
  bool empty() const { return entries_.empty(); }

  // apostrophes: '\'' in a word matches a Sep unit, and may also be skipped.
  void query(const std::vector<Unit>& units, std::size_t limit, std::vector<GermanHit>& out,
             bool apostrophes = false) const;
  // Exact text, by walking the trie.
  bool contains(std::string_view word) const;
  // How often the word is used, in any capitalisation. 0: not in the dictionary.
  std::uint64_t countOf(std::string_view word) const;

  const std::vector<Entry>& entries() const { return entries_; }
  void collectKeys(std::vector<std::string>& keys) const;

 private:
  // Breadth first, like PinyinDict: a node ends where the next one starts, and
  // edge i leads to node i + 1.
  struct NodeStart {
    std::uint32_t edgeOff = 0;
    std::uint32_t wordOff = 0;
    std::uint32_t maxCount = 0;
  };

  struct Node {
    std::uint32_t edgeOff = 0;
    std::uint32_t wordOff = 0;
    std::uint32_t maxCount = 0;
    std::uint32_t edgeCount = 0;
    std::uint32_t wordCount = 0;
  };

  struct Edge {
    std::uint32_t letter = 0;
    std::uint32_t child = 0;
  };

  Node nodeAt(std::size_t i) const {
    const NodeStart& a = nodes_[i];
    const NodeStart& b = nodes_[i + 1];
    return Node{a.edgeOff, a.wordOff, a.maxCount, b.edgeOff - a.edgeOff, b.wordOff - a.wordOff};
  }
  Edge edgeAt(std::uint32_t i) const { return Edge{edges_[i], i + 1}; }

  void topWords(int node, std::size_t k, std::vector<int>& out) const;
  std::string_view wordAt(const Entry& e) const;
  int nodeOf(std::string_view word) const;  // -1: no word starts like this

  std::vector<Entry> entries_;
  std::string texts_;
  std::vector<NodeStart> nodes_;  // one more than there are nodes
  std::vector<std::uint32_t> edges_;  // letters
  std::vector<int> words_;
  std::uint64_t total_ = 0;
};

bool parseGermanWord(std::string_view word, std::vector<std::uint32_t>& letters);
std::string germanLower(std::string_view word);

}  // namespace detail
}  // namespace mk
