#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
namespace detail {

// How likely a Chinese word is after the one or two words before it. The file is
// made by tools/build_lm.py, which describes its format.
class LanguageModel {
 public:
  // False and unchanged if the file is damaged. `wordId` gives the caller's number
  // of a text, below `count`, or -1; idOf() goes from that number to the model's.
  bool load(std::istream& in, std::size_t count, const std::function<int(std::string_view)>& wordId,
            std::string* error);
  void clear() { *this = LanguageModel(); }
  bool empty() const { return starts_.empty(); }

  int idOf(int wordId) const {
    return wordId < 0 || static_cast<std::size_t>(wordId) >= ids_.size() ? -1 : ids_[static_cast<std::size_t>(wordId)];
  }

  // Ids of this model, -1: none or unknown. `own` is the probability of the word
  // by itself (for its reading), which the file does not have.
  double probability(int before2, int before, int word, double own) const;

 private:
  static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
  std::size_t find(const std::vector<std::uint8_t>& words, std::size_t begin, std::size_t end, int word) const;

  std::vector<std::int32_t> ids_;
  std::vector<std::uint8_t> backoff_;
  std::vector<std::uint32_t> starts_;
  std::vector<std::uint8_t> second_;  // three bytes each
  std::vector<std::uint8_t> secondProb_;
  std::vector<std::uint32_t> contexts_;  // pairs that have triples
  std::vector<std::uint8_t> contextBackoff_;
  std::vector<std::uint32_t> contextStarts_;
  std::vector<std::uint8_t> third_;
  std::vector<std::uint8_t> thirdProb_;
};

}  // namespace detail
}  // namespace mk
