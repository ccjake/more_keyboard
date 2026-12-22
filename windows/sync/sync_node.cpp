#include "sync_node.h"

#include "word_store.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mstcpip.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mk::win {
namespace {

constexpr int kMaxIncoming = 16;
constexpr int kMaxIncomingNotReady = 4;
constexpr std::size_t kMaxPending = 2u * 1024u * 1024u;
constexpr std::size_t kImageAhead = 256 * 1024;  // of an image, queued before the socket takes more
constexpr ULONGLONG kConnectHandshakeMs = 10000;
constexpr ULONGLONG kPairHandshakeMs = 10000;
constexpr ULONGLONG kCodeWaitMs = 120000;
constexpr ULONGLONG kAllowPairingMs = 120000;
constexpr ULONGLONG kLargerIdWaitMs = 3000;
constexpr DWORD kKeepAliveMs = 30000;
constexpr DWORD kKeepAliveIntervalMs = 5000;
// An unanswered text ends the connection after kUnansweredSec. One sent within kUnsureMs of
// the end may not have arrived (the phone left the WLAN) and is sent again. A proper
// close proves nothing either: it can come from something in between.
constexpr DWORD kUnansweredSec = 30;
constexpr ULONGLONG kUnsureMs = 60000;
constexpr int kBackoffSec[] = {2, 5, 15, 60};
constexpr ULONGLONG kCloseWaitMs = 5000;
constexpr std::size_t kMaxFound = 64;

void wipeBytes(mk::sync::Bytes& data) {
  if (!data.empty()) SecureZeroMemory(data.data(), data.size());
  data.clear();
}

void wipeString(std::string& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size());
  text.clear();
}

void wipeEvent(mk::sync::Event& event) {
  wipeString(event.text);
  wipeBytes(event.data);
}

ULONGLONG nowMs() { return GetTickCount64(); }
constexpr ULONGLONG kOldProtocolMs = 10 * 60 * 1000;

bool parseIpv4(const std::string& address, in_addr& out) {
  return InetPtonA(AF_INET, address.c_str(), &out) == 1;
}

void setNonBlocking(SOCKET s) {
  u_long mode = 1;
  ioctlsocket(s, FIONBIO, &mode);
}

void setNoDelayAndKeepAlive(SOCKET s) {
  BOOL nodelay = TRUE;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
  BOOL keep = TRUE;
  setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keep), sizeof(keep));
  tcp_keepalive alive{};
  alive.onoff = 1;
  alive.keepalivetime = kKeepAliveMs;
  alive.keepaliveinterval = kKeepAliveIntervalMs;
  DWORD bytes = 0;
  WSAIoctl(s, SIO_KEEPALIVE_VALS, &alive, sizeof(alive), nullptr, 0, &bytes, nullptr, nullptr);
  DWORD unanswered = kUnansweredSec;
  setsockopt(s, IPPROTO_TCP, TCP_MAXRT, reinterpret_cast<const char*>(&unanswered), sizeof(unanswered));
}

std::string ipv4ToString(const in_addr& addr) {
  char buf[INET_ADDRSTRLEN] = {};
  if (InetNtopA(AF_INET, &addr, buf, static_cast<DWORD>(INET_ADDRSTRLEN)) == nullptr) return {};
  return std::string(buf);
}

}  // namespace

struct SyncNode::Impl {
  enum class CmdType { AllowPairing, Pair, Answer, DeviceFound, Remove, Leave, LocalText, LocalImage, WordsChanged,
                       SyncWords, SyncImages, Stop };

  struct Command {
    CmdType type = CmdType::Stop;
    bool flag = false;
    std::uint64_t pairing = 0;
    std::uint16_t port = 0;
    std::string a;
    std::string b;
    std::shared_ptr<const mk::sync::Bytes> image;
  };

  struct Conn {
    SOCKET sock = INVALID_SOCKET;
    WSAEVENT event = WSA_INVALID_EVENT;
    std::unique_ptr<mk::sync::Channel> channel;
    bool incoming = false;
    bool connecting = false;
    bool started = false;
    bool ready = false;
    bool closed = false;
    bool pairing = false;
    bool pairedSaved = false;
    std::uint64_t pairingId = 0;
    std::string peerId;
    std::string address;
    std::uint16_t port = 0;
    mk::sync::Bytes out;
    std::size_t outAt = 0;
    ULONGLONG deadline = 0;
    ULONGLONG textAt = 0;  // when the last clipboard text or part of an image was sent
    bool closing = false;
    bool closeLost = false;
    int protocol = mk::sync::kProtocolImages;
  };

  struct Found {
    std::string id;
    std::string address;
    std::uint16_t port = 0;
  };

  struct Peer {
    std::string id;
    std::string address;
    std::uint16_t port = 0;
    int backoff = 0;
    ULONGLONG retryAt = 0;
    bool delayConnect = false;
    ULONGLONG delayAt = 0;
  };

  mk::sync::Crypto& crypto;
  DeviceStore& store;
  SyncCallbacks callbacks;
  WordStore* words = nullptr;
  std::atomic<bool> syncWordsOn{true};
  std::atomic<bool> syncImagesOn{true};
  // Members that dropped a connection silently: the protocol before that one, with the time.
  // The newest is tried again later.
  struct Older {
    int protocol = 0;
    ULONGLONG at = 0;
  };
  std::map<std::string, Older> oldProtocol;

  std::mutex cmdMu;
  std::vector<Command> cmds;
  HANDLE wake = nullptr;

  std::mutex lifeMu;
  std::thread worker;
  std::atomic<DWORD> workerTid{0};
  std::atomic<bool> running{false};
  std::atomic<bool> stopRequested{false};
  std::atomic<std::uint16_t> boundPort{0};
  std::atomic<bool> pairingBusy{false};
  std::atomic<std::uint64_t> nextPairingId{1};

