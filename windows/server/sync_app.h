// Clipboard sync in the background process: tray icon, menu, pairing window.
#pragma once

#include "mk/engine.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace mk::win {

class WordStore;

class SyncApp {
 public:
  // `folder` holds the settings and the device store. Must be used on one
  // thread that pumps messages. Without a working tray or network the rest of
  // the process goes on. `words` may be null; it must outlive the app.
  // `onLanguages` and `onScheme` are called once here with the stored choice and after every change.
  explicit SyncApp(std::wstring folder, WordStore* words = nullptr,
                   std::function<void(const mk::Languages&)> onLanguages = {},
                   std::function<void(mk::PinyinScheme)> onScheme = {});
  ~SyncApp();
  void showSettings();           // create or bring the settings window to the front
  bool dialogMessage(MSG& msg);  // keys in the pairing and settings windows; true: already handled
  bool englishPunct() const;     // thread safe: the pipe thread reads it
  mk::Languages languages() const;
  SyncApp(const SyncApp&) = delete;
  SyncApp& operator=(const SyncApp&) = delete;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
