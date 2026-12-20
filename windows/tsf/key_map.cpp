#include "key_map.h"

namespace mk::win {
namespace {

bool down(const BYTE* state, int vk) { return state != nullptr && (state[vk] & 0x80) != 0; }

bool isAltGr(const BYTE* state) { return down(state, VK_LCONTROL) && down(state, VK_RMENU); }

bool isModifierVk(WPARAM vk) {
  switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
      return true;
    default:
      return false;
  }
}

bool hasNoSessionMeaning(WPARAM vk) {
  if (vk >= VK_F1 && vk <= VK_F24) return true;
  switch (vk) {
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_INSERT:
    case VK_SNAPSHOT:
    case VK_PAUSE:
    case VK_CANCEL:
    case VK_CLEAR:
    case VK_HELP:
    case VK_SELECT:
    case VK_PRINT:
    case VK_EXECUTE:
    case VK_APPS:
    case VK_SLEEP:
    case VK_PROCESSKEY:
    case VK_VOLUME_MUTE:
    case VK_VOLUME_DOWN:
    case VK_VOLUME_UP:
    case VK_MEDIA_NEXT_TRACK:
    case VK_MEDIA_PREV_TRACK:
    case VK_MEDIA_STOP:
    case VK_MEDIA_PLAY_PAUSE:
    case VK_BROWSER_BACK:
    case VK_BROWSER_FORWARD:
    case VK_BROWSER_REFRESH:
    case VK_BROWSER_STOP:
    case VK_BROWSER_SEARCH:
    case VK_BROWSER_FAVORITES:
    case VK_BROWSER_HOME:
    case VK_LAUNCH_MAIL:
    case VK_LAUNCH_MEDIA_SELECT:
    case VK_LAUNCH_APP1:
    case VK_LAUNCH_APP2:
      return true;
    default:
      return false;
  }
}

std::optional<Key> namedKey(WPARAM vk) {
  switch (vk) {
    case VK_SPACE:
      return Key::Space;
    case VK_RETURN:
      return Key::Enter;
    case VK_BACK:
      return Key::Backspace;
    case VK_ESCAPE:
      return Key::Escape;
    case VK_LEFT:
      return Key::Left;
    case VK_RIGHT:
      return Key::Right;
    case VK_UP:
      return Key::Up;
    case VK_DOWN:
      return Key::Down;
    case VK_PRIOR:
      return Key::PageUp;
    case VK_NEXT:
      return Key::PageDown;
    case VK_TAB:
      return Key::Tab;
    default:
      return std::nullopt;
  }
}

char32_t firstCodePoint(const wchar_t* text, int count) {
  if (count <= 0) return 0;
  const wchar_t c = text[0];
  if (c >= 0xD800 && c <= 0xDBFF && count >= 2) {
    const wchar_t d = text[1];
    if (d >= 0xDC00 && d <= 0xDFFF) {
      return 0x10000 + ((static_cast<char32_t>(c) - 0xD800) << 10) + (static_cast<char32_t>(d) - 0xDC00);
    }
  }
  return static_cast<char32_t>(c);
}

}  // namespace

bool isShortcut(const BYTE* state) {
  if (state == nullptr) return false;
  if (isAltGr(state)) return false;
  return down(state, VK_CONTROL) || down(state, VK_LCONTROL) || down(state, VK_RCONTROL) || down(state, VK_MENU) ||
         down(state, VK_LMENU) || down(state, VK_RMENU) || down(state, VK_LWIN) || down(state, VK_RWIN);
}

std::optional<MappedKey> mapKey(WPARAM vk, LPARAM lParam, const BYTE* state, HKL layout) {
  if (state == nullptr) return std::nullopt;
  if (isModifierVk(vk)) return std::nullopt;
  if (isShortcut(state)) return std::nullopt;

  if (const auto named = namedKey(vk)) {
    MappedKey mapped;
    mapped.key = *named;
    return mapped;
  }

  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
    MappedKey mapped;
    mapped.key = Key::Char;
    mapped.ch = static_cast<char32_t>(U'0' + (vk - VK_NUMPAD0));
    return mapped;
  }

  if (hasNoSessionMeaning(vk)) return std::nullopt;

  const UINT scan = static_cast<UINT>((lParam >> 16) & 0xFF);
  wchar_t buffer[8] = {};
  const int n = ToUnicodeEx(static_cast<UINT>(vk), scan, state, buffer, 8, 4, layout);
  if (n == 0) return std::nullopt;

  MappedKey mapped;
  mapped.key = Key::Char;
  if (n < 0) {
    mapped.ch = 0;
    return mapped;
  }

  mapped.ch = firstCodePoint(buffer, n);
  if (mapped.ch < 0x20 || mapped.ch == 0x7F) return std::nullopt;
  return mapped;
}

}  // namespace mk::win
