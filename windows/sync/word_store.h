// Learned words of this user, in a file encrypted for the current Windows user.
#pragma once

#include "mk/engine.h"
#include "mk/sync.h"
#include "mk/user_words.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace mk::win {

using Bytes = mk::sync::Bytes;

// Thread-safe. Changes count at once; the file is written right after, on a thread of its own,
// because a slow disk must not hold up the thread that answers the queries.
class WordStore {
 public:
  WordStore(std::wstring path, std::string selfId, mk::sync::Crypto& crypto);
  ~WordStore();  // writes what is left
  WordStore(const WordStore&) = delete;
  WordStore& operator=(const WordStore&) = delete;
  void flush();  // waits until everything so far is written
  bool learn(const std::vector<WordKey>& keys);
  bool remove(const WordKey& key);
  bool addPhrase(const WordKey& key);  // see UserWords::addPhrase; remove takes it away
  bool forgetLearned();     // the phrases stay
  bool removeAllPhrases();  // the learned words stay
  std::vector<UserWords::Phrase> phrases() const;
  std::vector<std::string> liveTexts() const;
  bool removed(const WordKey& key) const;
  std::optional<Bytes> pending(const std::string& peer) const;  // nullopt: nothing
  struct Received {
    bool valid = false;
    bool changed = false;
    Bytes reply;
  };
  Received receive(const std::string& peer, const Bytes& message);
  bool forget(const std::string& peer);
  void attach(Engine& engine);                     // gets the words now and after every change
  void setListener(std::function<void()> onLocal);  // after learn/remove that changed something, outside the lock

 private:
  bool change(const std::function<bool(UserWords&)>& apply);
  void load();
  void saveLocked();  // hands the words to the thread
  void saveLoop();
  bool writeFile(const UserWords& words) const;
  void applyToEnginesLocked() const;
  std::uint64_t nowMs() const;

  std::wstring path_;
  std::string selfId_;
  mk::sync::Crypto& crypto_;
  mutable std::mutex mu_;
  UserWords words_;
  std::vector<Engine*> engines_;
  std::function<void()> listener_;
  std::condition_variable saveCv_;
  std::uint64_t changes_ = 0;  // guarded by mu_, as the next two
  std::uint64_t saved_ = 0;
  bool stop_ = false;
  std::thread saver_;  // last: it uses the others
};

}  // namespace mk::win
