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

struct Candidate {
  std::string text;
  Lang lang = Lang::None;
  // Number of input bytes this candidate replaces, counted from the start.
  // The front end keeps the rest of the input as the next composition.
  std::size_t consumed = 0;
  // Higher is better. Only comparable within one query.
  double score = 0.0;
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

  // Language of the text committed last. It shifts the order of candidates
  // when the input is a good match in both languages.
  void setLastLang(Lang lang);

  // Best candidates first, at most `limit`, with no duplicate texts.
  std::vector<Candidate> query(std::string_view input, std::size_t limit = 9) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk
