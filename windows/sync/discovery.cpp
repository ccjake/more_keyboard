#include "discovery.h"

#include "mk/sync.h"

#include <windows.h>
#include <windns.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "dnsapi.lib")

namespace mk::win {
namespace {

constexpr wchar_t kServiceType[] = L"_more-keyboard._tcp.local";
constexpr wchar_t kServiceSuffix[] = L"._more-keyboard._tcp.local";
constexpr int kMaxResolves = 32;
constexpr std::chrono::seconds kWait{3};  // the system may never answer
constexpr std::chrono::seconds kResolveTime{20};
constexpr std::chrono::milliseconds kCallbackEnd{100};
constexpr std::chrono::milliseconds kCleanEvery{200};

bool dnsPendingOrOk(DWORD status) {
  return status == ERROR_SUCCESS || status == static_cast<DWORD>(DNS_REQUEST_PENDING);
}

void freeRecords(PDNS_RECORD records) {
  if (records != nullptr) DnsFree(records, DnsFreeRecordList);
}

void freeInstance(PDNS_SERVICE_INSTANCE instance) {
  if (instance != nullptr) DnsServiceFreeInstance(instance);
}

bool validIdWide(const std::wstring& id) {
  if (id.size() != 32) return false;
  for (wchar_t c : id) {
    const bool hex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
    if (!hex) return false;
  }
  return true;
}

std::string idToUtf8(const std::wstring& id) {
  std::string out(32, '0');
  for (std::size_t i = 0; i < 32; ++i) out[i] = static_cast<char>(id[i]);
  return out;
}

bool isControlWide(wchar_t c) {
  return c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F);
}

void appendUtf8(std::string& out, std::uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string nameToUtf8(const std::wstring& name) {
  std::string out;
  out.reserve(name.size());
  for (std::size_t i = 0; i < name.size(); ++i) {
    const wchar_t c = name[i];
    if (isControlWide(c)) continue;
    if (c >= 0xD800 && c <= 0xDBFF) {
      if (i + 1 < name.size()) {
        const wchar_t d = name[i + 1];
        if (d >= 0xDC00 && d <= 0xDFFF) {
          const std::uint32_t cp =
              0x10000u + ((static_cast<std::uint32_t>(c) - 0xD800u) << 10) +
              (static_cast<std::uint32_t>(d) - 0xDC00u);
          appendUtf8(out, cp);
          ++i;
          continue;
        }
      }
      continue;  // half a pair: drop it, keep valid UTF-8
    }
    if (c >= 0xDC00 && c <= 0xDFFF) continue;
    appendUtf8(out, static_cast<std::uint32_t>(c));
  }
  return out;
}

std::string cutUtf8(std::string text, std::size_t maxBytes) {
  if (text.size() <= maxBytes) return text;
  std::size_t n = maxBytes;
  while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
  text.resize(n);
  return text;
}

bool privateOrLinkLocal(std::uint32_t ip) {
  const unsigned a = (ip >> 24) & 0xFFu;
  const unsigned b = (ip >> 16) & 0xFFu;
  if (a == 10) return true;
  if (a == 172 && b >= 16 && b <= 31) return true;
  if (a == 192 && b == 168) return true;
  if (a == 169 && b == 254) return true;
  return false;
}

std::string ipv4Text(std::uint32_t ip) {
  char buf[16];
  const unsigned a = (ip >> 24) & 0xFFu;
  const unsigned b = (ip >> 16) & 0xFFu;
  const unsigned c = (ip >> 8) & 0xFFu;
  const unsigned d = ip & 0xFFu;
  int n = 0;
  auto put = [&](unsigned v) {
    if (v >= 100) buf[n++] = static_cast<char>('0' + v / 100);
    if (v >= 10) buf[n++] = static_cast<char>('0' + (v / 10) % 10);
    buf[n++] = static_cast<char>('0' + v % 10);
  };
  put(a);
  buf[n++] = '.';
  put(b);
  buf[n++] = '.';
  put(c);
  buf[n++] = '.';
  put(d);
  buf[n] = '\0';
  return std::string(buf, static_cast<std::size_t>(n));
}

std::uint32_t swap32(std::uint32_t v) {
  return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v & 0x00FF0000u) >> 8) |
         ((v & 0xFF000000u) >> 24);
}

bool wideEqualI(const wchar_t* a, const wchar_t* b) {
  if (a == nullptr || b == nullptr) return false;
  return _wcsicmp(a, b) == 0;
}