  mutable std::mutex connectedMu;
  std::vector<std::string> connectedIds;

  SOCKET listenSock = INVALID_SOCKET;
  WSAEVENT listenEvent = WSA_INVALID_EVENT;
  bool wsaStarted = false;
  mk::sync::Self self;
  mk::sync::ClipboardGate gate;
  std::vector<std::unique_ptr<Conn>> conns;
  std::vector<Peer> peers;
  std::vector<Found> found;
  bool allowPairing = false;
  ULONGLONG allowPairingUntil = 0;
  std::uint64_t livePairing = 0;
  bool livePairingEnded = false;

  Impl(mk::sync::Crypto& c, DeviceStore& s, SyncCallbacks cb, WordStore* w)
      : crypto(c), store(s), callbacks(std::move(cb)), words(w) {}

  bool onWorker() const { return workerTid.load() == GetCurrentThreadId(); }

  void post(Command cmd) {
    {
      std::lock_guard<std::mutex> lock(cmdMu);
      cmds.push_back(std::move(cmd));
      if (wake != nullptr) SetEvent(wake);  // under the lock: stop() closes it
    }
  }

  void refreshConnected() {
    std::vector<std::string> ids;
    for (const auto& conn : conns) {
      if (conn && !conn->closed && conn->ready && !conn->peerId.empty()) ids.push_back(conn->peerId);
    }
    std::lock_guard<std::mutex> lock(connectedMu);
    connectedIds.swap(ids);
  }

  void notifyDevices() {
    refreshConnected();
    if (!callbacks.devicesChanged) return;
    try {
      callbacks.devicesChanged();
    } catch (...) {
    }
  }

  void finishPairing(std::uint64_t id, bool success) {
    if (id == 0 || livePairingEnded) return;
    if (livePairing != 0 && livePairing != id) return;
    livePairingEnded = true;
    livePairing = 0;
    pairingBusy.store(false);
    allowPairing = false;
    allowPairingUntil = 0;
    if (!callbacks.pairingEnded) return;
    try {
      callbacks.pairingEnded(id, success);
    } catch (...) {
    }
  }

  Peer* findPeer(const std::string& id) {
    for (auto& peer : peers) {
      if (peer.id == id) return &peer;
    }
    return nullptr;
  }

  Peer& ensurePeer(const std::string& id) {
    if (Peer* existing = findPeer(id)) return *existing;
    peers.push_back(Peer{});
    peers.back().id = id;
    return peers.back();
  }

  bool isMember(const std::string& id) const { return store.isMember(id); }

  bool hasReady(const std::string& id) const {
    for (const auto& conn : conns) {
      if (conn && !conn->closed && conn->ready && conn->peerId == id) return true;
    }
    return false;
  }

  std::vector<std::string> away() const {
    std::vector<std::string> ids;
    for (const auto& member : store.members()) {
      if (!hasReady(member.id)) ids.push_back(member.id);
    }
    return ids;
  }

  bool hasOutgoingAttempt(const std::string& id) const {
    for (const auto& conn : conns) {
      if (conn && !conn->closed && !conn->incoming && conn->peerId == id) return true;
    }
    return false;
  }

  int incomingCount() const {
    int n = 0;
    for (const auto& conn : conns) {
      if (conn && !conn->closed && conn->incoming) ++n;
    }
    return n;
  }

  int incomingNotReady() const {
    int n = 0;
    for (const auto& conn : conns) {
      if (conn && !conn->closed && conn->incoming && !conn->ready) ++n;
    }
    return n;
  }

  mk::sync::Channel::KeyLookup lookup() {
    DeviceStore* s = &store;
    return [s](const std::string& id, mk::sync::KeyKind kind) { return s->key(id, kind); };
  }

  void closeSocket(Conn& conn) {
    if (conn.sock != INVALID_SOCKET) {
      if (conn.event != WSA_INVALID_EVENT) WSAEventSelect(conn.sock, conn.event, 0);
      closesocket(conn.sock);
      conn.sock = INVALID_SOCKET;
    }
    if (conn.event != WSA_INVALID_EVENT) {
      WSACloseEvent(conn.event);
      conn.event = WSA_INVALID_EVENT;
    }
    wipeBytes(conn.out);
    conn.outAt = 0;
    conn.channel.reset();
  }

  void scheduleRetry(const std::string& id) {
    if (id.empty() || !isMember(id) || hasReady(id) || hasOutgoingAttempt(id)) return;
    Peer* peer = findPeer(id);
    if (peer == nullptr || peer->address.empty() || peer->port == 0) return;
    if (peer->retryAt != 0 || peer->delayConnect) return;
    const int idx = peer->backoff < 4 ? peer->backoff : 3;
    const int wait = kBackoffSec[idx];
    if (peer->backoff < 4) ++peer->backoff;
    peer->retryAt = nowMs() + static_cast<ULONGLONG>(wait) * 1000u;
  }

  int protocolFor(const std::string& id) {
    auto it = oldProtocol.find(id);
    if (id.empty() || it == oldProtocol.end()) return mk::sync::kProtocolImages;
    if (nowMs() - it->second.at >= kOldProtocolMs) {
      oldProtocol.erase(it);
      return mk::sync::kProtocolImages;
    }
    return it->second.protocol;
  }

  void rememberOldProtocol(const std::string& id, int protocol) {
    if (!id.empty()) oldProtocol[id] = Older{protocol, nowMs()};
  }

  // It speaks a newer one after all (a drop was a network hiccup, or it was updated).
  void checkOldProtocol(const Conn& conn) {
    auto it = oldProtocol.find(conn.peerId);
    if (it != oldProtocol.end() && conn.channel && conn.channel->protocol() > it->second.protocol) oldProtocol.erase(it);
  }

