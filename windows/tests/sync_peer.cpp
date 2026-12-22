// A device for tests with Android: mk_sync_peer <folder> [port]. Listens on
// 127.0.0.1, accepts every pairing and answers every text and sends every
// image back with one byte more. Learned words: it starts with "Windowswort", and answers the word 躺平 with "Zurück". Every line of its
// input is copied. Not a test itself.
#include "crypto_cng.h"
#include "device_store.h"
#include "sync_node.h"
#include "word_store.h"

#include <algorithm>

#include <windows.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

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
  cb.image = [&](mk::sync::Bytes image) {
    std::cout << "image " << image.size() << std::endl;
    image.push_back(0);
    node->localImage(std::make_shared<const mk::sync::Bytes>(std::move(image)));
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
  mk::win::WordStore words(std::wstring(argv[1]) + L"\\peer.words", store.self().device.id, *crypto);
  words.learn({{mk::Lang::German, "windowswort", "Windowswort"}});
  node = std::make_unique<mk::win::SyncNode>(*crypto, store, cb, &words);
  words.setListener([&] { node->wordsChanged(); });
  if (!node->start("127.0.0.1", static_cast<std::uint16_t>(argc > 2 ? _wtoi(argv[2]) : 0))) return 1;
  std::cout << "port " << node->port() << std::endl;
  std::thread([&] {
    for (std::string line; std::getline(std::cin, line);) node->localText(line, false);
  }).detach();
  bool answered = false;
  for (int i = 0;; ++i) {
    if (i % 300 == 0) node->allowPairing(true);  // ends by itself after two minutes
    if (!answered) {
      const auto t = words.liveTexts();
      if (std::find(t.begin(), t.end(), "躺平") != t.end()) {
        answered = true;
        std::cout << "word 躺平" << std::endl;
        words.learn({{mk::Lang::German, "zurück", "Zurück"}});
      }
    }
    Sleep(200);
  }
}
