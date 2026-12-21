#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mk {
namespace detail {

// How much more often two words stand next to each other than chance would have it.
// Words are ids of PinyinDict::wordId.
class Bigrams {
 public:
  bool empty() const { return keys_.empty(); }

  // `keys` sorted, without duplicates; one weight each, in tenths.
  void assign(std::vector<std::uint64_t> keys, std::vector<std::uint16_t> weights) {
    keys_ = std::move(keys);
    weights_ = std::move(weights);
  }

  static std::uint64_t keyOf(int first, int second) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(first)) << 32) | static_cast<std::uint32_t>(second);
  }

  // The word's own probability is multiplied by this. 1 if there is no known word before it.
  double factor(int first, int second) const {
    if (first < 0 || keys_.empty()) return 1.0;
    const auto begin = std::lower_bound(keys_.begin(), keys_.end(), keyOf(first, 0));
    if (begin == keys_.end() || (*begin >> 32) != static_cast<std::uint32_t>(first)) return 1.0;
    if (second < 0) return kOther;
    const std::uint64_t key = keyOf(first, second);
    const auto it = std::lower_bound(begin, keys_.end(), key);
    if (it == keys_.end() || *it != key) return kOther;
    return kOther + kShare * static_cast<double>(weights_[static_cast<std::size_t>(it - keys_.begin())]) / 10.0;
  }

 private:
#ifdef MK_TUNE
 public:
  static inline double kShare = 0.3, kOther = 0.7;
#else
  static constexpr double kShare = 0.3;
  static constexpr double kOther = 0.7;
#endif
  std::vector<std::uint64_t> keys_;
  std::vector<std::uint16_t> weights_;
};

}  // namespace detail
}  // namespace mk
