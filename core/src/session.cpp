#include "mk/session.h"

#include "mk/user_words.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mk {
namespace {

constexpr std::size_t kQueryLimit = 45;

bool isAsciiLetter(char32_t ch) {
  return (ch >= U'A' && ch <= U'Z') || (ch >= U'a' && ch <= U'z');
}

bool isInputLetter(char32_t ch) {
  if (isAsciiLetter(ch)) return true;
  return ch == 0x00E4 || ch == 0x00F6 || ch == 0x00FC || ch == 0x00DF || ch == 0x00C4 ||
         ch == 0x00D6 || ch == 0x00DC;
}

bool isAsciiDigit(char32_t ch) { return ch >= U'0' && ch <= U'9'; }

bool isControl(char32_t ch) { return ch < 0x20 || ch == 0x7F; }

bool isMappedPunct(char32_t ch) {
  return ch == U',' || ch == U'.' || ch == U'?' || ch == U'!' || ch == U':' || ch == U';' ||
         ch == U'(' || ch == U')';
}

bool isDigitRulePunct(char32_t ch) { return ch == U'.' || ch == U',' || ch == U':'; }

bool isSpaceEatingPunct(char32_t ch) {
  return ch == U'.' || ch == U',' || ch == U'?' || ch == U'!' || ch == U':' || ch == U';' || ch == U')';
}

std::size_t utf8Len(char32_t ch) {
  if (ch < 0x80) return 1;
  if (ch < 0x800) return 2;
  if (ch < 0x10000) return 3;
  return 4;
}

void appendUtf8(std::string& out, char32_t ch) {
  if (ch < 0x80) {
    out.push_back(static_cast<char>(ch));
  } else if (ch < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
    out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
  } else if (ch < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
    out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (ch >> 18)));
    out.push_back(static_cast<char>(0x80 | ((ch >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
  }
}

std::string utf8Char(char32_t ch) {
  std::string out;
  appendUtf8(out, ch);
  return out;
}

void removeLastChar(std::string& s) {
  if (s.empty()) return;
  std::size_t i = s.size() - 1;
  while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
  s.erase(i);
}

bool consumedSplitsChar(std::string_view input, std::size_t consumed) {
  if (consumed == 0 || consumed >= input.size()) return false;
  unsigned char b = static_cast<unsigned char>(input[consumed]);
  return (b & 0xC0) == 0x80;
}

bool startsWithUppercase(std::string_view input) {
  if (input.empty()) return false;
  unsigned char c = static_cast<unsigned char>(input[0]);
  if (c >= 'A' && c <= 'Z') return true;
  if (input.size() >= 2 && c == 0xC3) {
    unsigned char c1 = static_cast<unsigned char>(input[1]);
    return c1 == 0x84 || c1 == 0x96 || c1 == 0x9C;
  }
  return false;
}

void capitalizeGerman(std::string& text) {
  if (text.empty()) return;
  unsigned char c = static_cast<unsigned char>(text[0]);
  if (c >= 'a' && c <= 'z') {
    text[0] = static_cast<char>(c - 'a' + 'A');
    return;
  }
  if (text.size() >= 2 && c == 0xC3) {
    unsigned char c1 = static_cast<unsigned char>(text[1]);
    if (c1 == 0xA4) {
      text[1] = static_cast<char>(0x84);
    } else if (c1 == 0xB6) {
      text[1] = static_cast<char>(0x96);
    } else if (c1 == 0xBC) {
      text[1] = static_cast<char>(0x9C);
    }
  }
}

std::size_t utf8Chars(std::string_view s) {
  std::size_t n = 0;
  std::size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    int len = 1;
    if (c >= 0x80) {
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
    }
    if (i + static_cast<std::size_t>(len) > s.size()) break;
    i += static_cast<std::size_t>(len);
    ++n;
  }
  return n;
}

bool learnableRaw(std::string_view text) {
  if (utf8Chars(text) < 3) return false;
  std::size_t i = 0;
  while (i < text.size()) {
    unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return false;
      ++i;
      continue;
    }
    if (c == 0xC3 && i + 1 < text.size()) {
      unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
      if (c1 == 0xA4 || c1 == 0xB6 || c1 == 0xBC || c1 == 0x9F || c1 == 0x84 || c1 == 0x96 ||
          c1 == 0x9C) {
        i += 2;
        continue;
      }
    }
    return false;
  }
  return true;
}

std::string asciiLowerCopy(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
    else out.push_back(static_cast<char>(c));
  }
  return out;
}

// Text the user put on a code: it is inserted as it is, and not learned.
bool isPhrase(const Candidate& cand) { return UserWords::isPhrase(cand.key()); }

// What could be typed as a code and stands at the end of `text`, not divided by anything else.
std::string codeAtEnd(std::string_view text) {
  std::size_t from = text.size();
  while (from > 0) {
    const unsigned char c = static_cast<unsigned char>(text[from - 1]);
    if (isAsciiLetter(c) || isAsciiDigit(c) || c == '\'') {
      --from;
    } else if (from > 1 && static_cast<unsigned char>(text[from - 2]) == 0xC3 &&
               !UserWords::phraseCode(text.substr(from - 2, 2)).empty()) {
      from -= 2;
    } else {
      break;
    }
  }
  while (from < text.size() && text[from] == '\'') ++from;
  return std::string(text.substr(from));
}

std::string mapPunct(char32_t ch, Lang last, bool english = false) {
  if (last == Lang::Chinese && !english) {
    switch (ch) {
      case U',':
        return std::string("\xEF\xBC\x8C");
      case U'.':
        return std::string("\xE3\x80\x82");
      case U'?':
        return std::string("\xEF\xBC\x9F");
      case U'!':
        return std::string("\xEF\xBC\x81");
      case U':':
        return std::string("\xEF\xBC\x9A");
      case U';':
        return std::string("\xEF\xBC\x9B");
      case U'(':
        return std::string("\xEF\xBC\x88");
      case U')':
        return std::string("\xEF\xBC\x89");
      default:
        break;
    }
  }
  return utf8Char(ch);
}

}  // namespace

Session::Session(CandidateSource& source) : source_(&source) {}

void Session::refresh() {
  selected_ = 0;
  joined_ = 0;
  digits_.clear();
  candidates_.clear();
  if (input_.empty() || source_ == nullptr) return;

  Context context;
  context.last = last_;
  context.previous = previous_;
  context.before = before_;
  digits_ = codeAtEnd(before_);
  if (!digits_.empty() && !isAsciiDigit(static_cast<unsigned char>(digits_[0]))) digits_.clear();
  std::vector<Candidate> joined;
  const std::string whole = digits_.empty() ? std::string() : UserWords::phraseCode(digits_ + input_);
  if (!whole.empty()) {
    for (Candidate& cand : source_->query(digits_ + input_, kQueryLimit, context)) {
      if (!isPhrase(cand) || cand.code != "=" + whole) continue;
      cand.consumed = input_.size();
      joined.push_back(std::move(cand));
    }
  }
  std::vector<Candidate> incoming = source_->query(input_, kQueryLimit, context);
  std::vector<Candidate> kept;
  kept.reserve(incoming.size() + 1);
  for (Candidate& cand : incoming) {
    if (cand.text.empty()) continue;
    if (cand.consumed == 0) continue;
    if (cand.consumed > input_.size()) continue;
    if (consumedSplitsChar(input_, cand.consumed)) continue;
    kept.push_back(std::move(cand));
  }

  if (startsWithUppercase(input_)) {
    for (Candidate& cand : kept) {
      if (isPhrase(cand)) continue;
      if (cand.lang == Lang::German || cand.lang == Lang::English) capitalizeGerman(cand.text);
    }
  }

  joined_ = joined.size();
  candidates_ = std::move(joined);
  candidates_.reserve(candidates_.size() + kept.size() + 1);
  for (Candidate& cand : kept) {
    bool duplicate = false;
    for (const Candidate& earlier : candidates_) {
      if (earlier.text == cand.text) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) candidates_.push_back(std::move(cand));
  }

  bool hasInput = false;
  for (const Candidate& cand : candidates_) {
    if (cand.text == input_) {
      hasInput = true;
      break;
    }
  }
  if (!hasInput) {
    Candidate raw;
    raw.text = input_;
    raw.lang = Lang::Raw;
    raw.consumed = input_.size();
    raw.code = asciiLowerCopy(input_);
    candidates_.push_back(std::move(raw));
  }
}

void Session::clearParts() {
  parts_.clear();
  partExplicit_.clear();
}

void Session::remember(KeyResult& result, const Candidate& cand, bool explicitChoice) {
  if (isPhrase(cand)) {
    parts_.push_back(cand.key());
    partExplicit_.push_back(0);  // nor is what was put together with it
    return;
  }
  if (cand.lang == Lang::Raw) {
    if (!learnableRaw(cand.text)) return;
  } else if (cand.lang != Lang::Chinese && cand.lang != Lang::German && cand.lang != Lang::English) {
    return;
  }
  WordKey key = cand.key();
  if (cand.lang == Lang::Raw && key.code.empty()) key.code = asciiLowerCopy(cand.text);
  result.learned.push_back(key);
  parts_.push_back(key);
  partExplicit_.push_back(explicitChoice ? 1 : 0);
}

