// Candidate queries between the input method, which is loaded into every
// application, and one background server that owns the dictionaries.
#pragma once

#include "mk/engine.h"
#include "mk/session.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mk::win {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxMessage = 64 * 1024;
constexpr std::size_t kMaxBefore = Session::kMaxBefore;

struct Request {
  Lang last = Lang::None;
  std::uint32_t limit = 0;
  std::string input;
  std::string previous;
  bool knowsEnglish = false;  // the client understands Lang::English
  std::string before;  // Context::before, only with knowsEnglish; at most kMaxBefore bytes
};

// Little endian, starts with a magic number and a version. The decoders accept
// exactly what the encoders produce and reject everything else.
Bytes encodeRequest(const Request& request);
Bytes encodeOldRequest(const Request& request);
bool decodeRequest(const Bytes& data, Request& out);
Bytes encodeResponse(const std::vector<Candidate>& candidates);
bool decodeResponse(const Bytes& data, std::vector<Candidate>& out);

struct WordsRequest {
  enum class Kind : std::uint8_t { Learn = 1, Remove = 2, Pin = 3 };  // servers before Pin refuse it
  Kind kind = Kind::Learn;
  std::vector<WordKey> keys;  // Learn: 1..64 keys; Remove, Pin: exactly 1
};
Bytes encodeWords(const WordsRequest& request);
bool decodeWords(const Bytes& data, WordsRequest& out);  // strict like the others; lang Chinese/German only; text/code 1..kMaxWordBytes, valid UTF-8; the text of a phrase up to kMaxPhraseBytes
Bytes encodeWordsResult(bool ok);
bool decodeWordsResult(const Bytes& data, bool& out);

Bytes encodeSettingsRequest();
bool decodeSettingsRequest(const Bytes& data);  // exactly what the encoder makes

struct Prefs {
  bool englishPunct = false;
};
Bytes encodePrefsRequest();
bool decodePrefsRequest(const Bytes& data);           // exactly what the encoder makes
Bytes encodePrefs(const Prefs& prefs);                // the answer
bool decodePrefs(const Bytes& data, Prefs& out);      // strict: exact size, flag byte 0 or 1

struct WordsHandler {  // called on server threads; must be thread-safe
  std::function<bool(const std::vector<WordKey>&)> learn;
  std::function<bool(const WordKey&)> remove;
  std::function<bool(const WordKey&)> pin;  // a phrase key, see UserWords::addPhrase
};

// Pipe of the current user's logon session.
std::wstring defaultPipeName();

// Client. Never throws and never blocks longer than about `timeoutMs` per
// query. Returns an empty list if the server is missing, slow or answers with
// garbage, and reconnects by itself later.
class PipeSource : public CandidateSource {
 public:
  explicit PipeSource(std::wstring pipeName = defaultPipeName(), std::uint32_t timeoutMs = 100);
  ~PipeSource() override;
  std::vector<Candidate> query(std::string_view input, std::size_t limit, Lang last) override;
  std::vector<Candidate> query(std::string_view input, std::size_t limit, const Context& context) override;
  // Whether the last query got an answer in time: if not, asking again later may help.
  bool answered() const;
  void learn(const std::vector<WordKey>& keys);
  bool remove(const WordKey& key);
  bool pin(const WordKey& key);
  bool openSettings();
  bool prefs(Prefs& out);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Serves queries until stop(). Only the current user may connect, including
// from sandboxed applications.
class PipeServer {
 public:
  // The engine must outlive the server and must not be used elsewhere.
  explicit PipeServer(Engine& engine, std::wstring pipeName = defaultPipeName(), WordsHandler words = {},
                      std::function<bool()> openSettings = {}, std::function<Prefs()> prefs = {});
  ~PipeServer();

  // False if another server already owns the name or the pipe cannot be made.
  bool start();
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
