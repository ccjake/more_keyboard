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
};

class GermanDict {
 public:
  struct Entry {
    std::string word;
    std::uint64_t count = 0;
  };

  void ingest(std::vector<Entry> extra);
  void rebuild();
  std::uint64_t total() const { return total_; }
  bool empty() const { return entries_.empty(); }

  void query(const std::vector<Unit>& units, std::size_t limit,
             std::vector<GermanHit>& out) const;

  const std::vector<Entry>& entries() const { return entries_; }
  void collectKeys(std::vector<std::string>& keys) const;

 private:
  struct Node {
    std::uint32_t edgeOff = 0;
    std::uint32_t wordOff = 0;
    std::uint64_t maxCount = 0;
    std::uint32_t edgeCount = 0;
    std::uint32_t wordCount = 0;
  };

  struct Edge {
    std::uint32_t letter = 0;
    std::uint32_t child = 0;
  };

  void topWords(int node, std::size_t k, std::vector<int>& out) const;

  std::vector<Entry> entries_;
  std::vector<Node> nodes_;
  std::vector<Edge> edges_;
  std::vector<int> words_;
  std::uint64_t total_ = 0;
};

bool parseGermanWord(std::string_view word, std::vector<std::uint32_t>& letters);
std::string germanLower(std::string_view word);

}  // namespace detail
}  // namespace mk
