// Candidate queries between the input method, which is loaded into every
// application, and one background server that owns the dictionaries.
#pragma once

#include "mk/engine.h"
#include "mk/session.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mk::win {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxMessage = 64 * 1024;

struct Request {
  Lang last = Lang::None;
  std::uint32_t limit = 0;
  std::string input;
};

// Little endian, starts with a magic number and a version. The decoders accept
// exactly what the encoders produce and reject everything else.
Bytes encodeRequest(const Request& request);
bool decodeRequest(const Bytes& data, Request& out);
Bytes encodeResponse(const std::vector<Candidate>& candidates);
bool decodeResponse(const Bytes& data, std::vector<Candidate>& out);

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

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Serves queries until stop(). Only the current user may connect, including
// from sandboxed applications.
class PipeServer {
 public:
  // The engine must outlive the server and must not be used elsewhere.
  explicit PipeServer(Engine& engine, std::wstring pipeName = defaultPipeName());
  ~PipeServer();

  // False if another server already owns the name or the pipe cannot be made.
  bool start();
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
