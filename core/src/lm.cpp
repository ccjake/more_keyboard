#include "lm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace mk {
namespace detail {
namespace {

// Words that the model does not know are rarer than their count says.
constexpr double kUnknown = 0.1;
constexpr std::uint32_t kMaxWords = 1u << 24;
constexpr std::uint32_t kMaxItems = 50'000'000;

double decode(std::uint8_t q) {
  static const std::array<double, 256> table = [] {
    std::array<double, 256> t{};
    for (std::size_t i = 0; i < t.size(); ++i) t[i] = std::pow(10.0, -static_cast<double>(i) / 32.0);
    return t;
  }();
  return table[q];
}

// Grows as the data arrives: a damaged size does not take all the memory.
bool readBytes(std::istream& in, std::size_t size, std::vector<std::uint8_t>& out) {
  constexpr std::size_t kStep = std::size_t{1} << 24;
  out.clear();
  if (size <= kStep) out.reserve(size);
  while (out.size() < size) {
    const std::size_t at = out.size();
    const std::size_t step = std::min(kStep, size - at);
    if (at != 0 && out.capacity() < size) out.reserve(size);
    out.resize(at + step);
    in.read(reinterpret_cast<char*>(out.data() + at), static_cast<std::streamsize>(step));
    if (in.gcount() != static_cast<std::streamsize>(step)) return false;
  }
  return true;
}

std::uint32_t u32At(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
         static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

int u24At(const std::vector<std::uint8_t>& v, std::size_t i) {
  const std::uint8_t* p = v.data() + 3 * i;
  return p[0] | p[1] << 8 | p[2] << 16;
}

bool readU32(std::istream& in, std::size_t count, std::vector<std::uint32_t>& out) {
  std::vector<std::uint8_t> bytes;
  if (!readBytes(in, 4 * count, bytes)) return false;
  out.resize(count);
  for (std::size_t i = 0; i < count; ++i) out[i] = u32At(bytes.data() + 4 * i);
  return true;
}

// Starts at 0, never goes back and ends at `end`.
bool validStarts(const std::vector<std::uint32_t>& starts, std::uint32_t end) {
  return !starts.empty() && starts.front() == 0 && starts.back() == end &&
         std::is_sorted(starts.begin(), starts.end());
}

}  // namespace

bool LanguageModel::load(std::istream& in, std::size_t count, const std::function<int(std::string_view)>& wordId,
                         std::string* error) {
  auto fail = [&](const char* text) {
    if (error != nullptr) *error = text;
    return false;
  };
  std::vector<std::uint8_t> head;
  if (!readBytes(in, 28, head) || std::memcmp(head.data(), "MKLM0001", 8) != 0) return fail("not a language model");
  const std::uint32_t words = u32At(head.data() + 8);
  const std::uint32_t pairs = u32At(head.data() + 12);
  const std::uint32_t contexts = u32At(head.data() + 16);
  const std::uint32_t triples = u32At(head.data() + 20);
  const std::uint32_t textBytes = u32At(head.data() + 24);
  if (words >= kMaxWords || pairs > kMaxItems || contexts > pairs || triples > kMaxItems || textBytes > kMaxItems) {
    return fail("damaged sizes");
  }

  LanguageModel next;
  std::vector<std::uint8_t> text;
  if (!readBytes(in, textBytes, text) || !readBytes(in, words, next.backoff_) ||
      !readU32(in, std::size_t{words} + 1, next.starts_) || !readBytes(in, std::size_t{pairs} * 3, next.second_) ||
      !readBytes(in, pairs, next.secondProb_) || !readU32(in, contexts, next.contexts_) ||
      !readBytes(in, contexts, next.contextBackoff_) || !readU32(in, std::size_t{contexts} + 1, next.contextStarts_) ||
      !readBytes(in, std::size_t{triples} * 3, next.third_) || !readBytes(in, triples, next.thirdProb_)) {
    return fail("the file is too short");
  }
  if (!validStarts(next.starts_, pairs) || !validStarts(next.contextStarts_, triples) ||
      !std::is_sorted(next.contexts_.begin(), next.contexts_.end())) {
    return fail("damaged index");
  }

  next.ids_.assign(count, -1);
  const std::string_view all(reinterpret_cast<const char*>(text.data()), text.size());
  std::size_t at = 0;
  for (std::uint32_t i = 0; i < words; ++i) {
    const std::size_t end = all.find('\n', at);
    if (end == std::string_view::npos) return fail("damaged words");
    const int id = wordId(all.substr(at, end - at));
    if (id >= 0 && static_cast<std::size_t>(id) < count) next.ids_[static_cast<std::size_t>(id)] = static_cast<int>(i);
    at = end + 1;
  }
  *this = std::move(next);
  return true;
}

std::size_t LanguageModel::find(const std::vector<std::uint8_t>& words, std::size_t begin, std::size_t end,
                                int word) const {
  while (begin < end) {
    const std::size_t mid = begin + (end - begin) / 2;
    const int here = u24At(words, mid);
    if (here == word) return mid;
    if (here < word) begin = mid + 1;
    else end = mid;
  }
  return kNone;
}

double LanguageModel::probability(int before2, int before, int word, double own) const {
  const double alone = word < 0 ? own * kUnknown : own;
  if (before < 0) return alone;
  double backoff = 1.0;
  if (before2 >= 0) {
    const std::size_t pair = find(second_, starts_[static_cast<std::size_t>(before2)],
                                  starts_[static_cast<std::size_t>(before2) + 1], before);
    if (pair != kNone) {
      const auto it = std::lower_bound(contexts_.begin(), contexts_.end(), static_cast<std::uint32_t>(pair));
      if (it != contexts_.end() && *it == pair) {
        const std::size_t context = static_cast<std::size_t>(it - contexts_.begin());
        if (word >= 0) {
          const std::size_t triple = find(third_, contextStarts_[context], contextStarts_[context + 1], word);
          if (triple != kNone) return decode(thirdProb_[triple]);
        }
        backoff = decode(contextBackoff_[context]);
      }
    }
  }
  if (word >= 0) {
    const std::size_t pair = find(second_, starts_[static_cast<std::size_t>(before)],
                                  starts_[static_cast<std::size_t>(before) + 1], word);
    if (pair != kNone) return backoff * decode(secondProb_[pair]);
  }
  return backoff * decode(backoff_[static_cast<std::size_t>(before)]) * alone;
}

}  // namespace detail
}  // namespace mk