void Session::finishParts(KeyResult& result) {
  if (parts_.size() >= 2) {
    bool allExplicit = true;
    bool allChinese = true;
    std::string text;
    std::string code;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
      if (!partExplicit_[i]) allExplicit = false;
      if (parts_[i].lang != Lang::Chinese) allChinese = false;
      text += parts_[i].text;
      if (i != 0) code.push_back(' ');
      code += parts_[i].code;
    }
    if (allExplicit && allChinese && utf8Chars(text) <= 8) {
      result.learned.push_back(WordKey{Lang::Chinese, std::move(code), std::move(text)});
    }
  }
  clearParts();
}

void Session::moveOn(const Candidate& chosen) {
  if (chosen.lang == Lang::Chinese) {
    last_ = Lang::Chinese;
    previous_ = isPhrase(chosen) ? std::string() : chosen.text;
  } else if (chosen.lang == Lang::English) {
    last_ = Lang::English;
    previous_.clear();
  } else if (chosen.lang == Lang::Raw) {
    if (last_ != Lang::English) last_ = Lang::German;
    previous_.clear();
  } else {
    last_ = Lang::German;
    previous_.clear();
  }
  afterDigit_ = false;
}

std::string Session::take(KeyResult& result, std::size_t index) {
  Candidate chosen = candidates_[index];
  if (index < joined_) {
    result.deleteText = digits_;
    result.deleteBefore = utf8Chars(digits_);
  }
  input_.erase(0, chosen.consumed);
  moveOn(chosen);
  selected_ = 0;
  if (input_.empty()) {
    candidates_.clear();
  } else {
    if (!before_.empty()) setBefore(before_ + chosen.text);
    refresh();
  }
  return chosen.text;
}

std::vector<Candidate> Session::page() const {
  if (!composing() || candidates_.empty()) return {};
  const std::size_t start = pageIndex() * kPageSize;
  if (start >= candidates_.size()) return {};
  std::size_t end = start + kPageSize;
  if (end > candidates_.size()) end = candidates_.size();
  return std::vector<Candidate>(candidates_.begin() + static_cast<std::ptrdiff_t>(start),
                                candidates_.begin() + static_cast<std::ptrdiff_t>(end));
}

std::size_t Session::pageCount() const {
  if (!composing() || candidates_.empty()) return 0;
  return (candidates_.size() + kPageSize - 1) / kPageSize;
}

bool Session::suggest(std::string_view before) {
  dropSuggestions();
  if (composing() || source_ == nullptr || before.empty() || !isAsciiDigit(static_cast<unsigned char>(before.back()))) {
    return false;
  }
  const std::string typed = codeAtEnd(before);
  const std::string code = UserWords::phraseCode(typed);
  if (code.empty()) return false;
  Context context;
  context.last = last_;
  for (Candidate& cand : source_->query(typed, kQueryLimit, context)) {
    if (isPhrase(cand) && cand.code == "=" + code && suggestions_.size() < kPageSize) suggestions_.push_back(std::move(cand));
  }
  if (!suggestions_.empty()) suggestedFor_ = typed;
  return !suggestions_.empty();
}

void Session::dropSuggestions() {
  suggestions_.clear();
  suggestedFor_.clear();
}

KeyResult Session::takeSuggestion(std::size_t index) {
  KeyResult result;
  if (composing() || index >= suggestions_.size()) return result;
  result.handled = true;
  result.commit = suggestions_[index].text;
  result.deleteText = suggestedFor_;
  result.deleteBefore = utf8Chars(suggestedFor_);
  moveOn(suggestions_[index]);
  autoSpace_ = false;
  swapped_ = false;
  dropSuggestions();
  return result;
}

void Session::reset() {
  dropSuggestions();
  digits_.clear();
  joined_ = 0;
  input_.clear();
  candidates_.clear();
  selected_ = 0;
  last_ = Lang::None;
  previous_.clear();
  before_.clear();
  afterDigit_ = false;
  swapped_ = false;
  autoSpace_ = false;
  clearParts();
}

void Session::autoSpace(KeyResult& result, Lang lang) {
  if ((lang == Lang::German || lang == Lang::English || lang == Lang::Raw) && input_.empty()) {
    result.commit.push_back(' ');
    autoSpace_ = true;
  }
}

