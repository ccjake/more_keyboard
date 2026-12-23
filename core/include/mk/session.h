// Key handling shared by all front ends. Has no platform dependency.
#pragma once

#include "mk/engine.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mk {

// Where a session gets its candidates from.
class CandidateSource {
 public:
  virtual ~CandidateSource() = default;
  // An empty result means "not available"; it must not throw.
  virtual std::vector<Candidate> query(std::string_view input, std::size_t limit, Lang last) = 0;
  // Default: the older query, with the language from the context.
  virtual std::vector<Candidate> query(std::string_view input, std::size_t limit, const Context& context) {
    return query(input, limit, context.last);
  }
};

enum class Key {
  Char,  // any character the key produces, passed as a code point
  Space,
  Enter,
  Backspace,
  Escape,
  Left,
  Right,
  Up,
  Down,
  PageUp,
  PageDown,
  Tab
};

struct KeyResult {
  // False: the application must get the key as if there were no input method.
  bool handled = false;
  // Text to insert now (UTF-8). It comes before the remaining composition.
  std::string commit;
  // Words the user chose with this key, for UserWords::learn (the front end
  // skips this in fields that must not learn). See docs/ARCHITECTURE.md.
  std::vector<WordKey> learned;
  // Characters (one UTF-16 unit each) to delete before the cursor first, before `commit`.
  // Only with setSmartSpace(true): punctuation right after a German or English word's own
  // space changes places with it ("Haus " and a comma: delete 1, commit ", "). They must be
  // spaces; if the text there is something else, delete nothing and leave out the space
  // `commit` ends with.
  std::size_t deleteBefore = 0;
  // Not empty: the characters to delete must be these instead of spaces, the digits a phrase
  // takes the place of. If the text there is something else, delete nothing.
  std::string deleteText;
};

class Session {
 public:
  static constexpr std::size_t kPageSize = 5;
  static constexpr std::size_t kMaxInput = 64;  // bytes
  static constexpr std::size_t kMaxBefore = 256;  // bytes

  // The source must outlive the session.
  explicit Session(CandidateSource& source);

  KeyResult onKey(Key key, char32_t ch = 0);

  // Same decision as onKey(...).handled, without changing anything.
  bool wouldHandle(Key key, char32_t ch = 0) const;

  // While composing: whether this digit belongs to the input, because the code of a phrase
  // goes on with it. Then onKey adds it; other digits choose a candidate or do nothing.
  bool takesDigit(char32_t ch) const;

  // While not composing, after a digit went to the application: phrases whose whole code stands
  // before the cursor. `before` is that text, with the digit. The digits are not part of a
  // composition: they stay unless takeSuggestion() is called. The next key ends the suggestions.
  bool suggest(std::string_view before);
  const std::vector<Candidate>& suggestions() const { return suggestions_; }
  const std::string& suggestedFor() const { return suggestedFor_; }  // the code as it was typed
  void dropSuggestions();
  KeyResult takeSuggestion(std::size_t index);

  // Takes the candidate at `index` on the current page, as a click does.
  KeyResult choose(std::size_t index);

  // For a touch keyboard: takes the candidate at `index` in candidates().
  KeyResult chooseAny(std::size_t index);

  // Commits the whole input with the best candidates, as punctuation does.
  KeyResult finish();

  // For UserWords::addPhrase: puts the candidate at `index` in candidates() first whenever the
  // same input is typed; UserWords::remove takes that back. Its lang is None if it cannot be done.
  WordKey pinKey(std::size_t index) const;

  // The candidates may have changed (a word was removed): query them again.
  // The selection goes back to the first candidate.
  void requery();

  // What stands before the cursor in the text field (UTF-8), so that the language
  // written there goes first. Call it before the key that starts a composition, every
  // time: it stays until the next call or reset(). Empty if the field cannot be read;
  // then the language of the last committed word counts. Only the end is kept.
  void setBefore(std::string_view text);

  // Focus moved or the application ended the composition: forget everything.
  void reset();
  // While composing, '-' and '=' turn to the previous and next page instead of
  // ending the composition. Off at first (Windows turns it on).
  void setPageKeys(bool on) { pageKeys_ = on; }
  // Punctuation stays as typed (no Chinese full-width marks). Off at first.
  void setEnglishPunct(bool on) { englishPunct_ = on; }
  // Every German or English word the user takes gets a space after it (always). With smart
  // space on, . , ? ! : ; ) typed right after that space replace it ("Haus ." -> "Haus.")
  // through KeyResult::deleteBefore; front ends that cannot delete leave it off (the default).
  void setSmartSpace(bool on) { smartSpace_ = on; }

  bool composing() const { return !input_.empty(); }
  const std::string& input() const { return input_; }
  std::vector<Candidate> page() const;
  const std::vector<Candidate>& candidates() const { return candidates_; }  // all pages
  std::size_t selected() const { return selected_ % kPageSize; }  // on the page
  std::size_t pageIndex() const { return selected_ / kPageSize; }
  std::size_t pageCount() const;

 private:
  void refresh();
  std::string take(KeyResult& result, std::size_t index);
  void moveOn(const Candidate& chosen);
  void remember(KeyResult& result, const Candidate& cand, bool explicitChoice);
  void finishParts(KeyResult& result);
  void clearParts();
  void autoSpace(KeyResult& result, Lang lang);

  CandidateSource* source_;
  std::string input_;
  std::vector<Candidate> candidates_;
  std::size_t selected_ = 0;  // in candidates_
  // A code that starts with digits, such as 1dz: the digits are in the text already, only the
  // rest is composed. The first `joined_` candidates replace the digits too.
  std::string digits_;
  std::size_t joined_ = 0;
  std::vector<Candidate> suggestions_;
  std::string suggestedFor_;
  Lang last_ = Lang::None;
  std::string previous_;  // last committed Chinese candidate, or empty
  std::string before_;  // see setBefore; grows with the parts of a composition
  bool afterDigit_ = false;
  bool pageKeys_ = false;
  bool englishPunct_ = false;
  bool smartSpace_ = false;
  bool autoSpace_ = false;  // the last commit ended with the space after a German or English word
  bool swapped_ = false;    // and that space has just moved behind a punctuation mark
  std::vector<WordKey> parts_;
  std::vector<char> partExplicit_;
};

}  // namespace mk