  void forgetWords(const std::string& id) {
    if (words == nullptr || id.empty()) return;
    try {
      words->forget(id);
    } catch (...) {
    }
  }

  void sendWordsTo(Conn& conn) {
    if (words == nullptr || !syncWordsOn.load() || conn.closed || !conn.ready || !conn.channel) return;
    if (!conn.channel->words() || conn.peerId.empty()) return;
    std::optional<mk::sync::Bytes> pending;
    try {
      pending = words->pending(conn.peerId);
    } catch (...) {
      return;
    }
    if (!pending || pending->empty()) return;
    handleOutput(conn, conn.channel->sendWords(*pending));
  }

  void sendWordsToReady(const Conn* except) {
    for (auto& slot : conns) {
      if (slot && slot.get() != except) sendWordsTo(*slot);
    }
  }

  void sendClip(Conn& conn, const std::string& text) {
    conn.textAt = nowMs();
    handleOutput(conn, conn.channel->sendText(text));
  }

  void sendImage(Conn& conn, const std::shared_ptr<const mk::sync::Bytes>& image) {
    if (conn.closed || !conn.ready || !conn.channel || !conn.channel->startImage(image)) return;
    pumpImage(conn);
  }

  // As much as the socket takes; the rest when it is writable again. In between texts go out.
  void pumpImage(Conn& conn) {
    while (!conn.closed && conn.ready && conn.channel && conn.channel->imagePending() &&
           conn.out.size() - conn.outAt < kImageAhead) {
      conn.textAt = nowMs();
      handleOutput(conn, conn.channel->sendImagePart());
    }
  }

  // Something newer was copied.
  void dropImages() {
    for (auto& slot : conns) {
      if (slot && !slot->closed && slot->channel) slot->channel->dropImages();
    }
  }

  void dropConn(Conn& conn, bool lost) {
    if (conn.closed) return;
    if (conn.textAt != 0 && nowMs() - conn.textAt < kUnsureMs && isMember(conn.peerId)) gate.lost(conn.peerId);
    const bool wasReady = conn.ready;
    const std::string peerId = conn.peerId;
    const std::uint64_t pairingId = conn.pairingId;
    const bool saved = conn.pairedSaved;
    const bool outgoing = !conn.incoming;
    const bool started = conn.started;
    const bool silent = conn.channel && conn.channel->silent();
    const bool pairing = conn.pairing;
    const int protocol = conn.protocol;
    const std::string address = conn.address;
    const std::uint16_t port = conn.port;
    conn.closed = true;
    conn.ready = false;
    closeSocket(conn);
    // An older device closes at once. Silence until the end of the time says nothing about it.
    const bool silentDrop = outgoing && started && silent && nowMs() < conn.deadline && protocol > mk::sync::kProtocolOld;
    if (silentDrop && pairing && pairingId != 0) {
      if (beginConnect(address, port, true, {}, pairingId, protocol - 1)) return;
      finishPairing(pairingId, false);
      if (wasReady) notifyDevices();
      return;
    }
    if (silentDrop && !pairing) rememberOldProtocol(peerId, protocol - 1);
    if (pairingId != 0) finishPairing(pairingId, saved);
    if (wasReady) notifyDevices();
    if (lost && !peerId.empty() && isMember(peerId) && !hasReady(peerId)) scheduleRetry(peerId);
  }

  void closeAfterSend(Conn& conn, bool lost) {
    if (conn.closed) return;
    if (!flushSend(conn)) {
      dropConn(conn, lost);
      return;
    }
    if (conn.outAt < conn.out.size()) {
      conn.closing = true;
      conn.closeLost = lost;
      conn.ready = false;  // callers report the change
      conn.deadline = nowMs() + kCloseWaitMs;
      return;
    }
    if (conn.sock != INVALID_SOCKET) shutdown(conn.sock, SD_SEND);
    dropConn(conn, lost);
  }

  void rememberFound(const std::string& id, const std::string& address, std::uint16_t port) {
    for (auto& item : found) {
      if (item.id == id) {
        item.address = address;
        item.port = port;
        return;
      }
    }
    if (found.size() >= kMaxFound) found.erase(found.begin());
    found.push_back(Found{id, address, port});
  }

  void forgetPeer(const std::string& id) {
    for (auto it = peers.begin(); it != peers.end(); ++it) {
      if (it->id == id) {
        // The address is of use if the device joins again.
        if (!it->address.empty() && it->port != 0) rememberFound(it->id, it->address, it->port);
        peers.erase(it);
        return;
      }
    }
  }

  void forgetAllPeers() {
    while (!peers.empty()) forgetPeer(std::string(peers.back().id));
  }

  void sendList(Conn& conn) {
    if (conn.closed || !conn.ready || !conn.channel) return;
    mk::sync::Bytes list = store.list();
    if (list.empty()) return;
    handleOutput(conn, conn.channel->sendGroup(list));
  }

  void sendListToReady(const Conn* except) {
    for (auto& slot : conns) {
      if (slot && slot.get() != except) sendList(*slot);
    }
  }

  void dropFormerMembers() {
    for (auto& slot : conns) {
      if (!slot || slot->closed || slot->peerId.empty()) continue;
      if (!isMember(slot->peerId) && (slot->ready || !slot->pairing)) closeAfterSend(*slot, false);
    }
    std::vector<std::string> former;
    for (const auto& peer : peers) {
      if (!isMember(peer.id)) former.push_back(peer.id);
    }
    for (const auto& id : former) {
      forgetWords(id);
      forgetPeer(id);
    }
  }

  void connectRemembered() {
    for (std::size_t i = 0; i < found.size();) {
      if (!isMember(found[i].id)) {
        ++i;
        continue;
      }
      const Found item = found[i];
      found.erase(found.begin() + static_cast<std::ptrdiff_t>(i));
      Peer& peer = ensurePeer(item.id);
      peer.address = item.address;
      peer.port = item.port;
      tryConnectPeer(peer, true);
    }
  }

