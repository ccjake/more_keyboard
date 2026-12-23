// Words the user taught the keyboard, and dictionary words the user removed.
// Shared by all devices of a group. No files, threads or clocks: the caller
// stores save(), passes the time and moves the sync messages.
#pragma once

#include "mk/engine.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mk {

inline constexpr std::size_t kMaxUserWords = 20000;     // live words; the least used go first
inline constexpr std::size_t kMaxRemovedWords = 10000;  // remembered removals; the oldest go first
inline constexpr std::uint32_t kMaxWordWeight = 1000;
inline constexpr std::size_t kMaxWordBytes = 64;        // text and code, each (UTF-8)
inline constexpr std::size_t kMaxWordsMessage = 200 * 1024;
inline constexpr std::size_t kMaxPhrases = 1000;
inline constexpr std::size_t kMaxPhraseBytes = 600;      // text of a phrase (UTF-8)
inline constexpr std::size_t kMaxPhraseCodeBytes = 48;

class UserWords {
 public:
  using Bytes = std::vector<std::uint8_t>;

  struct Word {
    WordKey key;
    std::uint32_t weight = 0;  // how often it was chosen, at most kMaxWordWeight
  };

  // `selfId`: this device, 32 lower case hex digits. It decides between two
  // changes with the same time stamp.
  explicit UserWords(std::string selfId);
  // The result of save(). Nothing if it is damaged or `selfId` is not valid.
  static std::optional<UserWords> load(std::string selfId, const Bytes& stored);
  Bytes save() const;

  // These return true if something changed: store it, and send pending() to the
  // connected members. `nowMs`: milliseconds since 1970, from the caller's clock.

  // A word was used (Session's KeyResult::learned). New: weight 1; known: +1.
  // A removed word becomes live again. Refused: Lang other than Chinese and
  // German, empty or too long text or code, text or code not valid UTF-8.
  bool learn(const WordKey& key, std::uint64_t nowMs);
  // From the candidate list: a learned word is removed, a dictionary word is
  // hidden. Both are remembered, so that other devices do not bring it back.
  bool remove(const WordKey& key, std::uint64_t nowMs);
  // Removes every learned word, so that the candidates are those of the dictionaries again.
  // Leaves the phrases alone.
  bool forgetLearned(std::uint64_t nowMs);

  // Phrases: text the user put on a code of letters and digits. Typing exactly that code offers it
  // first, whichever languages are on. A candidate the user put first is one too.
  struct Phrase {
    std::string code;  // folded, see phraseCode
    std::string text;
    std::size_t consumed = 0;  // bytes of the input it replaces; 0: all
  };
  // In lower case. Empty if it cannot be a code: letters (also äöüß), digits and, after the first,
  // apostrophes. Devices from before digits (v0.20.1; as the first: v0.21.0) store and pass on such a phrase, but do not offer it.
  static std::string phraseCode(std::string_view typed);
  static bool validPhraseText(std::string_view text);
  // Phrases travel as words with a code that starts with '=', which older devices store and
  // pass on. This is the key for addPhrase and remove; its lang is None if something is not valid.
  static WordKey phraseKey(std::string_view code, std::string_view text, std::size_t consumed = 0);
  static bool isPhrase(const WordKey& key) { return !key.code.empty() && key.code.front() == '='; }
  // The newest phrase of a code goes first; adding one again makes it the newest. False: not
  // a phrase key, or there are kMaxPhrases. remove() takes one away, whatever it replaces.
  bool addPhrase(const WordKey& key, std::uint64_t nowMs);
  std::vector<Phrase> phrases() const;  // newest first
  bool removeAllPhrases(std::uint64_t nowMs);

  // These leave the phrases out.
  std::vector<Word> words() const;          // live words, in no particular order
  bool removed(const WordKey& key) const;  // removed or hidden, and not learned again since
  std::size_t size() const;                 // live words

  // Sync with another member of the group. Every change, here or merged from
  // another device, is passed on to every member until it acknowledges it.

  // The next message for `peer`: changes it has not acknowledged, at most
  // kMaxWordsMessage bytes. Empty: nothing to send. Changes that came from
  // `peer` itself are not sent back to it.
  Bytes pending(const std::string& peer) const;

  struct Receive {
    bool valid = false;    // false: nothing changed; the message was damaged
    bool changed = false;  // store it; send pending() to the other connected members
    Bytes reply;           // send to `peer` (the acknowledgement); may be empty
  };
  // A message from `peer`: changes (merged: the newer change of a word wins), or
  // an acknowledgement (then send pending(peer) again: there may be more).
  Receive receive(const std::string& peer, const Bytes& message);

  // A device left the group: forget what was sent to it.
  bool forget(const std::string& peer);

  friend class Engine;

 private:
  struct Record {
    WordKey key;
    std::uint32_t weight = 0;
    bool live = true;
    std::uint64_t stamp = 0;  // when it was changed, see clock_
    std::string origin;       // the device that changed it
    std::uint64_t seq = 0;    // local order of arrival, for pending()
    std::string via;          // the member it came from; empty if changed here
  };
  struct PhrasePart;
  static bool parsePhrase(const WordKey& key, PhrasePart& out);
  void put(const WordKey& key, bool live, std::uint64_t nowMs);
  bool removePhrase(const WordKey& key, std::uint64_t nowMs);
  bool removeAll(bool phrases, std::uint64_t nowMs);
  void dropOverflow();

  std::string self_;
  std::uint64_t clock_ = 0;  // newest stamp known; a new stamp is max(now, clock_ + 1)
  std::uint64_t seq_ = 0;
  std::vector<Record> records_;
  std::map<std::string, std::uint64_t> acked_;  // per member: seq it has acknowledged
};

}  // namespace mk