void Session::setBefore(std::string_view text) {
  std::size_t from = text.size() > kMaxBefore ? text.size() - kMaxBefore : 0;
  while (from > 0 && from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80) ++from;
  before_ = std::string(text.substr(from));
}

WordKey Session::pinKey(std::size_t index) const {
  if (!composing() || index >= candidates_.size()) return {};
  const Candidate& cand = candidates_[index];
  if (index < joined_) return UserWords::phraseKey(digits_ + input_, cand.text);  // is one already
  std::string text = cand.text;
  if (startsWithUppercase(input_) && !isPhrase(cand) && (cand.lang == Lang::German || cand.lang == Lang::English)) {
    // The capital comes from the input: what goes first is the word as the dictionary has it.
    Context context;
    context.last = last_;
    for (const Candidate& c : source_->query(UserWords::phraseCode(input_), kQueryLimit, context)) {
      if (c.lang == cand.lang && c.code == cand.code) {
        text = c.text;
        break;
      }
    }
  }
  return UserWords::phraseKey(input_, text, cand.consumed);
}

void Session::requery() {
  if (!composing()) return;
  refresh();
}

bool Session::wouldHandle(Key key, char32_t ch) const {
  if (composing()) return true;
  if (key == Key::Space) return smartSpace_ && swapped_;
  if (key != Key::Char) return false;
  if (isInputLetter(ch)) return true;
  if (smartSpace_ && autoSpace_ && isSpaceEatingPunct(ch)) return true;
  if (englishPunct_ || last_ != Lang::Chinese || !isMappedPunct(ch)) return false;
  if (afterDigit_ && isDigitRulePunct(ch)) return false;
  return true;
}

bool Session::takesDigit(char32_t ch) const {
  if (!composing() || !isAsciiDigit(ch) || source_ == nullptr || input_.size() + 1 > kMaxInput) return false;
  Context context;
  context.last = last_;
  auto goesOn = [&](const std::string& typed) {
    for (const Candidate& c : source_->query(typed, kQueryLimit, context)) {
      if (isPhrase(c) && c.consumed == typed.size()) return true;
    }
    return false;
  };
  const std::string typed = input_ + static_cast<char>(ch);
  return goesOn(typed) || (!digits_.empty() && goesOn(digits_ + typed));
}

KeyResult Session::choose(std::size_t index) {
  KeyResult result;
  if (!composing()) return result;
  const std::vector<Candidate> current = page();
  if (index >= current.size()) return result;
  result.handled = true;
  const Candidate chosen = candidates_[pageIndex() * kPageSize + index];
  result.commit = take(result, pageIndex() * kPageSize + index);
  remember(result, chosen, true);
  if (!isPhrase(chosen)) autoSpace(result, chosen.lang);
  if (!composing()) finishParts(result);
  return result;
}

KeyResult Session::chooseAny(std::size_t index) {
  KeyResult result;
  if (!composing() || index >= candidates_.size()) return result;
  result.handled = true;
  const Candidate chosen = candidates_[index];
  result.commit = take(result, index);
  remember(result, chosen, true);
  if (!isPhrase(chosen)) autoSpace(result, chosen.lang);
  if (!composing()) finishParts(result);
  return result;
}

KeyResult Session::finish() {
  KeyResult result;
  if (!composing()) return result;
  result.handled = true;
  if (!candidates_.empty()) {
    const Candidate first = candidates_[selected_];
    result.commit = take(result, selected_);
    remember(result, first, false);
    while (!input_.empty() && !candidates_.empty()) result.commit += take(result, 0);
  }
  clearParts();
  return result;
}

