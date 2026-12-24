#include "mk/engine.h"

#include "context.h"
#include "lm.h"
#include "german.h"
#include "mk/user_words.h"
#include "pinyin.h"
#include "utf8.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <string_view>
#include <cstdint>
#include <istream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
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
  bool germanExact = false;
  bool skipped = false;
  ZhKind zhKind = ZhKind::Exact;
};

std::string asciiLowerCopy(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) out.push_back(detail::asciiLower(c));
  return out;
}

std::string keyId(const WordKey& key) {
  std::string out;
  out.push_back(key.lang == Lang::Chinese ? 'c' : 'g');
  out.push_back('\t');
  out += key.code;
  out.push_back('\t');
  out += key.text;
  return out;
}

struct LearnedWord {
  WordKey key;
  std::uint32_t weight = 0;
  std::uint64_t stamp = 0;
};

struct UserIndex {
  bool active = false;
  bool hasChinese = false;
  detail::PinyinDict chinese;
  detail::GermanDict german;
  std::unordered_map<std::string, LearnedWord> learned;
  std::unordered_set<std::string> removed;
  std::unordered_map<std::string, std::vector<UserWords::Phrase>> phrases;  // by code, newest first
};

Lang langOfPhrase(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    if (detail::isHan(detail::nextCodePoint(text, i))) return Lang::Chinese;
  }
  return Lang::German;
}

using PhraseIndex = std::unordered_map<std::string, std::vector<UserWords::Phrase>>;

// Only codes of phrases have digits: the phrases with this code, then those whose code goes on.
// Session keeps a digit in the input only if there is one, so the longer ones must be here too.
std::vector<Candidate> queryWithDigits(std::string_view input, std::size_t limit, const PhraseIndex* phrases) {
  std::vector<Candidate> out;
  const std::string code = UserWords::phraseCode(input);
  auto add = [&](const UserWords::Phrase& p) {
    if (out.size() + 1 >= limit || p.consumed != 0) return;
    for (const Candidate& c : out) {
      if (c.text == p.text) return;
    }
    Candidate c;
    c.text = p.text;
    c.code = "=" + p.code;
    c.lang = langOfPhrase(p.text);
    c.consumed = input.size();
    c.score = 1.0;
    out.push_back(std::move(c));
  };
  if (phrases != nullptr && !code.empty()) {
    const auto exact = phrases->find(code);
    if (exact != phrases->end()) {
      for (const UserWords::Phrase& p : exact->second) add(p);
    }
    std::vector<const PhraseIndex::value_type*> longer;
    for (const auto& item : *phrases) {
      if (item.first.size() > code.size() && item.first.compare(0, code.size(), code) == 0) longer.push_back(&item);
    }
    std::sort(longer.begin(), longer.end(), [](const auto* a, const auto* b) {
      return a->first.size() != b->first.size() ? a->first.size() < b->first.size() : a->first < b->first;
    });
    for (const auto* item : longer) {
      for (const UserWords::Phrase& p : item->second) add(p);
    }
  }
  for (const Candidate& c : out) {
    if (c.text == input) return out;
  }
  Candidate raw;
  raw.text = std::string(input);
  raw.code = asciiLowerCopy(input);
  raw.lang = Lang::Raw;
  raw.consumed = input.size();
  out.push_back(std::move(raw));
  return out;
}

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

constexpr unsigned kLangZh = 1u;
constexpr unsigned kLangDe = 2u;
constexpr unsigned kLangEn = 4u;

Languages languagesFromMask(unsigned mask) {
  Languages out;
  out.chinese = (mask & kLangZh) != 0;
  out.german = (mask & kLangDe) != 0;
  out.english = (mask & kLangEn) != 0;
  return out;
}

unsigned maskFromLanguages(const Languages& languages) {
  unsigned mask = 0;
  if (languages.chinese) mask |= kLangZh;
  if (languages.german) mask |= kLangDe;
  if (languages.english) mask |= kLangEn;
  return mask;
}

int exactLangCount(const std::vector<Hit>& hits) {
  int n = 0;
  if (findBestLang(hits, Lang::German) >= 0) ++n;
  if (findBestLang(hits, Lang::Chinese) >= 0) ++n;
  if (findBestLang(hits, Lang::English) >= 0) ++n;
  return n;
}

bool holdsOtherBest(const std::vector<Hit>& hits, int dest, Lang lang) {
  const Lang all[] = {Lang::German, Lang::Chinese, Lang::English};
  for (Lang other : all) {
    if (other == lang) continue;
    if (findBestLang(hits, other) == dest) return true;
  }
  return false;
}

// Keep the best Exact hit of each language inside `window`. Acts only when at
// least two languages have an Exact hit. English may use a larger window.
void keepBest(std::vector<Hit>& hits, int windowDe, int windowZh, int windowEn) {
  if (hits.empty() || exactLangCount(hits) < 2) return;
  const Lang order[] = {Lang::German, Lang::Chinese, Lang::English};
  const int windows[] = {windowDe, windowZh, windowEn};
  for (int i = 0; i < 3; ++i) {
    int window = windows[i];
    if (window <= 0) continue;
    window = std::min(window, static_cast<int>(hits.size()));
    const int idx = findBestLang(hits, order[i]);
    if (idx < 0 || idx < window) continue;
    int dest = window - 1;
    while (dest > 0 && holdsOtherBest(hits, dest, order[i])) --dest;
    moveTo(hits, idx, dest);
  }
}

// How much more likely a word is in the language that is being written.
constexpr double kExactBoost = 50.0;
constexpr double kGuessBoost = 10.0;  // the same for sentences and unfinished words
// From this share on an unfinished German or English word of three letters or more is
// ranked with the whole words, at a twentieth of its count: "kann" for "kan" before 看.
constexpr double kWritingShare = 0.7;

bool isLang(Lang lang) { return lang == Lang::Chinese || lang == Lang::German || lang == Lang::English; }

}  // namespace

struct Engine::Impl {
  detail::GermanDict german;
  detail::GermanDict english;
  detail::PinyinDict pinyin;
  detail::LanguageModel model;
  std::atomic<Lang> lastLang{Lang::None};
  std::atomic<unsigned> languages{kLangZh | kLangDe};
  std::atomic<PinyinScheme> scheme{PinyinScheme::Full};
  mutable std::mutex usersMutex;
  std::shared_ptr<const UserIndex> users;
  std::vector<LearnedWord> learnedWords;
  std::unordered_set<std::string> removedKeys;
  std::vector<UserWords::Phrase> phrases;

  std::shared_ptr<const UserIndex> snapshot() const {
    std::lock_guard<std::mutex> lock(usersMutex);
    return users;
  }

  void rebuildUsers() {
    auto next = std::make_shared<UserIndex>();
    if (learnedWords.empty() && removedKeys.empty() && phrases.empty()) {
      std::lock_guard<std::mutex> lock(usersMutex);
      users.reset();
      return;
    }
    next->active = !learnedWords.empty() || !removedKeys.empty();
    for (const UserWords::Phrase& p : phrases) next->phrases[p.code].push_back(p);
    next->removed = removedKeys;

    std::vector<detail::PinyinDict::Incoming> zhExtra;
    std::vector<detail::GermanDict::Incoming> deExtra;
    for (LearnedWord& w : learnedWords) {
      if (w.key.lang == Lang::Chinese) {
        std::vector<std::string> syllables;
        if (detail::PinyinDict::parseSyllables(w.key.code, syllables)) {
          const std::uint64_t count = w.weight == 0 ? 1 : w.weight;
          zhExtra.push_back(detail::PinyinDict::Incoming{w.key.text, std::move(syllables), count});
        }
      } else if (w.key.lang == Lang::German) {
        deExtra.push_back(detail::GermanDict::Incoming{w.key.text, w.weight == 0 ? 1 : w.weight});
      }
      next->learned.emplace(keyId(w.key), w);
    }
    if (!zhExtra.empty()) {
      // Only the learned words: copying the dictionary would make every learned word slow.
      next->chinese.ingest(zhExtra);
      next->chinese.rebuild();
      next->hasChinese = true;
    }
    if (!deExtra.empty()) {
      next->german.ingest(std::move(deExtra));
      next->german.rebuild();
    }

    std::lock_guard<std::mutex> lock(usersMutex);
    users = std::move(next);
  }
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}
Engine::~Engine() = default;
Engine::Engine(Engine&&) noexcept = default;
Engine& Engine::operator=(Engine&&) noexcept = default;

bool Engine::loadPinyin(std::istream& in, std::string* error) {
  detail::PinyinDict next = impl_->pinyin;  // replaces it only if the whole file is good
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
    next.add(fields[0], syllables, count);
  }

  next.rebuild();
  impl_->pinyin = std::move(next);
  impl_->model.clear();  // its word ids belong to the old dictionary
  impl_->rebuildUsers();
  return true;
}

bool Engine::loadGerman(std::istream& in, std::string* error) {
  std::vector<detail::GermanDict::Incoming> extra;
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
    extra.push_back(detail::GermanDict::Incoming{std::string(fields[0]), count});
  }

  impl_->german.ingest(std::move(extra));
  std::vector<detail::GermanDict::Incoming>().swap(extra);
  impl_->german.rebuild();
  impl_->rebuildUsers();
  return true;
}

bool Engine::loadEnglish(std::istream& in, std::string* error) {
  std::vector<detail::GermanDict::Incoming> extra;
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
    extra.push_back(detail::GermanDict::Incoming{std::string(fields[0]), count});
  }

  impl_->english.ingest(std::move(extra));
  std::vector<detail::GermanDict::Incoming>().swap(extra);
  impl_->english.rebuild();
  impl_->rebuildUsers();
  return true;
}

void Engine::setLanguages(const Languages& languages) {
  const unsigned mask = maskFromLanguages(languages);
  if (mask == 0) return;
  impl_->languages.store(mask, std::memory_order_relaxed);
}

Languages Engine::languages() const {
  return languagesFromMask(impl_->languages.load(std::memory_order_relaxed));
}

void Engine::setPinyinScheme(PinyinScheme scheme) { impl_->scheme.store(scheme, std::memory_order_relaxed); }

PinyinScheme Engine::pinyinScheme() const { return impl_->scheme.load(std::memory_order_relaxed); }

bool Engine::loadLanguageModel(std::istream& in, std::string* error) {
  const detail::PinyinDict& dict = impl_->pinyin;
  return impl_->model.load(in, dict.entryCount(), [&](std::string_view text) { return dict.wordId(text); }, error);
}

void Engine::setLastLang(Lang lang) { impl_->lastLang.store(lang, std::memory_order_relaxed); }

void Engine::setUserWords(const UserWords& words) {
  impl_->learnedWords.clear();
  impl_->removedKeys.clear();
  impl_->phrases = words.phrases();
  for (const UserWords::Record& r : words.records_) {
    if (r.live && !UserWords::isPhrase(r.key)) {
      LearnedWord w;
      w.key = r.key;
      w.weight = r.weight;
      w.stamp = r.stamp;
      impl_->learnedWords.push_back(std::move(w));
    }
    // A removed record only takes back what was learned: a dictionary word
    // stays in the candidates at its own place, a learned-only word is gone
    // because it is no longer among the learned words.
  }
  impl_->rebuildUsers();
}

std::vector<Candidate> Engine::query(std::string_view input, std::size_t limit) const {
  Context context;
  context.last = impl_->lastLang.load(std::memory_order_relaxed);
  return query(input, limit, context);
}