  bool flushSend(Conn& conn) {
    while (conn.outAt < conn.out.size()) {
      const int n = send(conn.sock, reinterpret_cast<const char*>(conn.out.data() + conn.outAt),
                         static_cast<int>(conn.out.size() - conn.outAt), 0);
      if (n > 0) {
        conn.outAt += static_cast<std::size_t>(n);
        continue;
      }
      if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) return true;
      return false;
    }
    wipeBytes(conn.out);
    conn.outAt = 0;
    return true;
  }

  bool queueSend(Conn& conn, mk::sync::Bytes data) {
    if (data.empty()) return true;
    if (conn.out.size() - conn.outAt + data.size() > kMaxPending) {
      wipeBytes(data);
      return false;
    }
    if (conn.outAt > 0) {
      conn.out.erase(conn.out.begin(), conn.out.begin() + static_cast<std::ptrdiff_t>(conn.outAt));
      conn.outAt = 0;
    }
    conn.out.insert(conn.out.end(), data.begin(), data.end());
    wipeBytes(data);
    return flushSend(conn);
  }

  void replaceOlderReady(Conn& winner) {
    for (auto& slot : conns) {
      if (!slot || slot.get() == &winner || slot->closed || !slot->ready) continue;
      if (slot->peerId == winner.peerId) dropConn(*slot, false);
    }
  }

  void handleOutput(Conn& conn, mk::sync::Output output) {
    if (!queueSend(conn, std::move(output.send))) {
      for (auto& event : output.events) wipeEvent(event);
      dropConn(conn, true);
      return;
    }
    for (auto& event : output.events) {
      if (conn.closed) {
        wipeEvent(event);
        continue;
      }
      switch (event.kind) {
        case mk::sync::Event::Kind::Code: {
          conn.peerId = event.peer.id;
          conn.pairing = true;
          conn.deadline = nowMs() + kCodeWaitMs;
          if (conn.pairingId == 0) {
            bool expected = false;
            if (!pairingBusy.compare_exchange_strong(expected, true)) {
              wipeEvent(event);
              dropConn(conn, false);
              break;
            }
            conn.pairingId = nextPairingId.fetch_add(1);
            livePairing = conn.pairingId;
            livePairingEnded = false;
          }
          if (callbacks.code) {
            try {
              callbacks.code(conn.pairingId, event.text, event.peer);
            } catch (...) {
            }
          }
          break;
        }
        case mk::sync::Event::Kind::Paired: {
          conn.peerId = event.peer.id;
          conn.pairedSaved = store.joined(event.peer, event.data);
          Peer& peer = ensurePeer(conn.peerId);
          if (!conn.address.empty()) peer.address = conn.address;
          if (conn.port != 0) peer.port = conn.port;
          if (!conn.pairedSaved) {
            wipeEvent(event);
            dropConn(conn, false);
            return;
          }
          sendListToReady(&conn);
          notifyDevices();
          break;
        }
        case mk::sync::Event::Kind::Ready: {
          if (!event.peer.id.empty()) conn.peerId = event.peer.id;
          const bool learned = store.seen(event.peer, event.data);
          if (!isMember(conn.peerId)) {  // removed during the handshake
            wipeEvent(event);
            dropConn(conn, false);
            return;
          }
          if (learned) sendListToReady(&conn);
          conn.ready = true;
          Peer& peer = ensurePeer(conn.peerId);
          peer.backoff = 0;
          peer.retryAt = 0;
          peer.delayConnect = false;
          if (!conn.address.empty()) peer.address = conn.address;
          if (!conn.incoming && conn.port != 0) peer.port = conn.port;
          replaceOlderReady(conn);
          if (conn.pairingId != 0) finishPairing(conn.pairingId, conn.pairedSaved);
          checkOldProtocol(conn);
          sendList(conn);
          sendWordsTo(conn);
          if (!conn.closed && conn.channel) {  // what was copied here while it was away
            std::string missed = gate.catchUp(conn.peerId);
            if (!missed.empty()) {
              sendClip(conn, missed);
              wipeString(missed);
            }
            if (syncImagesOn.load() && conn.channel && conn.channel->images() && gate.catchUpImage(conn.peerId)) {
              sendImage(conn, gate.localImage());
            }
          }
          notifyDevices();
          break;
        }
        case mk::sync::Event::Kind::Text: {
          if (gate.onRemote(event.text) && callbacks.text) {
            dropImages();
            try {
              callbacks.text(event.text);
            } catch (...) {
            }
          }
          break;
        }
        case mk::sync::Event::Kind::Image: {
          if (syncImagesOn.load() && gate.onRemoteImage(event.data) && callbacks.image) {
            dropImages();
            try {
              callbacks.image(std::move(event.data));
            } catch (...) {
            }
          }
          break;
        }
        case mk::sync::Event::Kind::Group: {
          const mk::sync::Group::Merge merged = store.merge(conn.peerId, event.data);
          if (!merged.valid) {
            wipeEvent(event);
            dropConn(conn, true);
            return;
          }
          if (merged.left) {
            for (auto& slot : conns) {
              if (slot && !slot->closed) {
                forgetWords(slot->peerId);
                closeAfterSend(*slot, false);
              }
            }
            forgetAllPeers();
            notifyDevices();
            return;
          }
          if (merged.changed) {
            sendListToReady(&conn);
            dropFormerMembers();
            connectRemembered();
            notifyDevices();
          }
          break;
        }
        case mk::sync::Event::Kind::Words: {
          if (words == nullptr || !syncWordsOn.load()) break;
          WordStore::Received got;
          try {
            got = words->receive(conn.peerId, event.data);
          } catch (...) {
            wipeEvent(event);
            dropConn(conn, true);
            return;
          }
          if (!got.valid) {
            wipeEvent(event);
            dropConn(conn, true);
            return;
          }
          const bool ack = !event.data.empty() && event.data[0] == 2;
          if (!got.reply.empty()) handleOutput(conn, conn.channel->sendWords(got.reply));
          if (conn.closed) break;
          if (ack || got.changed) sendWordsTo(conn);
          if (got.changed) sendWordsToReady(&conn);
          break;
        }
        case mk::sync::Event::Kind::Failed:
          wipeEvent(event);
          dropConn(conn, true);
          return;
      }
      wipeEvent(event);
    }
    if (!conn.closed && conn.channel && conn.channel->failed()) dropConn(conn, true);
  }

  bool startChannel(Conn& conn) {
    if (!conn.channel) return false;
    conn.started = true;
    conn.deadline = nowMs() + (conn.pairing ? kPairHandshakeMs : kConnectHandshakeMs);
    handleOutput(conn, conn.channel->start());
    return !conn.closed;
  }

  bool attachSocket(Conn& conn) {
    conn.event = WSACreateEvent();
    if (conn.event == WSA_INVALID_EVENT) return false;
    const long flags = conn.connecting ? (FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE)
                                       : (FD_READ | FD_WRITE | FD_CLOSE);
    if (WSAEventSelect(conn.sock, conn.event, flags) == SOCKET_ERROR) return false;
    setNoDelayAndKeepAlive(conn.sock);
    return true;
  }

  bool beginConnect(const std::string& address, std::uint16_t port, bool pairing,
                    const std::string& peerId, std::uint64_t pairingId,
                    int protocol = mk::sync::kProtocolImages) {
    in_addr addr{};
    if (!parseIpv4(address, addr) || port == 0) return false;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    setNonBlocking(s);
    auto conn = std::make_unique<Conn>();
    conn->sock = s;
    conn->incoming = false;
    conn->connecting = true;
    conn->pairing = pairing;
    conn->pairingId = pairingId;
    conn->peerId = peerId;
    conn->address = address;
    conn->port = port;
    conn->protocol = protocol;
    conn->deadline = nowMs() + (pairing ? kPairHandshakeMs : kConnectHandshakeMs);
    if (!attachSocket(*conn)) {
      closeSocket(*conn);
      return false;
    }
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr = addr;
    const int rc = connect(s, reinterpret_cast<sockaddr*>(&sa), sizeof(sa));
    if (rc == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
      closeSocket(*conn);
      return false;
    }
    if (pairing) {
      conn->channel = std::make_unique<mk::sync::Channel>(mk::sync::Channel::pair(crypto, self, protocol));
    } else {
      conn->channel = std::make_unique<mk::sync::Channel>(
          mk::sync::Channel::connect(crypto, self, peerId, store.keyKind(peerId), lookup(), protocol));
    }
    const bool connectedNow = rc == 0;
    Conn* raw = conn.get();
    conns.push_back(std::move(conn));
    if (connectedNow) {
      raw->connecting = false;
      startChannel(*raw);
    }
    return true;
  }

  void acceptPending() {
    for (;;) {
      sockaddr_in addr{};
      int len = sizeof(addr);
      SOCKET s = accept(listenSock, reinterpret_cast<sockaddr*>(&addr), &len);
      if (s == INVALID_SOCKET) break;
      if (incomingCount() >= kMaxIncoming || incomingNotReady() >= kMaxIncomingNotReady) {
        closesocket(s);
        continue;
      }
      setNonBlocking(s);
      auto conn = std::make_unique<Conn>();
      conn->sock = s;
      conn->incoming = true;
      conn->address = ipv4ToString(addr.sin_addr);
      const bool allow = allowPairing && !pairingBusy.load();
      conn->channel = std::make_unique<mk::sync::Channel>(
          mk::sync::Channel::accept(crypto, self, lookup(), allow));
      if (!attachSocket(*conn)) {
        closeSocket(*conn);
        continue;
      }
      Conn* raw = conn.get();
      conns.push_back(std::move(conn));
      startChannel(*raw);
    }
  }

  void onConnectDone(Conn& conn) {
    int err = 0;
    int len = sizeof(err);
    getsockopt(conn.sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
    conn.connecting = false;
    if (err != 0) {
      dropConn(conn, true);
      return;
    }
    startChannel(conn);
  }

  void onReadable(Conn& conn) {
    char buf[64 * 1024];
    for (;;) {
      const int n = recv(conn.sock, buf, static_cast<int>(sizeof(buf)), 0);
      if (n > 0) {
        if (!conn.started || !conn.channel) {
          dropConn(conn, true);
          SecureZeroMemory(buf, sizeof(buf));
          return;
        }
        handleOutput(conn, conn.channel->receive(reinterpret_cast<const std::uint8_t*>(buf),
                                                 static_cast<std::size_t>(n)));
        SecureZeroMemory(buf, static_cast<std::size_t>(n));
        if (conn.closed) return;
        continue;
      }
      SecureZeroMemory(buf, sizeof(buf));
      if (n == 0) {
        dropConn(conn, true);
        return;
      }
      if (WSAGetLastError() == WSAEWOULDBLOCK) return;
      dropConn(conn, true);
      return;
    }
  }

  void handleSocket(Conn& conn) {
    WSANETWORKEVENTS ev{};
    if (WSAEnumNetworkEvents(conn.sock, conn.event, &ev) == SOCKET_ERROR) {
      dropConn(conn, true);
      return;
    }
    if ((ev.lNetworkEvents & FD_CONNECT) != 0) {
      if (ev.iErrorCode[FD_CONNECT_BIT] != 0) {
        dropConn(conn, true);
        return;
      }
      onConnectDone(conn);
      if (conn.closed) return;
    }
    if ((ev.lNetworkEvents & FD_READ) != 0) {
      onReadable(conn);
      if (conn.closed) return;
    }
    if ((ev.lNetworkEvents & FD_WRITE) != 0) {
      if (!flushSend(conn)) {
        dropConn(conn, true);
        return;
      }
      if (conn.closing && conn.outAt >= conn.out.size()) {
        if (conn.sock != INVALID_SOCKET) shutdown(conn.sock, SD_SEND);
        dropConn(conn, conn.closeLost);
        return;
      }
      pumpImage(conn);
      if (conn.closed) return;
    }
    if ((ev.lNetworkEvents & FD_CLOSE) != 0) {
      onReadable(conn);
      if (!conn.closed) dropConn(conn, true);
    }
  }

  void compact() {
    std::vector<std::unique_ptr<Conn>> keep;
    keep.reserve(conns.size());
    for (auto& conn : conns) {
      if (!conn || conn->closed) {
        if (conn) closeSocket(*conn);
        continue;
      }
      keep.push_back(std::move(conn));
    }
    conns.swap(keep);
  }

  void tryConnectPeer(Peer& peer, bool fromDiscovery) {
    if (peer.address.empty() || peer.port == 0) return;
    if (!isMember(peer.id) || hasReady(peer.id) || hasOutgoingAttempt(peer.id)) return;
    if (fromDiscovery && self.device.id > peer.id) {
      peer.delayConnect = true;
      peer.delayAt = nowMs() + kLargerIdWaitMs;
      peer.retryAt = 0;
      return;
    }
    peer.delayConnect = false;
    peer.retryAt = 0;
    if (!beginConnect(peer.address, peer.port, false, peer.id, 0, protocolFor(peer.id))) scheduleRetry(peer.id);
  }

  void failQueuedPairings() {
    std::vector<Command> leftover;
    {
      std::lock_guard<std::mutex> lock(cmdMu);
      leftover.swap(cmds);
    }
    for (auto& cmd : leftover) {
      if (cmd.type == CmdType::Pair) finishPairing(cmd.pairing, false);
      wipeString(cmd.a);
      wipeString(cmd.b);
    }
    if (livePairing != 0) finishPairing(livePairing, false);
  }

  void processCommand(Command& cmd) {
    switch (cmd.type) {
      case CmdType::Stop:
        stopRequested.store(true);
        break;
      case CmdType::AllowPairing:
        allowPairing = cmd.flag;
        allowPairingUntil = cmd.flag ? nowMs() + kAllowPairingMs : 0;
        break;
      case CmdType::Pair: {
        livePairing = cmd.pairing;
        livePairingEnded = false;
        pairingBusy.store(true);
        if (!beginConnect(cmd.a, cmd.port, true, {}, cmd.pairing)) {
          finishPairing(cmd.pairing, false);
        }
        break;
      }
      case CmdType::Answer: {
        for (auto& slot : conns) {
          if (!slot || slot->closed || slot->pairingId != cmd.pairing || !slot->channel) continue;
          handleOutput(*slot, slot->channel->confirm(cmd.flag));
          break;
        }
        break;
      }
      case CmdType::DeviceFound: {
        if (cmd.a == self.device.id || cmd.a.size() != 32 || cmd.port == 0 || cmd.b.empty()) break;
        if (!isMember(cmd.a)) {
          rememberFound(cmd.a, cmd.b, cmd.port);
          break;
        }
        Peer& peer = ensurePeer(cmd.a);
        if (peer.address != cmd.b || peer.port != cmd.port) peer.backoff = 0;
        peer.address = cmd.b;
        peer.port = cmd.port;
        peer.retryAt = 0;
        if (!hasReady(cmd.a)) tryConnectPeer(peer, true);
        break;
      }
      case CmdType::Remove: {
        if (!store.remove(cmd.a)) break;
        forgetWords(cmd.a);
        sendListToReady(nullptr);
        for (auto& slot : conns) {
          if (slot && !slot->closed && slot->peerId == cmd.a) closeAfterSend(*slot, false);
        }
        forgetPeer(cmd.a);
        notifyDevices();
        break;
      }
      case CmdType::Leave: {
        const bool had = !store.members().empty();
        mk::sync::Bytes farewell = store.leave();
        if (had && !store.members().empty()) {
          wipeBytes(farewell);
          break;
        }
        if (!farewell.empty()) {
          for (auto& slot : conns) {
            if (!slot || slot->closed || !slot->ready || !slot->channel) continue;
            handleOutput(*slot, slot->channel->sendGroup(farewell));
          }
        }
        wipeBytes(farewell);
        for (auto& slot : conns) {
          if (slot && !slot->closed) {
            forgetWords(slot->peerId);
            closeAfterSend(*slot, false);
          }
        }
        forgetAllPeers();
        notifyDevices();
        break;
      }
      case CmdType::LocalImage:
        if (syncImagesOn.load() && gate.onLocalImage(std::move(cmd.image), away())) {
          dropImages();
          const auto image = gate.localImage();
          for (auto& slot : conns) {
            if (slot) sendImage(*slot, image);
          }
        }
        break;
      case CmdType::SyncImages:
        if (!cmd.flag) dropImages();
        break;
      case CmdType::LocalText: {
        std::vector<std::string> missed = away();
        if (gate.onLocal(cmd.a, cmd.flag, std::move(missed))) {
          dropImages();
          for (auto& slot : conns) {
            if (!slot || slot->closed || !slot->ready || !slot->channel) continue;
            sendClip(*slot, cmd.a);
          }
        }
        wipeString(cmd.a);
        break;
      }
      case CmdType::WordsChanged:
        sendWordsToReady(nullptr);
        break;
      case CmdType::SyncWords:
        syncWordsOn.store(cmd.flag);
        if (cmd.flag) sendWordsToReady(nullptr);
        break;
    }
  }

  void processCommands() {
    std::vector<Command> local;
    {
      std::lock_guard<std::mutex> lock(cmdMu);
      local.swap(cmds);
    }
    for (auto& cmd : local) {
      if (stopRequested.load() && cmd.type != CmdType::Stop) {
        if (cmd.type == CmdType::Pair) finishPairing(cmd.pairing, false);
        wipeString(cmd.a);
        wipeString(cmd.b);
        continue;
      }
      processCommand(cmd);
      wipeString(cmd.a);
      wipeString(cmd.b);
    }
  }

  void checkTimers() {
    const ULONGLONG now = nowMs();
    if (allowPairing && allowPairingUntil != 0 && now >= allowPairingUntil) {
      allowPairing = false;
      allowPairingUntil = 0;
    }
    for (auto& slot : conns) {
      if (!slot || slot->closed) continue;
      if (!slot->ready && slot->deadline != 0 && now >= slot->deadline) dropConn(*slot, true);
    }
    for (auto& peer : peers) {
      if (peer.delayConnect && now >= peer.delayAt) {
        peer.delayConnect = false;
        tryConnectPeer(peer, false);
      }
      if (peer.retryAt != 0 && now >= peer.retryAt) {
        peer.retryAt = 0;
        tryConnectPeer(peer, false);
      }
    }
  }

  DWORD waitTimeout() const {
    const ULONGLONG now = nowMs();
    ULONGLONG next = now + 200;
    auto consider = [&](ULONGLONG t) {
      if (t != 0 && t < next) next = t;
    };
    if (allowPairing) consider(allowPairingUntil);
    for (const auto& slot : conns) {
      if (slot && !slot->closed && !slot->ready) consider(slot->deadline);
    }
    for (const auto& peer : peers) {
      if (peer.delayConnect) consider(peer.delayAt);
      consider(peer.retryAt);
    }
    if (next <= now) return 0;
    const ULONGLONG delta = next - now;
    return delta > 200 ? 200 : static_cast<DWORD>(delta);
  }

  void closeAll() {
    for (auto& slot : conns) {
      if (slot) dropConn(*slot, false);
    }
    compact();
    failQueuedPairings();
    if (listenSock != INVALID_SOCKET) {
      if (listenEvent != WSA_INVALID_EVENT) WSAEventSelect(listenSock, listenEvent, 0);
      closesocket(listenSock);
      listenSock = INVALID_SOCKET;
    }
    if (listenEvent != WSA_INVALID_EVENT) {
      WSACloseEvent(listenEvent);
      listenEvent = WSA_INVALID_EVENT;
    }
    peers.clear();
    found.clear();
    allowPairing = false;
    allowPairingUntil = 0;
    livePairing = 0;
    livePairingEnded = false;
    pairingBusy.store(false);
    boundPort.store(0);
    {
      std::lock_guard<std::mutex> lock(connectedMu);
      connectedIds.clear();
    }
    gate = mk::sync::ClipboardGate{};
  }

  void threadMain() {
    workerTid.store(GetCurrentThreadId());
    try {
      while (!stopRequested.load()) {
        processCommands();
        if (stopRequested.load()) break;
        checkTimers();
        compact();

        std::vector<WSAEVENT> events;
        events.reserve(2 + conns.size());
        events.push_back(wake);
        if (listenEvent != WSA_INVALID_EVENT) events.push_back(listenEvent);
        for (auto& slot : conns) {
          if (slot && slot->event != WSA_INVALID_EVENT) events.push_back(slot->event);
        }
        if (events.size() > WSA_MAXIMUM_WAIT_EVENTS) {
          events.resize(WSA_MAXIMUM_WAIT_EVENTS);
        }
        const DWORD wait = WSAWaitForMultipleEvents(static_cast<DWORD>(events.size()), events.data(),
                                                    FALSE, waitTimeout(), FALSE);
        if (stopRequested.load()) break;
        if (wait == WSA_WAIT_FAILED || wait == WSA_WAIT_TIMEOUT) continue;
        const DWORD index = wait - WSA_WAIT_EVENT_0;
        if (index >= events.size()) continue;
        if (index == 0) continue;
        if (listenEvent != WSA_INVALID_EVENT && events[index] == listenEvent) {
          WSANETWORKEVENTS ev{};
          WSAEnumNetworkEvents(listenSock, listenEvent, &ev);
          if ((ev.lNetworkEvents & FD_ACCEPT) != 0) acceptPending();
          continue;
        }
        for (auto& slot : conns) {
          if (slot && !slot->closed && slot->event == events[index]) {
            handleSocket(*slot);
            break;
          }
        }
      }
    } catch (...) {
    }
    try {
      closeAll();
    } catch (...) {
    }
    workerTid.store(0);
    running.store(false);
  }

  bool openListen(const std::string& address, std::uint16_t port) {
    in_addr addr{};
    if (!parseIpv4(address, addr)) return false;
    listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) return false;
    BOOL exclusive = TRUE;
    if (setsockopt(listenSock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR) {
      return false;
    }
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr = addr;
    if (bind(listenSock, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == SOCKET_ERROR) return false;
    if (listen(listenSock, SOMAXCONN) == SOCKET_ERROR) return false;
    sockaddr_in bound{};
    int len = sizeof(bound);
    if (getsockname(listenSock, reinterpret_cast<sockaddr*>(&bound), &len) == SOCKET_ERROR) {
      return false;
    }
    boundPort.store(ntohs(bound.sin_port));
    listenEvent = WSACreateEvent();
    if (listenEvent == WSA_INVALID_EVENT) return false;
    setNonBlocking(listenSock);
    return WSAEventSelect(listenSock, listenEvent, FD_ACCEPT) != SOCKET_ERROR;
  }

  void cleanupStartFail() {
    if (listenSock != INVALID_SOCKET) {
      closesocket(listenSock);
      listenSock = INVALID_SOCKET;
    }
    if (listenEvent != WSA_INVALID_EVENT) {
      WSACloseEvent(listenEvent);
      listenEvent = WSA_INVALID_EVENT;
    }
    if (wake != nullptr) {
      CloseHandle(wake);
      wake = nullptr;
    }
    if (wsaStarted) {
      WSACleanup();
      wsaStarted = false;
    }
    boundPort.store(0);
  }
};

SyncNode::SyncNode(mk::sync::Crypto& crypto, DeviceStore& store, SyncCallbacks callbacks, WordStore* words) {
  try {
    impl_ = std::make_unique<Impl>(crypto, store, std::move(callbacks), words);
  } catch (...) {
  }
}

SyncNode::~SyncNode() {
  try {
    stop();
  } catch (...) {
  }
}

bool SyncNode::start(const std::string& address, std::uint16_t port) {
  try {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->lifeMu);
    if (impl_->worker.joinable()) {
      if (impl_->running.load() && !impl_->stopRequested.load()) return false;
      impl_->worker.join();
    }
    if (impl_->running.load()) return false;
    if (!impl_->store.ok()) return false;
    impl_->self = impl_->store.self();
    if (impl_->self.device.id.size() != 32 || impl_->self.identity.size() != 65 ||
        impl_->self.identity[0] != 4) {
      return false;
    }

    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
    impl_->wsaStarted = true;
    {
      std::lock_guard<std::mutex> cmdLock(impl_->cmdMu);
      if (impl_->wake != nullptr) CloseHandle(impl_->wake);  // left by a stop from a callback
      impl_->cmds.clear();  // nothing from before, above all no Stop
      impl_->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (impl_->wake == nullptr) {
      impl_->cleanupStartFail();
      return false;
    }
    if (!impl_->openListen(address, port)) {
      impl_->cleanupStartFail();
      return false;
    }
    impl_->stopRequested.store(false);
    impl_->allowPairing = false;
    impl_->pairingBusy.store(false);
    impl_->livePairing = 0;
    impl_->livePairingEnded = false;
    impl_->running.store(true);
    try {
      impl_->worker = std::thread([node = impl_.get()]() { node->threadMain(); });
    } catch (...) {
      impl_->running.store(false);
      impl_->cleanupStartFail();
      return false;
    }
    return true;
  } catch (...) {
    return false;
  }
}

void SyncNode::stop() {
  try {
    if (!impl_) return;
    impl_->stopRequested.store(true);
    {
      Impl::Command cmd;
      cmd.type = Impl::CmdType::Stop;
      impl_->post(std::move(cmd));
    }
    if (impl_->onWorker()) return;
    std::lock_guard<std::mutex> lock(impl_->lifeMu);
    if (impl_->worker.joinable()) impl_->worker.join();
    {
      std::lock_guard<std::mutex> cmdLock(impl_->cmdMu);
      if (impl_->wake != nullptr) {
        CloseHandle(impl_->wake);
        impl_->wake = nullptr;
      }
      impl_->cmds.clear();
    }
    if (impl_->wsaStarted) {
      WSACleanup();
      impl_->wsaStarted = false;
    }
    impl_->running.store(false);
    impl_->boundPort.store(0);
  } catch (...) {
  }
}

std::uint16_t SyncNode::port() const {
  try {
    if (!impl_) return 0;
    return impl_->boundPort.load();
  } catch (...) {
    return 0;
  }
}

void SyncNode::allowPairing(bool allow) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::AllowPairing;
    cmd.flag = allow;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

std::uint64_t SyncNode::pair(const std::string& address, std::uint16_t port) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return 0;
    bool expected = false;
    if (!impl_->pairingBusy.compare_exchange_strong(expected, true)) return 0;
    const std::uint64_t id = impl_->nextPairingId.fetch_add(1);
    try {
      Impl::Command cmd;
      cmd.type = Impl::CmdType::Pair;
      cmd.pairing = id;
      cmd.a = address;
      cmd.port = port;
      impl_->post(std::move(cmd));
    } catch (...) {
      impl_->pairingBusy.store(false);
      return 0;
    }
    return id;
  } catch (...) {
    return 0;
  }
}

