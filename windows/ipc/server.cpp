#include "ipc.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mk::win {
namespace {

constexpr DWORD kMaxClients = 250;  // every program that is typed in keeps one; Windows allows 254 pipes
constexpr DWORD kMaxInstances = kMaxClients + 1;
constexpr ULONG_PTR kIoKey = 0;
constexpr ULONG_PTR kStopKey = 1;
constexpr DWORD kAppClientAccess = FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES |
                                   FILE_WRITE_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE;

bool copyUserSid(std::vector<BYTE>& out) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  DWORD needed = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
  if (needed == 0) {
    CloseHandle(token);
    return false;
  }
  std::vector<BYTE> buf(needed);
  if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
    CloseHandle(token);
    return false;
  }
  CloseHandle(token);
  PSID sid = reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid;
  const DWORD len = GetLengthSid(sid);
  out.resize(len);
  return CopySid(len, out.data(), sid) != FALSE;
}

struct PipeSecurity {
  std::vector<BYTE> userSid;
  PSID appSid = nullptr;
  PSID lowSid = nullptr;
  std::vector<BYTE> daclBuf;
  std::vector<BYTE> saclBuf;
  SECURITY_DESCRIPTOR sd{};
  SECURITY_ATTRIBUTES sa{};
  bool ready = false;

  PipeSecurity() = default;
  PipeSecurity(const PipeSecurity&) = delete;
  PipeSecurity& operator=(const PipeSecurity&) = delete;

  ~PipeSecurity() {
    if (appSid) FreeSid(appSid);
    if (lowSid) FreeSid(lowSid);
  }

  bool init() {
    if (ready) return true;
    if (appSid) {
      FreeSid(appSid);
      appSid = nullptr;
    }
    if (lowSid) {
      FreeSid(lowSid);
      lowSid = nullptr;
    }
    if (!copyUserSid(userSid)) return false;

    SID_IDENTIFIER_AUTHORITY appAuth = SECURITY_APP_PACKAGE_AUTHORITY;
    if (!AllocateAndInitializeSid(&appAuth, 2, SECURITY_APP_PACKAGE_BASE_RID,
                                  SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE, 0, 0, 0, 0, 0, 0, &appSid)) {
      return false;
    }
    SID_IDENTIFIER_AUTHORITY labelAuth = SECURITY_MANDATORY_LABEL_AUTHORITY;
    if (!AllocateAndInitializeSid(&labelAuth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0,
                                  &lowSid)) {
      return false;
    }

    const DWORD userAce = sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(userSid.data());
    const DWORD appAce = sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(appSid);
    daclBuf.assign(sizeof(ACL) + userAce + appAce, 0);
    PACL dacl = reinterpret_cast<PACL>(daclBuf.data());
    if (!InitializeAcl(dacl, static_cast<DWORD>(daclBuf.size()), ACL_REVISION)) return false;
    if (!AddAccessAllowedAce(dacl, ACL_REVISION, FILE_ALL_ACCESS, userSid.data())) return false;
    if (!AddAccessAllowedAce(dacl, ACL_REVISION, kAppClientAccess, appSid)) return false;

    const DWORD labelAce =
        sizeof(SYSTEM_MANDATORY_LABEL_ACE) - sizeof(DWORD) + GetLengthSid(lowSid);
    saclBuf.assign(sizeof(ACL) + labelAce, 0);
    PACL sacl = reinterpret_cast<PACL>(saclBuf.data());
    if (!InitializeAcl(sacl, static_cast<DWORD>(saclBuf.size()), ACL_REVISION)) return false;
    if (!AddMandatoryAce(sacl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, lowSid)) {
      return false;
    }

    if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) return false;
    if (!SetSecurityDescriptorDacl(&sd, TRUE, dacl, FALSE)) return false;
    if (!SetSecurityDescriptorSacl(&sd, TRUE, sacl, FALSE)) return false;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    ready = true;
    return true;
  }
};

