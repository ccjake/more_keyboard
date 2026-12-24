// Public interface of the mixed-language engine. All strings are UTF-8.
#pragma once

#include <cstddef>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mk {

enum class Lang { None, Chinese, German, Raw, English };  // English last: the numbers are stored and sent

// Which languages give candidates. English is off at first.
struct Languages {
  bool chinese = true;
  bool german = true;
  bool english = false;
  bool operator==(const Languages& o) const {
    return chinese == o.chinese && german == o.german && english == o.english;
  }
  bool operator!=(const Languages& o) const { return !(*this == o); }
};

// How Chinese is typed. Xiaohe (小鹤双拼): every syllable is two keys, "ui" is shi, "vs" is zhong.
enum class PinyinScheme { Full, Xiaohe };

// The text committed before the input, for ranking. Empty: no context.
struct Context {
  Lang last = Lang::None;
  std::string previous;  // the last committed Chinese word, or empty
  // What stands before the input in the text field, whoever wrote it. The languages
  // in it decide the order; `last` counts only a little then. Empty: only `last` counts.
  std::string before;
};

// A word as the user dictionary knows it.
struct WordKey {
  Lang lang = Lang::None;  // Chinese or German (Latin words, also English and raw, count as German)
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
  // German, English and Raw are stored as Latin words, so older devices still
  // understand the sync messages.
  WordKey key() const {
    return {lang == Lang::Chinese ? Lang::Chinese : (lang == Lang::None ? Lang::None : Lang::German), code, text};
  }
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

  // Same rules as loadGerman. Apostrophes in the words are kept ("don't").
  bool loadEnglish(std::istream& in, std::string* error = nullptr);

  // Which languages give candidates. Safe while another thread queries. All
  // off: ignored. Default: Chinese and German.
  void setLanguages(const Languages& languages);
  Languages languages() const;

  // One scheme at a time; codes of words stay full pinyin in both. In double pinyin only the
  // last syllable may be unfinished, and nothing is guessed from initials or swapped letters.
  // Safe while another thread queries. Default: Full.
  void setPinyinScheme(PinyinScheme scheme);
  PinyinScheme pinyinScheme() const;

  // How likely Chinese words follow each other, a file made by tools/build_lm.py.
  // Without it sentences are ranked by the words alone. Call it after loadPinyin,
  // which drops the model loaded before. A damaged file changes nothing.
  bool loadLanguageModel(std::istream& in, std::string* error = nullptr);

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