std::vector<Candidate> Engine::query(std::string_view input, std::size_t limit, const Context& context) const {
  std::vector<Candidate> result;
  if (input.empty() || limit == 0) return result;

  const std::shared_ptr<const UserIndex> users = impl_->snapshot();
  if (std::any_of(input.begin(), input.end(), [](char c) { return c >= '0' && c <= '9'; })) {
    return queryWithDigits(input, limit, users ? &users->phrases : nullptr);
  }
  const bool useUsers = users && users->active;
  const std::vector<Unit> units = detail::tokenize(input);
  const unsigned langMask = impl_->languages.load(std::memory_order_relaxed);
  const PinyinScheme scheme = impl_->scheme.load(std::memory_order_relaxed);
  Lang last = context.last;
  detail::LanguageShares shares = detail::sharesOf(last);
  const bool fromText = !context.before.empty() &&
                        detail::sharesOfText(context.before, impl_->german, impl_->english,
                                             languagesFromMask(langMask), last, shares);
  if (fromText) last = detail::mainLang(shares);
  // Every language goes up with its share of the text before. Without the text only exact
  // matches do: the last word alone says too little about a word that is still being typed.
  auto boost = [&](Lang lang) { return 1.0 + (kExactBoost - 1.0) * shares.of(lang); };
  auto guessBoost = [&](Lang lang) { return fromText ? 1.0 + (kGuessBoost - 1.0) * shares.of(lang) : 1.0; };
  const bool zhOn = (langMask & kLangZh) != 0;
  const bool deOn = (langMask & kLangDe) != 0;
  const bool enOn = (langMask & kLangEn) != 0;
  const detail::LanguageModel* model = impl_->model.empty() ? nullptr : &impl_->model;
  const int prevId = model != nullptr && !context.previous.empty() ? impl_->pinyin.wordId(context.previous) : -1;
  const detail::PinyinDict& zhDict = impl_->pinyin;
  const double gTotal = impl_->german.total() > 0 ? static_cast<double>(impl_->german.total()) : 1.0;
  const double eTotal = impl_->english.total() > 0 ? static_cast<double>(impl_->english.total()) : 1.0;
  const double zTotal = zhDict.total() > 0 ? static_cast<double>(zhDict.total()) : 1.0;
  const std::size_t germanLimit = useUsers ? std::max(limit, static_cast<std::size_t>(64)) : limit;

  std::vector<Hit> hits;

  auto latinLang = [&](std::string_view text) {
    if (deOn && impl_->german.contains(text)) return Lang::German;
    if (enOn && impl_->english.contains(text)) return Lang::English;
    return Lang::German;
  };

  auto addLatin = [&](const GermanHit& g, Lang lang, double total) {
    Hit h;
    h.cand.text = g.text;
    h.cand.code = g.code;
    h.cand.lang = lang;
    h.cand.consumed = input.size();
    h.count = g.count;
    h.germanExact = g.exact;
    h.skipped = g.skipped;
    if (g.exact) {
      h.tier = Tier::Exact;
      double prob = static_cast<double>(g.count) / total;
      prob *= boost(lang);
      if (g.skipped) prob *= 0.05;
      h.logProb = std::log(prob);
    } else {
      const bool writing = fromText && units.size() >= 3 && shares.of(lang) >= kWritingShare;
      h.tier = writing ? Tier::Exact : Tier::Mixed;
      double prob = static_cast<double>(g.count) / total * (writing ? 0.05 * boost(lang) : 0.5 * guessBoost(lang));
      if (g.skipped) prob *= 0.05;
      if (enOn && lang == Lang::German && last == Lang::English) prob *= 0.02;
      if (enOn && lang == Lang::English && last == Lang::German) prob *= 0.02;
      h.logProb = std::log(prob);
    }
    h.cand.score = scoreFor(h.tier, h.logProb, h.cand.consumed);
    hits.push_back(std::move(h));
  };

  std::vector<GermanHit> germanHits;
  std::vector<GermanHit> englishHits;
  std::vector<GermanHit> learnedLatin;
  if (deOn) impl_->german.query(units, germanLimit, germanHits);
  if (enOn) impl_->english.query(units, germanLimit, englishHits, true);
  if (useUsers && !users->german.empty() && (deOn || enOn)) {
    users->german.query(units, germanLimit, learnedLatin, enOn);
  }
  if (!enOn) {
    // Same order as before English existed: dictionary hits, then learned ones.
    germanHits.insert(germanHits.end(), learnedLatin.begin(), learnedLatin.end());
    learnedLatin.clear();
  }
  for (const GermanHit& g : germanHits) addLatin(g, Lang::German, gTotal);
  for (const GermanHit& g : englishHits) addLatin(g, Lang::English, eTotal);
  for (const GermanHit& g : learnedLatin) {
    const Lang lang = latinLang(g.text);
    if (lang == Lang::English) addLatin(g, Lang::English, eTotal);
    else addLatin(g, Lang::German, gTotal);
  }

  std::vector<ChineseHit> zhHits;
  if (zhOn) {
    zhDict.query(units, input.size(), limit, zhHits, model, prevId,
                 useUsers && users->hasChinese ? &users->chinese : nullptr, scheme);
  }

  // Keys the dictionary itself offers for this input; a learned word among them
  // is a dictionary word, the others exist only because they were learned.
  std::unordered_set<std::string> dictKeys;
  if (useUsers) {
    for (const ChineseHit& z : zhHits) dictKeys.insert(keyId(WordKey{Lang::Chinese, z.code, z.text}));
    for (const GermanHit& g : germanHits) dictKeys.insert(keyId(WordKey{Lang::German, g.code, g.text}));
    for (const GermanHit& g : englishHits) dictKeys.insert(keyId(WordKey{Lang::German, g.code, g.text}));
  }
  if (zhOn && useUsers && users->hasChinese) {
    std::vector<ChineseHit> learnedHits;
    users->chinese.queryWords(units, input.size(), learnedHits, scheme);
    for (ChineseHit& z : learnedHits) {
      if (dictKeys.count(keyId(WordKey{Lang::Chinese, z.code, z.text})) != 0) continue;
      z.prob = 1.0 / zTotal;
      z.count = 1;  // ranked as the rarest word; placed below as a learned word
      z.pathScore = std::log(1.0 / zTotal);
      zhHits.push_back(std::move(z));
    }
  }
  // In double pinyin a single key left over says only how the syllable starts.
  const bool endsWithVowel =
      scheme == PinyinScheme::Full && !input.empty() && std::string_view("aeiouv").find(static_cast<char>(std::tolower(
                            static_cast<unsigned char>(input.back())))) != std::string_view::npos;
  for (const ChineseHit& z : zhHits) {
    Hit h;
    h.cand.text = z.text;
    h.cand.code = z.code;
    h.cand.lang = Lang::Chinese;
    h.cand.consumed = z.consumed;
    h.count = z.count;
    h.zhKind = z.kind;
    if (z.kind == ZhKind::Exact) {
      h.tier = Tier::Exact;
      double prob = z.prob;
      prob *= boost(Lang::Chinese);
      h.logProb = std::log(prob);
    } else if (z.kind == ZhKind::Sentence) {
      h.tier = Tier::Mixed;
      h.logProb = z.pathScore + std::log(guessBoost(Lang::Chinese));
    } else if (z.kind == ZhKind::Completion) {
      if (endsWithVowel) {
        // Ranked with whole words, at a twentieth of its count: 中国 for "zhonggu"
        // comes before the rare 中古. A last syllable of only consonants ("geh")
        // stays a guess.
        h.tier = Tier::Exact;
        h.logProb = std::log(0.05 * z.prob * (fromText ? boost(Lang::Chinese) : 1.0));
      } else {
        h.tier = Tier::Mixed;
        h.logProb = std::log(0.5 * z.prob * guessBoost(Lang::Chinese));
      }
    } else if (z.kind == ZhKind::Fuzzy) {
      h.tier = Tier::Mixed;
      h.logProb = z.pathScore + std::log(guessBoost(Lang::Chinese));
    } else {
      h.tier = Tier::Partial;
      h.logProb = std::log(z.prob);
    }
    h.cand.score = scoreFor(h.tier, h.logProb, h.cand.consumed);
    hits.push_back(std::move(h));
  }

  if (useUsers) {
    std::vector<Hit> kept;
    kept.reserve(hits.size());
    for (Hit& h : hits) {
      if (h.cand.lang != Lang::Raw && users->removed.find(keyId(h.cand.key())) != users->removed.end()) {
        continue;
      }
      kept.push_back(std::move(h));
    }
    hits.swap(kept);
  }

  std::sort(hits.begin(), hits.end(), betterHit);
  {
    std::unordered_map<std::string, std::size_t> seen;
    std::vector<Hit> uniq;
    uniq.reserve(hits.size());
    for (Hit& h : hits) {
      const auto added = seen.emplace(h.cand.text, uniq.size());
      if (added.second) {
        uniq.push_back(std::move(h));
        continue;
      }
      // A word of both German and English ("hat") does not change the language just used.
      Hit& first = uniq[added.first->second];
      if (h.cand.lang == last && last != Lang::Chinese && first.cand.lang != Lang::Chinese) first.cand.lang = last;
    }
    hits.swap(uniq);
  }

  const bool dualExact = exactLangCount(hits) >= 2;
  if (dualExact) keepBest(hits, 3, 3, 5);

  auto findLearned = [&](const std::string& id) -> int {
    for (int i = 0; i < static_cast<int>(hits.size()); ++i) {
      if (keyId(hits[static_cast<std::size_t>(i)].cand.key()) == id) return i;
    }
    return -1;
  };

  if (useUsers && !users->learned.empty()) {
    struct Place {
      std::string id;
      int want = 2;
      std::uint32_t weight = 0;
      std::uint64_t stamp = 0;
    };
    std::vector<Place> places;
    // The input as it stands is a Chinese word ("shuo"). "n" or "ng" alone mostly abbreviates another.
    // In double pinyin an exact match has whole syllables, with or without a vowel key ("vs").
    bool chineseExact = scheme != PinyinScheme::Full || input.find_first_of("aeiouvAEIOUV") != std::string_view::npos;
    if (chineseExact) chineseExact = findBestLang(hits, Lang::Chinese) >= 0;
    for (const Hit& h : hits) {
      const std::string id = keyId(h.cand.key());
      auto it = users->learned.find(id);
      if (it == users->learned.end()) continue;
      Place p;
      p.id = id;
      p.weight = it->second.weight;
      p.stamp = it->second.stamp;
      const bool whole = h.cand.consumed == input.size();
      // A word that covers only the start of the input keeps its own place:
      // what was learned must not push it before candidates for the whole input.
      if (!whole) continue;
      // Then a learned word that needs swapped or missing letters (时候 for "shuo") is no better a guess.
      if (chineseExact && h.cand.lang == Lang::Chinese && h.zhKind == ZhKind::Fuzzy) continue;
      const bool inDict = dictKeys.count(id) != 0;
      if (h.cand.lang == Lang::German || h.cand.lang == Lang::English) {
        p.want = h.germanExact ? 0 : 2;
      } else if (!inDict && whole &&
                 (h.zhKind == ZhKind::Exact || h.zhKind == ZhKind::Completion)) {
        p.want = 0;
      } else if (inDict && it->second.weight >= 2) {
        p.want = 0;
      } else {
        p.want = 2;
      }
      if (chineseExact && h.cand.lang == Lang::Chinese && h.zhKind == ZhKind::Completion) p.want = 2;
      // A learned word of another language yields to an Exact hit of the language being written.
      if (p.want == 0 && (enOn || fromText) && isLang(last) && h.cand.lang != last && !hits.empty() &&
          hits[0].tier == Tier::Exact && hits[0].cand.lang != h.cand.lang) {
        p.want = 2;
      }
      if (p.want == 0 && !enOn && h.cand.lang != Lang::Chinese && impl_->english.contains(h.cand.text) &&
          !impl_->german.contains(h.cand.text) && findBestLang(hits, Lang::Chinese) >= 0) {
        p.want = 2;
      }
      places.push_back(std::move(p));
    }
    std::sort(places.begin(), places.end(), [](const Place& a, const Place& b) {
      if (a.weight != b.weight) return a.weight > b.weight;
      if (a.stamp != b.stamp) return a.stamp > b.stamp;
      return a.id < b.id;
    });
    int front = 0;
    for (const Place& p : places) {
      if (p.want != 0) continue;
      const int at = findLearned(p.id);
      if (at < 0) continue;
      if (at != front) moveTo(hits, at, front);
      ++front;
    }
    for (const Place& p : places) {
      if (p.want == 0) continue;
      const int at = findLearned(p.id);
      if (at < 0) continue;
      int dest = 2;
      if (front > dest) dest = front;
      if (at > dest) moveTo(hits, at, dest);
    }
  }

  if (users && !users->phrases.empty()) {
    const auto found = users->phrases.find(UserWords::phraseCode(input));
    if (found != users->phrases.end()) {
      for (auto p = found->second.rbegin(); p != found->second.rend(); ++p) {  // the newest ends up first
        const std::size_t consumed = p->consumed == 0 ? input.size() : p->consumed;
        int at = -1;
        for (int i = 0; i < static_cast<int>(hits.size()); ++i) {
          if (hits[static_cast<std::size_t>(i)].cand.text == p->text) at = i;
        }
        // A candidate the user put first stays what it is, so that it is still learned.
        if (at >= 0 && hits[static_cast<std::size_t>(at)].cand.consumed == consumed &&
            hits[static_cast<std::size_t>(at)].cand.lang != Lang::Raw) {
          const double top = hits.front().cand.score;
          moveTo(hits, at, 0);
          hits.front().cand.score = std::max(top, hits.front().cand.score);
          continue;
        }
        if (at >= 0) hits.erase(hits.begin() + at);
        Hit h;
        h.cand.text = p->text;
        h.cand.code = "=" + p->code;
        h.cand.lang = langOfPhrase(p->text);
        h.cand.consumed = consumed;
        h.cand.score = hits.empty() ? 1.0 : hits.front().cand.score;
        hits.insert(hits.begin(), std::move(h));
      }
    }
  }

  if (hits.size() > limit) {
    if (!useUsers && dualExact && limit >= 2) {
      keepBest(hits, static_cast<int>(limit), static_cast<int>(limit), static_cast<int>(limit));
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
        const int de = findBestLang(hits, Lang::German);
        const int zh = findBestLang(hits, Lang::Chinese);
        const int en = findBestLang(hits, Lang::English);
        while (drop > 0 && (static_cast<int>(drop) == de || static_cast<int>(drop) == zh ||
                            static_cast<int>(drop) == en)) {
          --drop;
        }
      }
      hits.erase(hits.begin() + static_cast<std::vector<Hit>::difference_type>(drop));
    }
    Hit raw;
    raw.cand.text = std::string(input);
    raw.cand.code = asciiLowerCopy(input);
    raw.cand.lang = Lang::Raw;
    raw.cand.consumed = input.size();
    raw.cand.score = 0.0;
    raw.tier = Tier::Raw;
    hits.push_back(std::move(raw));
  } else {
    for (Hit& h : hits) {
      if (h.cand.text == input && h.cand.lang == Lang::Raw && h.cand.code.empty()) {
        h.cand.code = asciiLowerCopy(input);
      }
    }
  }

  result.reserve(hits.size());
  for (Hit& h : hits) result.push_back(std::move(h.cand));
  for (std::size_t i = 1; i < result.size(); ++i) {
    if (result[i].score > result[i - 1].score) result[i].score = result[i - 1].score;
  }
  return result;
}

}  // namespace mk