enum class Op { Connect, Read, Write };

struct Conn;

struct Io {
  OVERLAPPED ov{};
  Op op = Op::Connect;
  Conn* conn = nullptr;
};

struct Conn {
  HANDLE pipe = INVALID_HANDLE_VALUE;
  Io io;
  Bytes in;
  Bytes out;
  bool listening = false;
  bool client = false;

  Conn() { io.conn = this; }
};

}  // namespace

std::wstring defaultPipeName() {
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);

  std::vector<BYTE> userSid;
  if (!copyUserSid(userSid)) return {};
  LPWSTR sidText = nullptr;
  if (!ConvertSidToStringSidW(userSid.data(), &sidText) || !sidText) return {};
  std::wstring name = L"\\\\.\\pipe\\more_keyboard.";
  name += std::to_wstring(session);
  name += L'.';
  name += sidText;
  LocalFree(sidText);
  return name;
}

struct PipeServer::Impl {
  Engine& engine;
  std::wstring name;
  WordsHandler words;
  std::function<bool()> openSettings;
  std::function<Prefs()> prefs;
  PipeSecurity security;
  HANDLE iocp = nullptr;
  std::thread worker;
  std::mutex mu;
  bool running = false;
  bool stopping = false;
  bool firstInstance = true;
  DWORD pending = 0;
  DWORD clients = 0;
  Conn* listener = nullptr;
  std::vector<std::unique_ptr<Conn>> conns;

  Impl(Engine& e, std::wstring pipeName, WordsHandler handler, std::function<bool()> settings,
       std::function<Prefs()> prefsHandler)
      : engine(e),
        name(std::move(pipeName)),
        words(std::move(handler)),
        openSettings(std::move(settings)),
        prefs(std::move(prefsHandler)) {}

  ~Impl() { stop(); }

  void closeIocp() {
    if (iocp) {
      CloseHandle(iocp);
      iocp = nullptr;
    }
  }

