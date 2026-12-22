#include "clipboard.h"

#include "mk/image_transfer.h"
#include "mk/sync.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace mk::win {
namespace {

constexpr wchar_t kClassName[] = L"mk.win.clipboard";
constexpr int kOpenTries = 5;
constexpr DWORD kOpenWaitMs = 10;

void wipeWide(std::wstring& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
  text.clear();
}

void wipeUtf8(std::string& text) {
  if (!text.empty()) SecureZeroMemory(text.data(), text.size());
  text.clear();
}

bool openClipboardRetry(HWND hwnd) {
  for (int i = 0; i < kOpenTries; ++i) {
    if (OpenClipboard(hwnd) != FALSE) return true;
    if (i + 1 < kOpenTries) Sleep(kOpenWaitMs);
  }
  return false;
}

UINT formatId(const wchar_t* name) {
  if (name == nullptr) return 0;
  return RegisterClipboardFormatW(name);
}

bool clipboardHas(const wchar_t* name) {
  const UINT id = formatId(name);
  return id != 0 && IsClipboardFormatAvailable(id) != FALSE;
}

DWORD clipboardDword(const wchar_t* name) {
  const UINT id = formatId(name);
  if (id == 0) return 0;
  HANDLE data = GetClipboardData(id);
  if (data == nullptr) return 0;
  const SIZE_T size = GlobalSize(data);
  if (size < sizeof(DWORD)) return 0;
  const void* locked = GlobalLock(data);
  if (locked == nullptr) return 0;
  DWORD value = 0;
  CopyMemory(&value, locked, sizeof(DWORD));
  GlobalUnlock(data);
  return value;
}

bool wideToUtf8(const std::wstring& wide, std::string& out) {
  out.clear();
  if (wide.empty()) return true;
  const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                    static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return false;
  out.resize(static_cast<std::size_t>(n));
  const int written =
      WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                          out.data(), n, nullptr, nullptr);
  if (written != n) {
    wipeUtf8(out);
    return false;
  }
  return true;
}

bool utf8ToWide(const std::string& text, std::wstring& out) {
  out.clear();
  if (text.empty()) return true;
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0);
  if (n <= 0) return false;
  out.resize(static_cast<std::size_t>(n));
  const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), out.data(), n);
  if (written != n) {
    wipeWide(out);
    return false;
  }
  return true;
}

constexpr wchar_t kPng[] = L"PNG";  // browsers, Office and screenshot tools know this name
constexpr std::size_t kMaxDib = 256u * 1024u * 1024u;

std::size_t hashOf(const mk::sync::Bytes& data) {
  return std::hash<std::string_view>{}(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

bool readBytes(UINT format, std::size_t limit, mk::sync::Bytes& out) {
  out.clear();
  if (format == 0 || IsClipboardFormatAvailable(format) == FALSE) return false;
  HANDLE data = GetClipboardData(format);
  if (data == nullptr) return false;
  const SIZE_T size = GlobalSize(data);
  if (size == 0 || size > limit) return false;
  const auto* locked = static_cast<const std::uint8_t*>(GlobalLock(data));
  if (locked == nullptr) return false;
  try {
    out.assign(locked, locked + size);
  } catch (...) {
    GlobalUnlock(data);
    throw;
  }
  GlobalUnlock(data);
  return true;
}

// The PNG keeps transparency; every program that copies an image has a DIB, if only from the system.
void readImage(ClipboardText& out) {
  if (readBytes(formatId(kPng), mk::sync::kMaxImage, out.image) && mk::sync::usableImage(out.image)) return;
  out.image.clear();
  out.dib = readBytes(CF_DIB, kMaxDib, out.image);
}

HGLOBAL globalCopy(const mk::sync::Bytes& data) {
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, data.size());
  if (mem == nullptr) return nullptr;
  void* locked = GlobalLock(mem);
  if (locked == nullptr) {
    GlobalFree(mem);
    return nullptr;
  }
  CopyMemory(locked, data.data(), data.size());
  GlobalUnlock(mem);
  return mem;
}

bool readUnicodeText(std::string& out) {
  out.clear();
  HANDLE data = GetClipboardData(CF_UNICODETEXT);
  if (data == nullptr) return true;
  const SIZE_T bytes = GlobalSize(data);
  if (bytes < sizeof(wchar_t)) return true;
  const wchar_t* locked = static_cast<const wchar_t*>(GlobalLock(data));
  if (locked == nullptr) return true;
  const std::size_t maxChars = static_cast<std::size_t>(bytes / sizeof(wchar_t));
  std::wstring wide;
  wide.reserve(maxChars < mk::sync::kMaxText ? maxChars : mk::sync::kMaxText);
  bool tooLong = false;
  for (std::size_t i = 0; i < maxChars; ++i) {
    if (locked[i] == L'\0') break;
    if (wide.size() >= mk::sync::kMaxText) {
      tooLong = true;
      break;
    }
    wide.push_back(locked[i]);
  }
  GlobalUnlock(data);
  if (tooLong) {
    wipeWide(wide);
    return true;
  }
  const bool converted = wideToUtf8(wide, out);
  wipeWide(wide);
  if (!converted) {
    wipeUtf8(out);
    return true;
  }
  if (out.size() > mk::sync::kMaxText) {
    wipeUtf8(out);
    return true;
  }
  return true;
}

}  // namespace

