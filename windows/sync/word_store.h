// Learned words of this user, in a file encrypted for the current Windows user.
#pragma once

#include "mk/engine.h"
#include "mk/sync.h"
#include "mk/user_words.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mk::win {

using Bytes = mk::sync::Bytes;

class WordStore {  // thread-safe
 public:
  WordStore(std::wstring path, std::string selfId, mk::sync::Crypto& crypto);
  bool learn(const std::vector<WordKey>& keys);
  bool remove(const WordKey& key);
  bool addPhrase(const WordKey& key);  // see UserWords::addPhrase; remove takes it away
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
  bool saveLocked() const;
  void applyToEnginesLocked() const;
  std::uint64_t nowMs() const;

  std::wstring path_;
  std::string selfId_;
  mk::sync::Crypto& crypto_;
  mutable std::mutex mu_;
  UserWords words_;
  std::vector<Engine*> engines_;
  std::function<void()> listener_;
};

}  // namespace mk::win