const wchar_t* txtValue(const DNS_SERVICE_INSTANCE& inst, const wchar_t* key) {
  if (inst.keys == nullptr || inst.values == nullptr) return nullptr;
  for (DWORD i = 0; i < inst.dwPropertyCount; ++i) {
    if (wideEqualI(inst.keys[i], key)) return inst.values[i];
  }
  return nullptr;
}

std::wstring idFromInstanceName(const wchar_t* instance) {
  if (instance == nullptr) return {};
  const std::size_t suffix = wcslen(kServiceSuffix);
  const std::size_t n = wcslen(instance);
  if (n <= suffix) return {};
  if (_wcsicmp(instance + (n - suffix), kServiceSuffix) != 0) return {};
  return std::wstring(instance, n - suffix);
}

bool utf8ToWide(const std::string& text, std::wstring& out) {
  out.clear();
  if (text.empty()) return true;
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0);
  if (n <= 0) return false;
  out.resize(static_cast<std::size_t>(n));
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                             out.data(), n) == n;
}

std::wstring localHostName() {
  DWORD n = 0;
  GetComputerNameExW(ComputerNameDnsHostname, nullptr, &n);
  std::wstring name;
  if (n > 0) {
    name.assign(n, L'\0');
    DWORD size = n;
    if (GetComputerNameExW(ComputerNameDnsHostname, name.data(), &size) != FALSE) {
      name.resize(size);
    } else {
      name.clear();
    }
  }
  if (name.empty()) name = L"more-keyboard";
  name += L".local";
  return name;
}

struct State;

struct Cookie {
  std::shared_ptr<State> state;
  std::wstring query;
  DNS_SERVICE_RESOLVE_REQUEST resolveReq{};
  DNS_SERVICE_CANCEL resolveCancel{};
  DNS_SERVICE_BROWSE_REQUEST browseReq{};
  DNS_SERVICE_CANCEL browseCancel{};
  // Of a resolve, guarded by State::mu:
  bool resolve = false;
  bool issued = false;     // DnsServiceResolve has returned, resolveCancel is valid
  bool cancelled = false;
  bool done = false;       // its callback has been called
  std::chrono::steady_clock::time_point since{};  // started, then done
};

struct State {
  std::mutex mu;
  std::condition_variable cv;
  bool active = false;
  std::recursive_mutex callMu;  // held while `found` runs, taken before mu
  bool calling = false;         // guarded by callMu
  std::function<void(const FoundDevice&)> found;
  std::string ownId;
  std::wstring ownIdWide;
  std::wstring ownNameWide;
  std::wstring instanceName;
  std::wstring hostName;
  std::uint16_t port = 0;

  PDNS_SERVICE_INSTANCE registered = nullptr;
  DNS_SERVICE_REGISTER_REQUEST registerReq{};
  DNS_SERVICE_REGISTER_REQUEST deregisterReq{};
  DNS_SERVICE_CANCEL registerCancel{};
  DNS_SERVICE_CANCEL deregisterCancel{};
  bool registerPending = false;
  bool deregisterPending = false;

  bool browsePending = false;
  std::shared_ptr<Cookie> browseCookie;

  int resolves = 0;
  std::condition_variable cleanCv;  // for cleanResolves
  std::vector<std::shared_ptr<Cookie>> liveCookies;

  void keep(const std::shared_ptr<Cookie>& cookie) { liveCookies.push_back(cookie); }

  void drop(Cookie* cookie) {
    for (auto it = liveCookies.begin(); it != liveCookies.end(); ++it) {
      if (it->get() == cookie) {
        liveCookies.erase(it);
        return;
      }
    }
  }
};

// Windows keeps some threads for every resolve, also after its answer, until it is
// cancelled, and cancelling inside the callback does not free them. Without this
// mk_server had hundreds of threads after half an hour. Runs until stop() and its last resolve.
void cleanResolves(const std::shared_ptr<State>& state) {
  using Clock = std::chrono::steady_clock;
  Clock::time_point stopped{};
  std::unique_lock<std::mutex> lock(state->mu);
  for (;;) {
    const auto now = Clock::now();
    if (!state->active && stopped == Clock::time_point{}) stopped = now;
    std::vector<std::shared_ptr<Cookie>> cancel;
    bool left = false;
    for (auto it = state->liveCookies.begin(); it != state->liveCookies.end();) {
      const std::shared_ptr<Cookie> cookie = *it;
      if (!cookie->resolve) {
        ++it;
        continue;
      }
      const bool over = cookie->issued && cookie->done && now - cookie->since >= kCallbackEnd;
      const bool late = cookie->issued && !cookie->done && (!state->active || now - cookie->since >= kResolveTime);
      if ((over || late) && !cookie->cancelled) {
        cookie->cancelled = true;
        cancel.push_back(cookie);
      }
      if (over) {
        it = state->liveCookies.erase(it);
      } else {
        left = true;
        ++it;
      }
    }
    if (!cancel.empty()) {
      lock.unlock();
      for (const auto& cookie : cancel) DnsServiceResolveCancel(&cookie->resolveCancel);
      cancel.clear();
      lock.lock();
      continue;
    }
    if (!state->active && (!left || now - stopped > kWait)) return;
    if (left || !state->active) state->cleanCv.wait_for(lock, kCleanEvery);
    else state->cleanCv.wait(lock);
  }
}

