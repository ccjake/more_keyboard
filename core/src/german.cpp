#include "german.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mk {
namespace detail {
namespace {

constexpr std::size_t kTopKeep = 24;
constexpr std::uint32_t kAe = 26;
constexpr std::uint32_t kOe = 27;
constexpr std::uint32_t kUe = 28;
constexpr std::uint32_t kSs = 29;
constexpr std::uint32_t kOtherBase = 1000;

bool decodeDictLetter(std::string_view word, std::size_t& i, std::uint32_t& key) {
  unsigned char c = static_cast<unsigned char>(word[i]);
  if (c < 0x80) {
    if (isAsciiLetter(c)) {
      key = static_cast<std::uint32_t>(asciiLower(c) - 'a');
      ++i;
      return true;
    }
    key = kOtherBase + c;
    ++i;
    return true;
  }
  int len = utf8SeqLen(c);
  if (len >= 2 && validUtf8Tail(word, i, len) && len == 2 && c == 0xC3) {
    unsigned char c1 = static_cast<unsigned char>(word[i + 1]);
    if (c1 == 0xA4 || c1 == 0x84) {
      key = kAe;
      i += 2;
      return true;
    }
    if (c1 == 0xB6 || c1 == 0x96) {
      key = kOe;
      i += 2;
      return true;
    }
    if (c1 == 0xBC || c1 == 0x9C) {
      key = kUe;
      i += 2;
      return true;
    }
    if (c1 == 0x9F) {
      key = kSs;
      i += 2;
      return true;
    }
  }
  if (len >= 2 && validUtf8Tail(word, i, len)) {
    std::uint32_t cp = 0;
    if (len == 2) {
      cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(word[i + 1]) & 0x3F);
    } else if (len == 3) {
      cp = ((c & 0x0F) << 12) |
           ((static_cast<unsigned char>(word[i + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(word[i + 2]) & 0x3F);
    } else {
      cp = ((c & 0x07) << 18) |
           ((static_cast<unsigned char>(word[i + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(word[i + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(word[i + 3]) & 0x3F);
    }
    key = kOtherBase + cp;
    i += static_cast<std::size_t>(len);
    return true;
  }
  key = kOtherBase + c;
  ++i;
  return true;
}

bool inputHasOnlyGermanUnits(const std::vector<Unit>& units, bool apostrophes) {
  for (const Unit& u : units) {
    if (u.kind == UnitKind::Other) return false;
    if (u.kind == UnitKind::Sep && !apostrophes) return false;
  }
  return true;
}

constexpr std::uint32_t kApos = kOtherBase + static_cast<std::uint32_t>('\'');

void letterMatches(std::uint32_t letter, const std::vector<Unit>& units, std::size_t pos,
                   int& full1, int& full2, bool& partial) {
  full1 = 0;
  full2 = 0;
  partial = false;
  if (pos >= units.size()) return;
  const Unit& u = units[pos];
  auto isLetter = [&](char ch) {
    return u.kind == UnitKind::Letter && u.letter == ch;
  };
  auto nextIs = [&](char ch) {
    return pos + 1 < units.size() && units[pos + 1].kind == UnitKind::Letter &&
           units[pos + 1].letter == ch;
  };

  if (letter < 26) {
    if (isLetter(static_cast<char>('a' + letter))) full1 = 1;
    return;
  }
  if (letter == kAe || letter == kOe || letter == kUe) {
    UnitKind want = letter == kAe ? UnitKind::UmlA : (letter == kOe ? UnitKind::UmlO : UnitKind::UmlU);
    char base = letter == kAe ? 'a' : (letter == kOe ? 'o' : 'u');
    if (u.kind == want) {
      full1 = 1;
      return;
    }
    if (isLetter(base)) {
      full1 = 1;
      if (nextIs('e')) full2 = 2;
      else if (pos + 1 == units.size()) partial = true;
    }
    return;
  }
  if (letter == kSs) {
    if (u.kind == UnitKind::SharpS) {
      full1 = 1;
      return;
    }
    if (isLetter('s')) {
      if (nextIs('s')) full2 = 2;
      else if (pos + 1 == units.size()) partial = true;
    }
  }
}

bool otherLetterMatches(std::uint32_t letter, const Unit& u) {
  if (letter < kOtherBase) return false;
  std::uint32_t cp = letter - kOtherBase;
  if (cp < 128) {
    if (u.kind == UnitKind::Letter && static_cast<unsigned char>(u.letter) == cp) return true;
  }
  return false;
}

struct RankedWord {
  int id = 0;
  std::uint64_t count = 0;
  std::string_view text;
};

bool betterWord(const RankedWord& a, const RankedWord& b) {
  if (a.count != b.count) return a.count > b.count;
  return a.text < b.text;
}

}  // namespace

bool parseGermanWord(std::string_view word, std::vector<std::uint32_t>& letters) {
  letters.clear();
  if (word.empty()) return false;
  std::size_t i = 0;
  while (i < word.size()) {
    std::uint32_t key = 0;
    if (!decodeDictLetter(word, i, key)) return false;
    letters.push_back(key);
  }
  return !letters.empty();
}

std::string germanLower(std::string_view word) {
  std::string out;
  out.reserve(word.size());
  std::size_t i = 0;
  while (i < word.size()) {
    unsigned char c = static_cast<unsigned char>(word[i]);
    if (c < 0x80) {
      out.push_back(asciiLower(c));
      ++i;
      continue;
    }
    if (c == 0xC3 && i + 1 < word.size()) {
      unsigned char c1 = static_cast<unsigned char>(word[i + 1]);
      if (c1 == 0x84) {
        out.append("\xC3\xA4");
        i += 2;
        continue;
      }
      if (c1 == 0x96) {
        out.append("\xC3\xB6");
        i += 2;
        continue;
      }
      if (c1 == 0x9C) {
        out.append("\xC3\xBC");
        i += 2;
        continue;
      }
    }
    int len = utf8SeqLen(c);
    if (len >= 2 && validUtf8Tail(word, i, len)) {
      out.append(word.substr(i, static_cast<std::size_t>(len)));
      i += static_cast<std::size_t>(len);
      continue;
    }
    out.push_back(static_cast<char>(c));
    ++i;
  }
  return out;
}

std::string_view GermanDict::wordAt(const Entry& e) const {
  if (e.textLen == 0 || e.textOff > texts_.size() || e.textLen > texts_.size() - e.textOff) return {};
  return std::string_view(texts_.data() + e.textOff, e.textLen);
}

void GermanDict::collectKeys(std::vector<std::string>& keys) const {
  keys.clear();
  keys.reserve(entries_.size());
  for (const Entry& e : entries_) {
    const std::string_view word = wordAt(e);
    keys.push_back(germanLower(word) + '\t' + std::string(word));
  }
}

void GermanDict::ingest(std::vector<Incoming> extra) {
  std::unordered_map<std::string, int> index;
  index.reserve(entries_.size() + extra.size());
  for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
    index.emplace(std::string(wordAt(entries_[static_cast<std::size_t>(i)])), i);
  }
  for (Incoming& e : extra) {
    const std::uint64_t count = e.count;
    auto it = index.find(e.word);
    if (it != index.end()) {
      Entry& dst = entries_[static_cast<std::size_t>(it->second)];
      const std::uint64_t sum = static_cast<std::uint64_t>(dst.count) + count;
      dst.count = sum > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(sum);
    } else {
      Entry stored;
      stored.textOff = static_cast<std::uint32_t>(texts_.size());
      const std::size_t len = e.word.size() > 65535 ? 65535 : e.word.size();
      stored.textLen = static_cast<std::uint16_t>(len);
      texts_.append(e.word.data(), len);
      stored.count = count > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(count);
      index.emplace(e.word, static_cast<int>(entries_.size()));
      entries_.push_back(stored);
    }
    if (total_ > UINT64_MAX - count) total_ = UINT64_MAX;
    else total_ += count;
  }
  std::unordered_map<std::string, int>().swap(index);
}

void GermanDict::rebuild() {
  nodes_.clear();
  edges_.clear();
  words_.clear();
  if (entries_.empty()) return;

  std::vector<std::uint32_t> flat;
  std::vector<std::uint32_t> off(entries_.size() + 1, 0);
  std::vector<int> order;
  order.reserve(entries_.size());
  std::vector<std::uint32_t> letters;
  for (int id = 0; id < static_cast<int>(entries_.size()); ++id) {
    if (!parseGermanWord(wordAt(entries_[static_cast<std::size_t>(id)]), letters)) {
      off[static_cast<std::size_t>(id) + 1] = static_cast<std::uint32_t>(flat.size());
      continue;
    }
    flat.insert(flat.end(), letters.begin(), letters.end());
    off[static_cast<std::size_t>(id) + 1] = static_cast<std::uint32_t>(flat.size());
    order.push_back(id);
  }

  auto keyLess = [&](int a, int b) {
    std::uint32_t a0 = off[static_cast<std::size_t>(a)];
    std::uint32_t a1 = off[static_cast<std::size_t>(a) + 1];
    std::uint32_t b0 = off[static_cast<std::size_t>(b)];
    std::uint32_t b1 = off[static_cast<std::size_t>(b) + 1];
    std::uint32_t n = std::min(a1 - a0, b1 - b0);
    for (std::uint32_t i = 0; i < n; ++i) {
      if (flat[a0 + i] != flat[b0 + i]) return flat[a0 + i] < flat[b0 + i];
    }
    if (a1 - a0 != b1 - b0) return a1 - a0 < b1 - b0;
    return a < b;
  };
  std::sort(order.begin(), order.end(), keyLess);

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
      int id = order[static_cast<std::size_t>(i)];
      std::uint32_t len = off[static_cast<std::size_t>(id) + 1] - off[static_cast<std::size_t>(id)];
      if (static_cast<int>(len) == fr.depth) {
        words_.push_back(id);
        ++i;
        continue;
      }
      std::uint32_t letter = flat[off[static_cast<std::size_t>(id)] + static_cast<std::uint32_t>(fr.depth)];
      int j = i + 1;
      while (j < fr.end) {
        int id2 = order[static_cast<std::size_t>(j)];
        std::uint32_t len2 = off[static_cast<std::size_t>(id2) + 1] - off[static_cast<std::size_t>(id2)];
        if (static_cast<int>(len2) <= fr.depth) break;
        std::uint32_t letter2 =
            flat[off[static_cast<std::size_t>(id2)] + static_cast<std::uint32_t>(fr.depth)];
        if (letter2 != letter) break;
        ++j;
      }
      int child = static_cast<int>(nodes_.size());
      nodes_.push_back(NodeStart{});
      edges_.push_back(letter);
      queue.push_back(Frame{child, i, j, fr.depth + 1});
      i = j;
    }
    nodes_[static_cast<std::size_t>(fr.node)] = NodeStart{edgeOff, wordOff, 0};
  }
  nodes_.push_back(NodeStart{static_cast<std::uint32_t>(edges_.size()), static_cast<std::uint32_t>(words_.size()), 0});

  for (int n = static_cast<int>(nodes_.size()) - 2; n >= 0; --n) {
    const Node node = nodeAt(static_cast<std::size_t>(n));
    std::uint32_t mx = 0;
    for (std::uint32_t w = 0; w < node.wordCount; ++w) {
      mx = std::max(mx, entries_[static_cast<std::size_t>(words_[node.wordOff + w])].count);
    }
    for (std::uint32_t e = 0; e < node.edgeCount; ++e) mx = std::max(mx, nodes_[node.edgeOff + e + 1].maxCount);
    nodes_[static_cast<std::size_t>(n)].maxCount = mx;
  }

  std::vector<std::uint32_t>().swap(flat);
  std::vector<std::uint32_t>().swap(off);
  std::vector<int>().swap(order);
  std::vector<Frame>().swap(queue);
  nodes_.shrink_to_fit();
  edges_.shrink_to_fit();
  words_.shrink_to_fit();
  entries_.shrink_to_fit();
  texts_.shrink_to_fit();
}

void GermanDict::topWords(int node, std::size_t k, std::vector<int>& out) const {
  out.clear();
  if (k == 0 || nodes_.empty()) return;
  struct Item {
    std::uint64_t maxCount;
    int node;
  };
  auto nodeCmp = [](const Item& a, const Item& b) { return a.maxCount < b.maxCount; };
  std::priority_queue<Item, std::vector<Item>, decltype(nodeCmp)> pq(nodeCmp);
  pq.push(Item{nodes_[static_cast<std::size_t>(node)].maxCount, node});

  auto worseFirst = [](const RankedWord& a, const RankedWord& b) { return betterWord(a, b); };
  std::priority_queue<RankedWord, std::vector<RankedWord>, decltype(worseFirst)> best(worseFirst);

  auto consider = [&](int id) {
    const Entry& e = entries_[static_cast<std::size_t>(id)];
    RankedWord word{id, e.count, wordAt(e)};
    if (best.size() < k) {
      best.push(word);
      return;
    }
    if (betterWord(word, best.top())) {
      best.pop();
      best.push(word);
    }
  };

  while (!pq.empty()) {
    Item cur = pq.top();
    if (best.size() >= k && cur.maxCount < best.top().count) break;
    pq.pop();
    const Node n = nodeAt(static_cast<std::size_t>(cur.node));
    for (std::uint32_t w = 0; w < n.wordCount; ++w) {
      int id = words_[n.wordOff + w];
      if (best.size() >= k && entries_[static_cast<std::size_t>(id)].count < best.top().count) {
        continue;
      }
      consider(id);
    }
    for (std::uint32_t e = 0; e < n.edgeCount; ++e) {
      int ch = static_cast<int>(edgeAt(n.edgeOff + e).child);
      std::uint64_t mx = nodes_[static_cast<std::size_t>(ch)].maxCount;
      if (best.size() >= k && mx < best.top().count) continue;
      pq.push(Item{mx, ch});
    }
  }

  std::vector<RankedWord> cand;
  cand.reserve(best.size());
  while (!best.empty()) {
    cand.push_back(best.top());
    best.pop();
  }
  std::sort(cand.begin(), cand.end(), betterWord);
  out.reserve(cand.size());
  for (const RankedWord& w : cand) out.push_back(w.id);
}

void GermanDict::query(const std::vector<Unit>& units, std::size_t limit, std::vector<GermanHit>& out,
                       bool apostrophes) const {
  out.clear();
  if (nodes_.empty() || units.empty() || !inputHasOnlyGermanUnits(units, apostrophes)) return;

  struct State {
    int node;
    std::size_t pos;
    bool skipped;
  };
  std::vector<State> queue;
  queue.push_back(State{0, 0, false});
  std::unordered_set<std::uint64_t> seen;
  auto mark = [&](int node, std::size_t pos, bool skipped) -> bool {
    std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(node)) << 33) |
                        (static_cast<std::uint64_t>(skipped ? 1 : 0) << 32) | static_cast<std::uint64_t>(pos);
    return seen.insert(key).second;
  };
  mark(0, 0, false);

  struct NodeHit {
    int node;
    bool skipped;
  };
  std::vector<NodeHit> exactNodes;
  std::vector<NodeHit> completeNodes;
  std::vector<NodeHit> partialNodes;

  auto trySkipApos = [&](const State& st, const Node& node) {
    if (!apostrophes) return;
    for (std::uint32_t ei = 0; ei < node.edgeCount; ++ei) {
      const Edge edge = edgeAt(node.edgeOff + ei);
      if (edge.letter != kApos) continue;
      int child = static_cast<int>(edge.child);
      if (mark(child, st.pos, true)) queue.push_back(State{child, st.pos, true});
    }
  };

  for (std::size_t qi = 0; qi < queue.size(); ++qi) {
    State st = queue[qi];
    const Node node = nodeAt(static_cast<std::size_t>(st.node));
    if (st.pos == units.size()) {
      completeNodes.push_back(NodeHit{st.node, st.skipped});
      if (node.wordCount != 0) exactNodes.push_back(NodeHit{st.node, st.skipped});
      trySkipApos(st, node);
      continue;
    }
    for (std::uint32_t ei = 0; ei < node.edgeCount; ++ei) {
      const Edge edge = edgeAt(node.edgeOff + ei);
      int child = static_cast<int>(edge.child);
      int full1 = 0, full2 = 0;
      bool partial = false;
      if (apostrophes && edge.letter == kApos) {
        if (units[st.pos].kind == UnitKind::Sep) full1 = 1;
      } else if (edge.letter >= kOtherBase) {
        if (otherLetterMatches(edge.letter, units[st.pos])) full1 = 1;
      } else {
        letterMatches(edge.letter, units, st.pos, full1, full2, partial);
      }
      if (full1 > 0) {
        std::size_t np = st.pos + static_cast<std::size_t>(full1);
        if (mark(child, np, st.skipped)) queue.push_back(State{child, np, st.skipped});
      }
      if (full2 > 0) {
        std::size_t np = st.pos + static_cast<std::size_t>(full2);
        if (mark(child, np, st.skipped)) queue.push_back(State{child, np, st.skipped});
      }
      if (partial && st.pos + 1 == units.size()) partialNodes.push_back(NodeHit{child, st.skipped});
    }
    trySkipApos(st, node);
  }

  std::unordered_map<std::string, GermanHit> best;
  auto consider = [&](int id, bool exact, bool skipped) {
    const Entry& e = entries_[static_cast<std::size_t>(id)];
    const std::string word(wordAt(e));
    auto it = best.find(word);
    if (it == best.end()) {
      best.emplace(word, GermanHit{word, germanLower(word), e.count, exact, skipped});
    } else {
      if (exact && !it->second.exact) {
        it->second.exact = true;
        it->second.skipped = skipped;
      } else if (exact == it->second.exact && !skipped && it->second.skipped) {
        it->second.skipped = false;
      }
      if (e.count > it->second.count) it->second.count = e.count;
    }
  };

  for (const NodeHit& hit : exactNodes) {
    const Node node = nodeAt(static_cast<std::size_t>(hit.node));
    for (std::uint32_t w = 0; w < node.wordCount; ++w) {
      consider(words_[node.wordOff + w], true, hit.skipped);
    }
  }

  std::size_t need = kTopKeep;
  if (limit > need) need = limit;
  std::vector<int> top;
  auto takeTop = [&](const NodeHit& hit, bool fromPartial) {
    topWords(hit.node, need, top);
    const Node node = nodeAt(static_cast<std::size_t>(hit.node));
    for (int id : top) {
      bool exact = false;
      if (!fromPartial) {
        for (std::uint32_t w = 0; w < node.wordCount; ++w) {
          if (words_[node.wordOff + w] == id) {
            exact = true;
            break;
          }
        }
      }
      if (!exact) consider(id, false, hit.skipped);
    }
  };

  for (const NodeHit& n : completeNodes) takeTop(n, false);
  for (const NodeHit& n : partialNodes) takeTop(n, true);

  out.reserve(best.size());
  for (auto& kv : best) out.push_back(std::move(kv.second));
  std::sort(out.begin(), out.end(), [](const GermanHit& a, const GermanHit& b) {
    if (a.exact != b.exact) return a.exact;
    if (a.count != b.count) return a.count > b.count;
    return a.text < b.text;
  });
}

int GermanDict::nodeOf(std::string_view word) const {
  if (nodes_.empty() || word.empty()) return -1;
  std::vector<std::uint32_t> letters;
  if (!parseGermanWord(word, letters)) return -1;
  int node = 0;
  for (std::uint32_t letter : letters) {
    const Node n = nodeAt(static_cast<std::size_t>(node));
    int child = -1;
    for (std::uint32_t ei = 0; ei < n.edgeCount; ++ei) {
      const Edge edge = edgeAt(n.edgeOff + ei);
      if (edge.letter == letter) {
        child = static_cast<int>(edge.child);
        break;
      }
    }
    if (child < 0) return -1;
    node = child;
  }
  return node;
}

bool GermanDict::contains(std::string_view word) const {
  const int node = nodeOf(word);
  if (node < 0) return false;
  const Node n = nodeAt(static_cast<std::size_t>(node));
  for (std::uint32_t w = 0; w < n.wordCount; ++w) {
    if (wordAt(entries_[static_cast<std::size_t>(words_[n.wordOff + w])]) == word) return true;
  }
  return false;
}

std::uint64_t GermanDict::countOf(std::string_view word) const {
  const int node = nodeOf(word);
  if (node < 0) return 0;
  const Node n = nodeAt(static_cast<std::size_t>(node));
  std::uint64_t count = 0;
  for (std::uint32_t w = 0; w < n.wordCount; ++w) {
    count += entries_[static_cast<std::size_t>(words_[n.wordOff + w])].count;
  }
  return count;
}

}  // namespace detail
}  // namespace mk