KeyResult Session::onKey(Key key, char32_t ch) {
  KeyResult result;
  const bool afterSpace = autoSpace_;
  const bool afterSwap = swapped_;
  autoSpace_ = false;
  swapped_ = false;
  dropSuggestions();

  if (composing()) {
    result.handled = true;
    afterDigit_ = false;

    if (key == Key::Char) {
      if (isInputLetter(ch) || ch == U'\'' || takesDigit(ch)) {
        if (input_.size() + utf8Len(ch) <= kMaxInput) {
          appendUtf8(input_, ch);
          refresh();
        }
        return result;
      }
      if (ch >= U'1' && ch <= U'5') {
        const std::size_t index = static_cast<std::size_t>(ch - U'1');
        const std::vector<Candidate> current = page();
        if (index < current.size()) {
          const std::size_t at = pageIndex() * kPageSize + index;
          const Candidate chosen = candidates_[at];
          result.commit = take(result, at);
          remember(result, chosen, true);
          if (!isPhrase(chosen)) autoSpace(result, chosen.lang);
          if (!composing()) finishParts(result);
        }
        return result;
      }
      if (pageKeys_ && (ch == U'-' || ch == U'=')) {  // previous / next page, as PageUp / PageDown
        const std::size_t page = pageIndex();
        if (ch == U'-' && page > 0) selected_ = (page - 1) * kPageSize;
        if (ch == U'=' && page + 1 < pageCount()) selected_ = (page + 1) * kPageSize;
        return result;
      }
      if (isAsciiDigit(ch)) return result;
      if (isControl(ch)) return result;

      {
        KeyResult done = finish();
        result.commit = done.commit;
        result.deleteBefore = done.deleteBefore;
        result.deleteText = std::move(done.deleteText);
        result.learned = std::move(done.learned);
      }
      result.commit += mapPunct(ch, last_, englishPunct_);
      previous_.clear();
      return result;
    }

    switch (key) {
      case Key::Space: {
        if (candidates_.empty()) return result;
        const Candidate chosen = candidates_[selected_];
        const Lang lang = chosen.lang;
        result.commit = take(result, selected_);
        remember(result, chosen, true);
        if (!isPhrase(chosen)) autoSpace(result, lang);
        if (!composing()) finishParts(result);
        return result;
      }
      case Key::Enter:
        result.commit = input_;
        if (learnableRaw(input_)) {
          result.learned.push_back(WordKey{Lang::German, asciiLowerCopy(input_), input_});
        }
        input_.clear();
        candidates_.clear();
        selected_ = 0;
        if (last_ != Lang::English) last_ = Lang::German;
        previous_.clear();
        clearParts();
        return result;
      case Key::Backspace:
        removeLastChar(input_);
        clearParts();
        if (input_.empty()) {
          candidates_.clear();
          selected_ = 0;
        } else {
          refresh();
        }
        return result;
      case Key::Escape:
        input_.clear();
        candidates_.clear();
        selected_ = 0;
        clearParts();
        return result;
      case Key::Left:
        if (selected_ > 0) --selected_;
        return result;
      case Key::Right:
        if (selected_ + 1 < candidates_.size()) ++selected_;
        return result;
      case Key::Tab:
        if (!candidates_.empty()) {
          selected_ = (selected_ + 1) % candidates_.size();
        }
        return result;
      case Key::Up:
      case Key::PageUp: {
        const std::size_t page = pageIndex();
        if (page > 0) selected_ = (page - 1) * kPageSize;
        return result;
      }
      case Key::Down:
      case Key::PageDown: {
        const std::size_t page = pageIndex();
        if (page + 1 < pageCount()) selected_ = (page + 1) * kPageSize;
        return result;
      }
      case Key::Char:
        break;
    }
    return result;
  }

  if (key == Key::Char && isInputLetter(ch)) {
    result.handled = true;
    afterDigit_ = false;
    clearParts();
    appendUtf8(input_, ch);
    refresh();
    return result;
  }

  // Any other key while not composing ends the previous Chinese word.
  previous_.clear();

  if (key == Key::Char && smartSpace_ && afterSpace && isSpaceEatingPunct(ch)) {
    result.handled = true;
    result.deleteBefore = 1;
    result.commit = (englishPunct_ ? utf8Char(ch) : mapPunct(ch, last_)) + " ";
    afterDigit_ = false;
    autoSpace_ = true;  // the next mark goes before the space too ("...", "?!")
    swapped_ = true;
    return result;
  }

  if (key == Key::Space && smartSpace_ && afterSwap) {
    // Typed out of habit after the mark: the space is already there, so it takes its place.
    result.handled = true;
    result.deleteBefore = 1;
    result.commit = " ";
    afterDigit_ = false;
    autoSpace_ = true;
    return result;
  }

  if (key == Key::Char && !englishPunct_ && last_ == Lang::Chinese && isMappedPunct(ch) &&
      !(afterDigit_ && isDigitRulePunct(ch))) {
    result.handled = true;
    result.commit = mapPunct(ch, last_);
    afterDigit_ = false;
    return result;
  }

  if (key == Key::Enter) last_ = Lang::None;
  if (key == Key::Char && isAsciiDigit(ch)) {
    afterDigit_ = true;
  } else {
    afterDigit_ = false;
  }
  return result;
}

}  // namespace mk