void deliverFound(const std::shared_ptr<State>& state, const FoundDevice& device) {
  std::lock_guard<std::recursive_mutex> call(state->callMu);
  {
    std::lock_guard<std::mutex> lock(state->mu);
    if (!state->active || !state->found || device.id == state->ownId) return;
  }
  state->calling = true;
  try {
    state->found(device);
  } catch (...) {
  }
  state->calling = false;
}

void handleResolved(const std::shared_ptr<State>& state, PDNS_SERVICE_INSTANCE instance) {
  if (instance == nullptr) return;
  std::wstring idWide;
  std::wstring nameWide;
  const wchar_t* idTxt = txtValue(*instance, L"id");
  const wchar_t* nameTxt = txtValue(*instance, L"name");
  if (idTxt != nullptr) idWide = idTxt;
  if (nameTxt != nullptr) nameWide = nameTxt;
  if (idWide.empty()) idWide = idFromInstanceName(instance->pszInstanceName);
  if (instance->ip4Address == nullptr) return;
  const std::uint32_t host = swap32(*instance->ip4Address);
  FoundDevice device;
  if (!Discovery::parse(idWide, nameWide, host, instance->wPort, device)) return;
  deliverFound(state, device);
}

void WINAPI resolveComplete(DWORD status, PVOID context, PDNS_SERVICE_INSTANCE instance) {
  auto* cookie = static_cast<Cookie*>(context);
  try {
    if (cookie != nullptr && cookie->state) {
      const std::shared_ptr<State> state = cookie->state;
      if (status == ERROR_SUCCESS) handleResolved(state, instance);
      std::lock_guard<std::mutex> lock(state->mu);
      if (!cookie->done) {
        cookie->done = true;
        cookie->since = std::chrono::steady_clock::now();
        if (state->resolves > 0) --state->resolves;
        state->cleanCv.notify_all();
      }
    }
  } catch (...) {
  }
  freeInstance(instance);
}

void startResolve(const std::shared_ptr<State>& state, const std::wstring& instanceName) {
  if (instanceName.empty()) return;
  std::shared_ptr<Cookie> cookie;
  {
    std::lock_guard<std::mutex> lock(state->mu);
    if (!state->active) return;
    if (state->resolves >= kMaxResolves) return;
    cookie = std::make_shared<Cookie>();
    cookie->state = state;
    cookie->query = instanceName;
    cookie->resolveReq.Version = DNS_QUERY_REQUEST_VERSION1;
    cookie->resolveReq.InterfaceIndex = 0;
    cookie->resolveReq.QueryName = cookie->query.data();
    cookie->resolveReq.pResolveCompletionCallback = resolveComplete;
    cookie->resolveReq.pQueryContext = cookie.get();
    cookie->resolveCancel.reserved = nullptr;
    cookie->resolve = true;
    cookie->since = std::chrono::steady_clock::now();
    ++state->resolves;
    state->keep(cookie);
  }
  const DNS_STATUS st = DnsServiceResolve(&cookie->resolveReq, &cookie->resolveCancel);
  std::lock_guard<std::mutex> lock(state->mu);
  if (dnsPendingOrOk(st)) {
    cookie->issued = true;
    state->cleanCv.notify_all();
  } else {
    if (state->resolves > 0) --state->resolves;
    state->drop(cookie.get());
  }
}