struct Clipboard::Impl {
  std::function<void(const ClipboardText&)> changed;
  HWND hwnd = nullptr;
  DWORD ownSeq = 0;
  std::string last;  // text of the last report or write
  std::size_t lastImage = 0;  // the same for an image: its hash
  bool images = false;
  bool watching = false;
  bool classRegistered = false;

  void notifyFromClipboard() {
    if (!changed) return;
    const DWORD seq = GetClipboardSequenceNumber();
    if (ownSeq != 0 && seq == ownSeq) return;
    if (!openClipboardRetry(hwnd)) return;

    ClipboardText result;
    try {
      const bool sensitive = Clipboard::isSensitive(
          [](const wchar_t* format) { return clipboardHas(format); },
          [](const wchar_t* format) { return clipboardDword(format); });
      if (sensitive) {
        result.sensitive = true;
        result.text.clear();
      } else {
        result.sensitive = false;
        readUnicodeText(result.text);
        if (images && result.text.empty() && IsClipboardFormatAvailable(CF_UNICODETEXT) == FALSE) readImage(result);
      }
    } catch (...) {
      CloseClipboard();
      wipeUtf8(result.text);
      return;
    }
    CloseClipboard();

    // Programs often cause several messages for one copy. A late one must not send the old
    // text again while a newer one from another device is on its way to the clipboard.
    if (!result.sensitive && !result.text.empty() && result.text == last) {
      wipeUtf8(result.text);
      return;
    }
    const std::size_t image = result.image.empty() ? 0 : hashOf(result.image);
    if (image != 0 && image == lastImage) return;
    lastImage = image;
    wipeUtf8(last);

    try {
      last = result.text;
      changed(result);
    } catch (...) {
    }
    wipeUtf8(result.text);
  }
};

