// A device for tests with Android: mk_sync_peer <folder> [port]. Listens on
// 127.0.0.1, accepts every pairing and answers every text. Not a test itself.
#include "crypto_cng.h"
#include "device_store.h"
#include "sync_node.h"

#include <windows.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  auto crypto = mk::win::makeCrypto();
  if (!crypto) return 1;
  mk::win::DeviceStore store(std::wstring(argv[1]) + L"\\peer", *crypto);
  std::unique_ptr<mk::win::SyncNode> node;
  mk::win::SyncCallbacks cb;
  cb.text = [&](const std::string& text) {
    std::cout << "text " << text.size() << std::endl;
    node->localText("Windows: " + text, false);
  };
  cb.code = [&](std::uint64_t id, const std::string& code, const mk::sync::Device&) {
    std::cout << "code " << code << std::endl;
    node->answer(id, true);
  };
  cb.pairingEnded = [&](std::uint64_t, bool ok) {
    std::cout << "pairing " << ok << std::endl;
    node->allowPairing(true);
  };
  cb.devicesChanged = [&] { std::cout << "connected " << node->connected().size() << std::endl; };
  node = std::make_unique<mk::win::SyncNode>(*crypto, store, cb);
  if (!node->start("127.0.0.1", static_cast<std::uint16_t>(argc > 2 ? _wtoi(argv[2]) : 0))) return 1;
  std::cout << "port " << node->port() << std::endl;
  for (;;) {
    node->allowPairing(true);  // ends by itself after two minutes
    Sleep(60000);
  }
}
