#include "mk/engine.h"

#include "german.h"
#include "pinyin.h"
#include "utf8.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <istream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mk {
namespace {

using detail::ChineseHit;
using detail::GermanHit;
using detail::Unit;
using detail::ZhKind;

enum class Tier { Raw = 0, Partial = 1, Mixed = 2, Exact = 3 };

struct Hit {
  Candidate cand;
  Tier tier = Tier::Raw;
  double logProb = 0.0;
  std::uint64_t count = 0;
};

double foldedLog(double logProb) {
  return logProb / (1.0 + std::fabs(logProb));
}

double scoreFor(Tier tier, double logProb, std::size_t consumed) {
  const double folded = foldedLog(logProb);
  switch (tier) {
    case Tier::Exact:
      return 4000.0 + folded;
    case Tier::Mixed:
      return 3000.0 + folded;
    case Tier::Partial:
      return 1000.0 + static_cast<double>(consumed) + folded;
    case Tier::Raw:
    default:
      return 0.0;
  }
}

void setError(std::string* error, int line, const char* msg) {
  if (!error) return;
  *error = "line " + std::to_string(line) + ": " + msg;
}

bool readLogicalLine(std::istream& in, std::string& line) {
  if (!std::getline(in, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return true;
}

bool betterHit(const Hit& a, const Hit& b) {
  if (a.tier != b.tier) return static_cast<int>(a.tier) > static_cast<int>(b.tier);
  if (a.tier == Tier::Partial && a.cand.consumed != b.cand.consumed) {
    return a.cand.consumed > b.cand.consumed;
  }
  if (a.logProb != b.logProb) return a.logProb > b.logProb;
  if (a.cand.consumed != b.cand.consumed) return a.cand.consumed > b.cand.consumed;
  if (a.count != b.count) return a.count > b.count;
  if (a.cand.lang != b.cand.lang) return static_cast<int>(a.cand.lang) < static_cast<int>(b.cand.lang);
  return a.cand.text < b.cand.text;
}

int findBestLang(const std::vector<Hit>& hits, Lang lang) {
  int best = -1;
  for (int i = 0; i < static_cast<int>(hits.size()); ++i) {
    if (hits[static_cast<std::size_t>(i)].cand.lang != lang) continue;
    if (hits[static_cast<std::size_t>(i)].tier != Tier::Exact) continue;
    if (best < 0 || betterHit(hits[static_cast<std::size_t>(i)], hits[static_cast<std::size_t>(best)])) {
      best = i;
    }
  }
  return best;
}

void moveTo(std::vector<Hit>& hits, int from, int to) {
  if (from == to || from < 0 || to < 0) return;
  Hit item = std::move(hits[static_cast<std::size_t>(from)]);
  hits.erase(hits.begin() + from);
  if (from < to) --to;
  hits.insert(hits.begin() + to, std::move(item));
}

void ensureLangInWindow(std::vector<Hit>& hits, Lang lang, Lang other, int window) {
  if (window <= 0 || hits.empty()) return;
  window = std::min(window, static_cast<int>(hits.size()));
  int idx = findBestLang(hits, lang);
  if (idx < 0 || idx < window) return;
  int dest = window - 1;
  int otherIdx = findBestLang(hits, other);
  if (dest == otherIdx && dest > 0) --dest;
  moveTo(hits, idx, dest);
}

void keepLangBest(std::vector<Hit>& hits, Lang lang, Lang other, std::size_t keep) {
  if (keep == 0 || hits.size() <= keep) return;
  int idx = findBestLang(hits, lang);
  if (idx < 0 || static_cast<std::size_t>(idx) < keep) return;
  int dest = static_cast<int>(keep) - 1;
  int otherIdx = findBestLang(hits, other);
  if (otherIdx >= 0 && static_cast<std::size_t>(otherIdx) < keep && dest == otherIdx && dest > 0) {
    --dest;
  }
  moveTo(hits, idx, dest);
}

}  // namespace

struct Engine::Impl {
  detail::GermanDict german;
  detail::PinyinDict pinyin;
  std::atomic<Lang> lastLang{Lang::None};
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}
Engine::~Engine() = default;
Engine::Engine(Engine&&) noexcept = default;
Engine& Engine::operator=(Engine&&) noexcept = default;

bool Engine::loadPinyin(std::istream& in, std::string* error) {
  std::vector<detail::PinyinDict::Incoming> extra;
  std::string line;
  int lineNo = 0;
  std::vector<std::string_view> fields;
  while (readLogicalLine(in, line)) {
    ++lineNo;
    std::string_view view = line;
    if (view.empty() || view.front() == '#') continue;
    detail::splitTabs(view, fields);
    if (fields.size() != 3) {
      setError(error, lineNo, "expected text, pinyin, count");
      return false;
    }
    if (fields[0].empty()) {
      setError(error, lineNo, "empty text");
      return false;
    }
    std::vector<std::string> syllables;
    if (!detail::PinyinDict::parseSyllables(fields[1], syllables)) {
      setError(error, lineNo, "malformed pinyin");
      return false;
    }
    std::uint64_t count = 0;
    if (!detail::parsePositiveCount(fields[2], count)) {
      setError(error, lineNo, "malformed count");
      return false;
    }
    extra.push_back(detail::PinyinDict::Incoming{std::string(fields[0]), std::move(syllables), count});
  }

  impl_->pinyin.ingest(std::move(extra));
  impl_->pinyin.rebuild();
  return true;
}

bool Engine::loadGerman(std::istream& in, std::string* error) {
  std::vector<detail::GermanDict::Entry> extra;
  std::string line;
  int lineNo = 0;
  std::vector<std::string_view> fields;
  while (readLogicalLine(in, line)) {
    ++lineNo;
    std::string_view view = line;
    if (view.empty() || view.front() == '#') continue;
    detail::splitTabs(view, fields);
    if (fields.size() != 2) {
      setError(error, lineNo, "expected word, count");
      return false;
    }
    if (fields[0].empty()) {
      setError(error, lineNo, "empty word");
      return false;
    }
    std::uint64_t count = 0;
    if (!detail::parsePositiveCount(fields[1], count)) {
      setError(error, lineNo, "malformed count");
      return false;
    }
    extra.push_back(detail::GermanDict::Entry{std::string(fields[0]), count});
  }

  impl_->german.ingest(std::move(extra));
  impl_->german.rebuild();
  return true;
}

void Engine::setLastLang(Lang lang) { impl_->lastLang.store(lang, std::memory_order_relaxed); }

std::vector<Candidate> Engine::query(std::string_view input, std::size_t limit) const {
  std::vector<Candidate> result;
  if (input.empty() || limit == 0) return result;

  const std::vector<Unit> units = detail::tokenize(input);
  const Lang last = impl_->lastLang.load(std::memory_order_relaxed);
  const double gTotal = impl_->german.total() > 0 ? static_cast<double>(impl_->german.total()) : 1.0;
  const double zTotal = impl_->pinyin.total() > 0 ? static_cast<double>(impl_->pinyin.total()) : 1.0;

  std::vector<Hit> hits;
  std::vector<GermanHit> germanHits;
  impl_->german.query(units, limit, germanHits);
  for (const GermanHit& g : germanHits) {
    Hit h;
    h.cand.text = g.text;
    h.cand.lang = Lang::German;
    h.cand.consumed = input.size();
    h.count = g.count;
    if (g.exact) {
      h.tier = Tier::Exact;
      double prob = static_cast<double>(g.count) / gTotal;
      if (last == Lang::German) prob *= 50.0;
      h.logProb = std::log(prob);
    } else {
      h.tier = Tier::Mixed;
      h.logProb = std::log(0.5 * static_cast<double>(g.count) / gTotal);
    }
    h.cand.score = scoreFor(h.tier, h.logProb, h.cand.consumed);
    hits.push_back(std::move(h));
  }

  std::vector<ChineseHit> zhHits;
  impl_->pinyin.query(units, input.size(), limit, zhHits);
  for (const ChineseHit& z : zhHits) {
    Hit h;
    h.cand.text = z.text;
    h.cand.lang = Lang::Chinese;
    h.cand.consumed = z.consumed;
    h.count = z.count;
    if (z.kind == ZhKind::Exact) {
      h.tier = Tier::Exact;
      double prob = static_cast<double>(z.count) / zTotal;
      if (last == Lang::Chinese) prob *= 50.0;
      h.logProb = std::log(prob);
    } else if (z.kind == ZhKind::Sentence) {
      h.tier = Tier::Mixed;
      h.logProb = z.pathScore;
    } else if (z.kind == ZhKind::Completion) {
      h.tier = Tier::Mixed;
      h.logProb = std::log(0.5 * static_cast<double>(z.count) / zTotal);
    } else if (z.kind == ZhKind::Fuzzy) {
      h.tier = Tier::Mixed;
      h.logProb = z.pathScore;
    } else {
      h.tier = Tier::Partial;
      h.logProb = std::log(static_cast<double>(z.count) / zTotal);
    }
    h.cand.score = scoreFor(h.tier, h.logProb, h.cand.consumed);
    hits.push_back(std::move(h));
  }

  std::sort(hits.begin(), hits.end(), betterHit);
  {
    std::unordered_set<std::string> seen;
    std::vector<Hit> uniq;
    uniq.reserve(hits.size());
    for (Hit& h : hits) {
      if (seen.insert(h.cand.text).second) uniq.push_back(std::move(h));
    }
    hits.swap(uniq);
  }

  const int bestDe = findBestLang(hits, Lang::German);
  const int bestZh = findBestLang(hits, Lang::Chinese);
  const bool dualExact = bestDe >= 0 && bestZh >= 0;
  if (dualExact) {
    ensureLangInWindow(hits, Lang::German, Lang::Chinese, 3);
    ensureLangInWindow(hits, Lang::Chinese, Lang::German, 3);
  }

  if (hits.size() > limit) {
    if (dualExact && limit >= 2) {
      keepLangBest(hits, Lang::German, Lang::Chinese, limit);
      keepLangBest(hits, Lang::Chinese, Lang::German, limit);
    }
    hits.resize(limit);
  }

  bool rawPresent = false;
  for (const Hit& h : hits) {
    if (h.cand.text == input) {
      rawPresent = true;
      break;
    }
  }
  if (!rawPresent) {
    if (hits.size() == limit) {
      std::size_t drop = hits.size() - 1;
      if (dualExact && limit >= 3) {
        int de = findBestLang(hits, Lang::German);
        int zh = findBestLang(hits, Lang::Chinese);
        while (drop > 0 && (static_cast<int>(drop) == de || static_cast<int>(drop) == zh)) --drop;
      }
      hits.erase(hits.begin() + static_cast<std::vector<Hit>::difference_type>(drop));
    }
    Hit raw;
    raw.cand.text = std::string(input);
    raw.cand.lang = Lang::Raw;
    raw.cand.consumed = input.size();
    raw.cand.score = 0.0;
    raw.tier = Tier::Raw;
    hits.push_back(std::move(raw));
  }

  result.reserve(hits.size());
  for (Hit& h : hits) result.push_back(std::move(h.cand));
  for (std::size_t i = 1; i < result.size(); ++i) {
    if (result[i].score > result[i - 1].score) result[i].score = result[i - 1].score;
  }
  return result;
}

}  // namespace mk