namespace {

LRESULT CALLBACK clipboardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  Clipboard::Impl* impl = nullptr;
  try {
    if (msg == WM_NCCREATE) {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      impl = static_cast<Clipboard::Impl*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
    } else {
      impl = reinterpret_cast<Clipboard::Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (msg == WM_CLIPBOARDUPDATE && impl != nullptr) {
      impl->notifyFromClipboard();
      return 0;
    }
    if (msg == WM_NCDESTROY) {
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
  } catch (...) {
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ensureClass() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = clipboardProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kClassName;
  if (RegisterClassExW(&wc) != 0) return true;
  return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

}  // namespace

Clipboard::Clipboard(std::function<void(const ClipboardText&)> changed) {
  try {
    impl_ = std::make_unique<Impl>();
    impl_->changed = std::move(changed);
    if (!ensureClass()) return;
    impl_->classRegistered = true;
    impl_->hwnd = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  GetModuleHandleW(nullptr), impl_.get());
    if (impl_->hwnd == nullptr) return;
    if (AddClipboardFormatListener(impl_->hwnd) == FALSE) {
      DestroyWindow(impl_->hwnd);
      impl_->hwnd = nullptr;
      return;
    }
    impl_->watching = true;
  } catch (...) {
    if (impl_) {
      impl_->watching = false;
      if (impl_->hwnd != nullptr) {
        RemoveClipboardFormatListener(impl_->hwnd);
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
      }
    }
  }
}

Clipboard::~Clipboard() {
  try {
    if (!impl_) return;
    impl_->changed = nullptr;
    if (impl_->hwnd != nullptr) {
      RemoveClipboardFormatListener(impl_->hwnd);
      DestroyWindow(impl_->hwnd);
      impl_->hwnd = nullptr;
    }
    impl_->watching = false;
  } catch (...) {
  }
}

bool Clipboard::ok() const {
  try {
    return impl_ && impl_->watching;
  } catch (...) {
    return false;
  }
}

bool Clipboard::write(const std::string& text) {
  try {
    if (!impl_ || impl_->hwnd == nullptr) return false;
    std::wstring wide;
    if (!utf8ToWide(text, wide)) return false;
    const SIZE_T bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem == nullptr) {
      wipeWide(wide);
      return false;
    }
    void* locked = GlobalLock(mem);
    if (locked == nullptr) {
      GlobalFree(mem);
      wipeWide(wide);
      return false;
    }
    if (!wide.empty()) CopyMemory(locked, wide.data(), wide.size() * sizeof(wchar_t));
    static_cast<wchar_t*>(locked)[wide.size()] = L'\0';
    GlobalUnlock(mem);
    wipeWide(wide);

    if (!openClipboardRetry(impl_->hwnd)) {
      GlobalFree(mem);
      return false;
    }
    bool ok = false;
    if (EmptyClipboard() != FALSE) {
      if (SetClipboardData(CF_UNICODETEXT, mem) != nullptr) {
        ok = true;
        mem = nullptr;  // owned by the system
      }
    }
    CloseClipboard();
    if (mem != nullptr) GlobalFree(mem);
    if (ok) {
      impl_->ownSeq = GetClipboardSequenceNumber();
      impl_->last = text;
      impl_->lastImage = 0;
    }
    return ok;
  } catch (...) {
    return false;
  }
}

void Clipboard::readImages(bool enabled) {
  if (impl_) impl_->images = enabled;
}

bool Clipboard::writeImage(const mk::sync::Bytes& image, const mk::sync::Bytes& dib) {
  try {
    if (!impl_ || impl_->hwnd == nullptr || image.empty() || dib.empty()) return false;
    const bool png = image[0] == 0x89;
    HGLOBAL first = png ? globalCopy(image) : nullptr;
    HGLOBAL second = globalCopy(dib);
    bool ok = false;
    if (second != nullptr && openClipboardRetry(impl_->hwnd)) {
      if (EmptyClipboard() != FALSE) {
        if (first != nullptr && SetClipboardData(formatId(kPng), first) != nullptr) first = nullptr;  // owned by the system
        if (SetClipboardData(CF_DIB, second) != nullptr) {
          second = nullptr;
          ok = true;
        }
      }
      CloseClipboard();
    }
    if (first != nullptr) GlobalFree(first);
    if (second != nullptr) GlobalFree(second);
    if (ok) {
      impl_->ownSeq = GetClipboardSequenceNumber();
      wipeUtf8(impl_->last);
      impl_->lastImage = hashOf(png ? image : dib);
    }
    return ok;
  } catch (...) {
    return false;
  }
}

bool Clipboard::isSensitive(const std::function<bool(const wchar_t* format)>& has,
                            const std::function<DWORD(const wchar_t* format)>& value) {
  try {
    if (!has || !value) return false;
    if (has(L"ExcludeClipboardContentFromMonitorProcessing")) return true;
    if (has(L"CanIncludeInClipboardHistory") && value(L"CanIncludeInClipboardHistory") == 0) {
      return true;
    }
    if (has(L"CanUploadToCloudClipboard") && value(L"CanUploadToCloudClipboard") == 0) {
      return true;
    }
    return false;
  } catch (...) {
    return false;
  }
}

}  // namespace mk::win