void WINAPI browseComplete(DWORD status, PVOID context, PDNS_RECORD records) {
  auto* cookie = static_cast<Cookie*>(context);
  std::shared_ptr<State> state;
  try {
    if (cookie != nullptr) state = cookie->state;
    std::vector<std::wstring> names;
    if (state && status == ERROR_SUCCESS && records != nullptr) {
      std::lock_guard<std::mutex> lock(state->mu);
      if (state->active) {
        for (PDNS_RECORD rec = records; rec != nullptr; rec = rec->pNext) {
          if (rec->wType != DNS_TYPE_PTR) continue;
          const wchar_t* host = rec->Data.PTR.pNameHost;
          if (host == nullptr || host[0] == L'\0') continue;
          names.emplace_back(host);
        }
      }
    }
    freeRecords(records);
    records = nullptr;
    if (state) {
      for (const auto& name : names) startResolve(state, name);
      if (status == ERROR_CANCELLED) {  // the last call for this search
        std::lock_guard<std::mutex> lock(state->mu);
        state->drop(cookie);
      }
    }
  } catch (...) {
    freeRecords(records);
  }
}

void WINAPI registerComplete(DWORD status, PVOID context, PDNS_SERVICE_INSTANCE instance) {
  auto* cookie = static_cast<Cookie*>(context);
  try {
    if (cookie != nullptr && cookie->state) {
      const std::shared_ptr<State> state = cookie->state;  // drop() frees the cookie
      std::lock_guard<std::mutex> lock(state->mu);
      state->registerPending = false;
      state->cv.notify_all();
      state->drop(cookie);
    }
  } catch (...) {
  }
  (void)status;
  freeInstance(instance);
}

void WINAPI deregisterComplete(DWORD status, PVOID context, PDNS_SERVICE_INSTANCE instance) {
  auto* cookie = static_cast<Cookie*>(context);
  PDNS_SERVICE_INSTANCE registered = nullptr;
  try {
    if (cookie != nullptr && cookie->state) {
      const std::shared_ptr<State> state = cookie->state;  // drop() frees the cookie
      std::lock_guard<std::mutex> lock(state->mu);
      state->deregisterPending = false;
      registered = state->registered;
      state->registered = nullptr;
      state->drop(cookie);
      state->cv.notify_all();
    }
  } catch (...) {
  }
  (void)status;
  freeInstance(instance);
  freeInstance(registered);
}

bool beginBrowse(const std::shared_ptr<State>& state) {
  auto cookie = std::make_shared<Cookie>();
  cookie->state = state;
  {
    std::lock_guard<std::mutex> lock(state->mu);
    state->browseCookie = cookie;
    cookie->browseReq = {};
    cookie->browseReq.Version = DNS_QUERY_REQUEST_VERSION1;
    cookie->browseReq.InterfaceIndex = 0;
    cookie->browseReq.QueryName = kServiceType;
    cookie->browseReq.pBrowseCallback = browseComplete;
    cookie->browseReq.pQueryContext = cookie.get();
    cookie->browseCancel = {};
    state->keep(cookie);
  }
  const DNS_STATUS st = DnsServiceBrowse(&cookie->browseReq, &cookie->browseCancel);
  if (!dnsPendingOrOk(st)) {
    std::lock_guard<std::mutex> lock(state->mu);
    state->browseCookie.reset();
    state->drop(cookie.get());
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(state->mu);
    state->browsePending = true;
  }
  return true;
}

void cancelBrowse(const std::shared_ptr<State>& state) {
  std::shared_ptr<Cookie> cookie;
  {
    std::lock_guard<std::mutex> lock(state->mu);
    if (!state->browsePending) return;
    cookie = state->browseCookie;
    state->browsePending = false;
  }
  if (cookie) DnsServiceBrowseCancel(&cookie->browseCancel);
}

}  // namespace

struct Discovery::Impl {
  std::function<void(const FoundDevice&)> found;
  std::shared_ptr<State> state;  // a new one for every start()
};

Discovery::Discovery(std::function<void(const FoundDevice&)> found) {
  try {
    impl_ = std::make_unique<Impl>();
    impl_->found = std::move(found);
  } catch (...) {
    impl_.reset();
  }
}

Discovery::~Discovery() {
  try {
    stop();
  } catch (...) {
  }
}