void SyncNode::answer(std::uint64_t pairing, bool sameCode) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load() || pairing == 0) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::Answer;
    cmd.pairing = pairing;
    cmd.flag = sameCode;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::deviceFound(const std::string& deviceId, const std::string& address,
                           std::uint16_t port) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::DeviceFound;
    cmd.a = deviceId;
    cmd.b = address;
    cmd.port = port;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::remove(const std::string& deviceId) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::Remove;
    cmd.a = deviceId;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::leave() {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::Leave;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::localText(const std::string& text, bool sensitive) {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::LocalText;
    cmd.a = text;
    cmd.flag = sensitive;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::localImage(std::shared_ptr<const mk::sync::Bytes> image) {
  try {
    if (!impl_ || !image || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::LocalImage;
    cmd.image = std::move(image);
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::syncImages(bool enabled) {
  try {
    if (!impl_) return;
    impl_->syncImagesOn.store(enabled);
    if (!impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::SyncImages;
    cmd.flag = enabled;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::wordsChanged() {
  try {
    if (!impl_ || !impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::WordsChanged;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

void SyncNode::syncWords(bool enabled) {
  try {
    if (!impl_) return;
    impl_->syncWordsOn.store(enabled);
    if (!impl_->running.load() || impl_->stopRequested.load()) return;
    Impl::Command cmd;
    cmd.type = Impl::CmdType::SyncWords;
    cmd.flag = enabled;
    impl_->post(std::move(cmd));
  } catch (...) {
  }
}

std::vector<std::string> SyncNode::connected() const {
  try {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lock(impl_->connectedMu);
    return impl_->connectedIds;
  } catch (...) {
    return {};
  }
}

}  // namespace mk::win
