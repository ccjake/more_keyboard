// Reads, writes and watches the Windows clipboard. Text only.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace mk::win {

struct ClipboardText {
  std::string text;        // UTF-8, empty if there is no text
  bool sensitive = false;  // the program asked not to record or share it
};

class Clipboard {
 public:
  // `changed` runs on the thread that created the object, which must pump
  // messages. It is not called for texts written by `write`.
  explicit Clipboard(std::function<void(const ClipboardText&)> changed);
  ~Clipboard();
  Clipboard(const Clipboard&) = delete;
  Clipboard& operator=(const Clipboard&) = delete;

  bool ok() const;  // false if watching could not start
  bool write(const std::string& text);

  // For data formats, separate from the clipboard so that it can be tested.
  static bool isSensitive(const std::function<bool(const wchar_t* format)>& has,
                          const std::function<DWORD(const wchar_t* format)>& value);

  struct Impl;  // public only for the window procedure

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