  HANDLE createPipe(bool first) {
    DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first) openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    const DWORD pipeMode = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    return CreateNamedPipeW(name.c_str(), openMode, pipeMode, kMaxInstances,
                            static_cast<DWORD>(kMaxMessage), static_cast<DWORD>(kMaxMessage), 0,
                            &security.sa);
  }

  Conn* addConn(HANDLE pipe, bool listeningNow) {
    auto conn = std::make_unique<Conn>();
    conn->pipe = pipe;
    conn->listening = listeningNow;
    Conn* raw = conn.get();
    conns.push_back(std::move(conn));
    return raw;
  }

  void destroyConn(Conn* conn) {
    if (!conn) return;
    if (listener == conn) listener = nullptr;
    if (conn->client) {
      conn->client = false;
      if (clients > 0) --clients;
    }
    if (conn->pipe != INVALID_HANDLE_VALUE) {
      DisconnectNamedPipe(conn->pipe);
      CloseHandle(conn->pipe);
      conn->pipe = INVALID_HANDLE_VALUE;
    }
    for (auto it = conns.begin(); it != conns.end(); ++it) {
      if (it->get() == conn) {
        conns.erase(it);
        break;
      }
    }
  }

  bool associate(HANDLE pipe) {
    return CreateIoCompletionPort(pipe, iocp, kIoKey, 0) != nullptr;
  }

  bool startConnect(Conn* conn) {
    ZeroMemory(&conn->io.ov, sizeof(OVERLAPPED));
    conn->io.op = Op::Connect;
    conn->io.conn = conn;
    ++pending;
    const BOOL ok = ConnectNamedPipe(conn->pipe, &conn->io.ov);
    if (ok) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_IO_PENDING) return true;
    if (err == ERROR_PIPE_CONNECTED) {
      if (PostQueuedCompletionStatus(iocp, 0, kIoKey, &conn->io.ov)) return true;
      --pending;
      return false;
    }
    --pending;
    return false;
  }

  bool startRead(Conn* conn) {
    conn->in.assign(kMaxMessage, 0);
    ZeroMemory(&conn->io.ov, sizeof(OVERLAPPED));
    conn->io.op = Op::Read;
    conn->io.conn = conn;
    ++pending;
    const BOOL ok =
        ReadFile(conn->pipe, conn->in.data(), static_cast<DWORD>(conn->in.size()), nullptr, &conn->io.ov);
    if (ok) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_IO_PENDING || err == ERROR_MORE_DATA) return true;
    --pending;
    return false;
  }

  bool startWrite(Conn* conn) {
    ZeroMemory(&conn->io.ov, sizeof(OVERLAPPED));
    conn->io.op = Op::Write;
    conn->io.conn = conn;
    ++pending;
    const BOOL ok = WriteFile(conn->pipe, conn->out.data(), static_cast<DWORD>(conn->out.size()), nullptr,
                              &conn->io.ov);
    if (ok) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_IO_PENDING) return true;
    --pending;
    return false;
  }

  bool ensureListener() {
    if (stopping || listener) return true;
    if (conns.size() >= kMaxInstances) return true;
    HANDLE pipe = createPipe(firstInstance);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    firstInstance = false;
    if (!associate(pipe)) {
      CloseHandle(pipe);
      return false;
    }
    Conn* conn = addConn(pipe, true);
    listener = conn;
    if (!startConnect(conn)) {
      destroyConn(conn);
      return false;
    }
    return true;
  }

  void drop(Conn* conn) {
    destroyConn(conn);
    if (!stopping) ensureListener();
  }

  void handleRequest(Conn* conn, DWORD bytes) {
    if (bytes == 0 || bytes > kMaxMessage) {
      drop(conn);
      return;
    }
    conn->in.resize(bytes);
    Request req;
    if (decodeRequest(conn->in, req)) {
      std::vector<Candidate> cands = engine.query(req.input, req.limit, Context{req.last, req.previous, req.before});
      if (!req.knowsEnglish) {
        // An old DLL rejects the whole answer if a language is unknown.
        for (Candidate& c : cands) {
          if (c.lang == Lang::English) c.lang = Lang::German;
        }
      }
      conn->out = encodeResponse(cands);
      if (conn->out.empty() || conn->out.size() > kMaxMessage || !startWrite(conn)) drop(conn);
      return;
    }
    if (decodeSettingsRequest(conn->in)) {
      bool ok = false;
      try {
        if (openSettings) ok = openSettings();
      } catch (...) {
        ok = false;
      }
      conn->out = encodeWordsResult(ok);
      if (conn->out.empty() || conn->out.size() > kMaxMessage || !startWrite(conn)) drop(conn);
      return;
    }
    if (decodePrefsRequest(conn->in)) {
      Prefs answer;
      try {
        if (prefs) answer = prefs();
      } catch (...) {
        answer = Prefs{};
      }
      conn->out = encodePrefs(answer);
      if (conn->out.empty() || conn->out.size() > kMaxMessage || !startWrite(conn)) drop(conn);
      return;
    }
    WordsRequest wordsReq;
    if (!decodeWords(conn->in, wordsReq)) {
      drop(conn);
      return;
    }
    bool ok = false;
    try {
      if (wordsReq.kind == WordsRequest::Kind::Learn) {
        if (words.learn) ok = words.learn(wordsReq.keys);
      } else if (wordsReq.kind == WordsRequest::Kind::Pin) {
        if (words.pin) ok = words.pin(wordsReq.keys.front());
      } else if (words.remove) {
        ok = words.remove(wordsReq.keys.front());
      }
    } catch (...) {
      ok = false;
    }
    conn->out = encodeWordsResult(ok);
    if (conn->out.empty() || conn->out.size() > kMaxMessage || !startWrite(conn)) drop(conn);
  }

  void onComplete(BOOL ok, DWORD bytes, Io* io) {
    Conn* conn = io->conn;
    if (stopping) return;
    if (!ok) {
      drop(conn);
      return;
    }
    switch (io->op) {
      case Op::Connect:
        conn->listening = false;
        conn->client = true;
        ++clients;
        if (listener == conn) listener = nullptr;
        if (!startRead(conn)) {
          drop(conn);
          return;
        }
        ensureListener();
        break;
      case Op::Read:
        handleRequest(conn, bytes);
        break;
      case Op::Write:
        if (bytes != conn->out.size() || !startRead(conn)) drop(conn);
        break;
    }
  }

  void cancelAll() {
    for (auto& conn : conns) {
      if (conn->pipe != INVALID_HANDLE_VALUE) CancelIoEx(conn->pipe, nullptr);
    }
  }

  void closeAll() {
    while (!conns.empty()) destroyConn(conns.back().get());
    listener = nullptr;
    clients = 0;
  }

  void drain() {
    stopping = true;
    cancelAll();
    while (pending > 0) {
      DWORD bytes = 0;
      ULONG_PTR key = 0;
      OVERLAPPED* ov = nullptr;
      GetQueuedCompletionStatus(iocp, &bytes, &key, &ov, INFINITE);
      if (ov) --pending;
    }
    closeAll();
  }

  void run() {
    for (;;) {
      DWORD bytes = 0;
      ULONG_PTR key = 0;
      OVERLAPPED* ov = nullptr;
      const BOOL ok = GetQueuedCompletionStatus(iocp, &bytes, &key, &ov, INFINITE);
      if (key == kStopKey) {
        drain();
        return;
      }
      if (!ov) {
        if (!ok) {
          drain();
          return;
        }
        continue;
      }
      --pending;
      Io* io = reinterpret_cast<Io*>(ov);
      onComplete(ok, bytes, io);
    }
  }

  bool start() {
    std::lock_guard<std::mutex> lock(mu);
    if (running) return true;
    if (name.empty()) return false;
    if (!security.init()) return false;

    iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    if (!iocp) return false;

    stopping = false;
    firstInstance = true;
    pending = 0;
    clients = 0;
    listener = nullptr;
    conns.clear();

    HANDLE pipe = createPipe(true);
    if (pipe == INVALID_HANDLE_VALUE) {
      closeIocp();
      return false;
    }
    firstInstance = false;
    if (!associate(pipe)) {
      CloseHandle(pipe);
      closeIocp();
      return false;
    }
    Conn* conn = addConn(pipe, true);
    listener = conn;
    if (!startConnect(conn)) {
      destroyConn(conn);
      closeIocp();
      return false;
    }

    try {
      worker = std::thread([this] { run(); });
    } catch (...) {
      stopping = true;
      cancelAll();
      while (pending > 0) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* ov = nullptr;
        GetQueuedCompletionStatus(iocp, &bytes, &key, &ov, INFINITE);
        if (ov) --pending;
      }
      closeAll();
      closeIocp();
      return false;
    }
    running = true;
    return true;
  }

  void stop() {
    std::thread joinable;
    {
      std::lock_guard<std::mutex> lock(mu);
      if (!running) {
        closeAll();
        closeIocp();
        return;
      }
      running = false;
      joinable = std::move(worker);
    }
    if (iocp) PostQueuedCompletionStatus(iocp, 0, kStopKey, nullptr);
    if (joinable.joinable()) joinable.join();
    closeIocp();
  }
};

PipeServer::PipeServer(Engine& engine, std::wstring pipeName, WordsHandler words, std::function<bool()> openSettings,
                       std::function<Prefs()> prefs)
    : impl_(std::make_unique<Impl>(engine, std::move(pipeName), std::move(words), std::move(openSettings),
                                   std::move(prefs))) {}

PipeServer::~PipeServer() {
  if (impl_) impl_->stop();
}

bool PipeServer::start() { return impl_ && impl_->start(); }

void PipeServer::stop() {
  if (impl_) impl_->stop();
}

}  // namespace mk::win
