// Public interface of the mixed-language engine. All strings are UTF-8.
#pragma once

#include <cstddef>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mk {

enum class Lang { None, Chinese, German, Raw };

// The text committed before the input, for ranking. Empty: no context.
struct Context {
  Lang last = Lang::None;
  std::string previous;  // the last committed Chinese word, or empty
};

// A word as the user dictionary knows it.
struct WordKey {
  Lang lang = Lang::None;  // Chinese or German (a word typed as it is counts as German)
  // Chinese: the full pinyin syllables separated by one space ("tang ping"),
  // whatever was typed (abbreviated, swapped letters). German: the word in lower case.
  std::string code;
  std::string text;
  bool operator==(const WordKey& o) const { return lang == o.lang && code == o.code && text == o.text; }
  bool operator!=(const WordKey& o) const { return !(*this == o); }
};

class UserWords;

struct Candidate {
  std::string text;
  Lang lang = Lang::None;
  // Number of input bytes this candidate replaces, counted from the start.
  // The front end keeps the rest of the input as the next composition.
  std::size_t consumed = 0;
  // Higher is better. Only comparable within one query.
  double score = 0.0;
  // See WordKey. Raw: the input in lower case. Session uses it to learn and the
  // front end to remove a candidate.
  std::string code;
  WordKey key() const { return {lang == Lang::Raw ? Lang::German : lang, code, text}; }
};

class Engine {
 public:
  Engine();
  ~Engine();
  Engine(Engine&&) noexcept;
  Engine& operator=(Engine&&) noexcept;

  // One entry per line: text <TAB> pinyin syllables separated by spaces <TAB> count
  // Blank lines and lines starting with '#' are skipped. CRLF is accepted.
  // On a malformed line: returns false, sets *error (if not null) to a message
  // containing the 1-based line number, and leaves the engine unchanged.
  bool loadPinyin(std::istream& in, std::string* error = nullptr);

  // One entry per line: word <TAB> count. Same rules as loadPinyin.
  bool loadGerman(std::istream& in, std::string* error = nullptr);

  // One pair per line: first <TAB> second <TAB> weight. The weight is how many times
  // more often than chance the words are neighbours, in tenths. Same rules as
  // loadPinyin. A pair whose words are not in the pinyin dictionary is skipped.
  // Call it after loadPinyin, which drops the pairs loaded before.
  bool loadBigrams(std::istream& in, std::string* error = nullptr);

  // Language of the text committed last. It shifts the order of candidates
  // when the input is a good match in both languages.
  void setLastLang(Lang lang);

  // Learned words join the candidates; removed ones leave them. The engine keeps
  // its own index of `words`, so the caller may change its copy afterwards. Safe
  // while another thread queries: queries see the old or the new words.
  void setUserWords(const UserWords& words);

  // Best candidates first, at most `limit`, with no duplicate texts.
  // The old query means Context{last set by setLastLang, ""}.
  std::vector<Candidate> query(std::string_view input, std::size_t limit = 9) const;
  std::vector<Candidate> query(std::string_view input, std::size_t limit, const Context& context) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk
