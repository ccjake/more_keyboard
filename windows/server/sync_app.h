// Clipboard sync in the background process: tray icon, menu, pairing window.
#pragma once

#include <windows.h>

#include <memory>
#include <string>

namespace mk::win {

class SyncApp {
 public:
  // `folder` holds the settings and the device store. Must be used on one
  // thread that pumps messages. Without a working tray or network the rest of
  // the process goes on.
  explicit SyncApp(std::wstring folder);
  ~SyncApp();
  bool dialogMessage(MSG& msg);  // keys in the pairing window; true: already handled
  SyncApp(const SyncApp&) = delete;
  SyncApp& operator=(const SyncApp&) = delete;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