bool Discovery::start(const std::string& id, const std::string& name, std::uint16_t port) {
  try {
    if (!impl_) return false;
    stop();
    if (id.size() != 32 || port == 0) return false;
    for (unsigned char c : id) {
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      if (!hex) return false;
    }
    auto state = std::make_shared<State>();
    state->found = impl_->found;
    std::wstring idWide(id.begin(), id.end());
    std::wstring nameWide;
    if (!utf8ToWide(name, nameWide)) nameWide.clear();
    std::wstring host = localHostName();
    std::wstring instance = idWide + kServiceSuffix;

    PDNS_SERVICE_INSTANCE constructed = nullptr;
    {
      PCWSTR keys[2] = {L"id", L"name"};
      PCWSTR values[2] = {idWide.c_str(), nameWide.c_str()};
      constructed = DnsServiceConstructInstance(instance.c_str(), host.c_str(), nullptr, nullptr, port, 0,
                                                0, 2, keys, values);
    }
    if (constructed == nullptr) return false;

    impl_->state = state;
    auto regCookie = std::make_shared<Cookie>();
    regCookie->state = state;
    {
      std::lock_guard<std::mutex> lock(state->mu);
      state->ownId = id;
      state->ownIdWide = idWide;
      state->ownNameWide = nameWide;
      state->instanceName = instance;
      state->hostName = host;
      state->port = port;
      state->registered = constructed;
      state->registerReq = {};
      state->registerReq.Version = DNS_QUERY_REQUEST_VERSION1;
      state->registerReq.InterfaceIndex = 0;
      state->registerReq.pServiceInstance = constructed;
      state->registerReq.pRegisterCompletionCallback = registerComplete;
      state->registerReq.pQueryContext = regCookie.get();
      state->registerReq.hCredentials = nullptr;
      state->registerReq.unicastEnabled = FALSE;
      state->registerCancel = {};
      state->registerPending = true;
      state->active = true;
      state->keep(regCookie);
    }

    std::thread([state] {
      try {
        cleanResolves(state);
      } catch (...) {
      }
    }).detach();  // ends by itself after stop()

    const DWORD rst = DnsServiceRegister(&state->registerReq, &state->registerCancel);
    if (!dnsPendingOrOk(rst)) {
      std::lock_guard<std::mutex> lock(state->mu);
      state->active = false;
      state->cleanCv.notify_all();
      state->registerPending = false;
      state->drop(regCookie.get());
      freeInstance(state->registered);
      state->registered = nullptr;
      return false;
    }

    if (!beginBrowse(state)) {
      stop();
      return false;
    }
    return true;
  } catch (...) {
    try {
      stop();
    } catch (...) {
    }
    return false;
  }
}

void Discovery::stop() {
  try {
    if (!impl_ || !impl_->state) return;
    auto state = std::move(impl_->state);
    impl_->state.reset();
    {
      std::lock_guard<std::mutex> lock(state->mu);
      state->active = false;
      state->cleanCv.notify_all();
    }
    cancelBrowse(state);
    bool inside = false;  // called from `found`: must not wait for the system
    {
      std::lock_guard<std::recursive_mutex> call(state->callMu);
      inside = state->calling;
    }

    auto cookie = std::make_shared<Cookie>();
    cookie->state = state;
    {
      std::unique_lock<std::mutex> lock(state->mu);
      if (!inside) state->cv.wait_for(lock, kWait, [&] { return !state->registerPending; });
      if (state->registered == nullptr) return;
      state->deregisterReq = state->registerReq;
      state->deregisterReq.pRegisterCompletionCallback = deregisterComplete;
      state->deregisterReq.pQueryContext = cookie.get();
      state->deregisterCancel = {};
      state->deregisterPending = true;
      state->keep(cookie);
    }
    const DWORD st = DnsServiceDeRegister(&state->deregisterReq, &state->deregisterCancel);
    std::unique_lock<std::mutex> lock(state->mu);
    if (!dnsPendingOrOk(st)) {
      state->deregisterPending = false;
      freeInstance(state->registered);
      state->registered = nullptr;
      state->drop(cookie.get());
    } else if (!inside) {
      state->cv.wait_for(lock, kWait, [&] { return !state->deregisterPending; });
    }
  } catch (...) {
  }
}

void Discovery::refresh() {
  try {
    if (!impl_ || !impl_->state) return;
    auto state = impl_->state;
    {
      std::lock_guard<std::mutex> lock(state->mu);
      if (!state->active) return;
    }
    cancelBrowse(state);
    {
      std::lock_guard<std::mutex> lock(state->mu);
      if (!state->active) return;
    }
    beginBrowse(state);
  } catch (...) {
  }
}

bool Discovery::parse(const std::wstring& id, const std::wstring& name, std::uint32_t ip4HostOrder,
                      std::uint16_t port, FoundDevice& out) {
  try {
    if (!validIdWide(id) || port == 0 || !privateOrLinkLocal(ip4HostOrder)) return false;
    FoundDevice device;
    device.id = idToUtf8(id);
    device.name = cutUtf8(nameToUtf8(name), mk::sync::kMaxName);
    device.address = ipv4Text(ip4HostOrder);
    device.port = port;
    out = std::move(device);
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace mk::win
