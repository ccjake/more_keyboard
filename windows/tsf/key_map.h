// Translates a Windows key press into a session key.
#pragma once

#include "mk/session.h"

#include <windows.h>

#include <optional>

namespace mk::win {

struct MappedKey {
  Key key = Key::Char;
  char32_t ch = 0;  // only for Key::Char; 0 for a dead key
};

// `state` is a 256 byte array as filled by GetKeyboardState. Returns nothing
// for modifier keys, shortcuts (Ctrl, Alt or the Windows key held; AltGr is not
// a shortcut) and keys without a meaning for the session. Must not change the
// dead key state of the keyboard layout.
std::optional<MappedKey> mapKey(WPARAM vk, LPARAM lParam, const BYTE* state, HKL layout);

// True if Ctrl, Alt or the Windows key is held and it is not AltGr.
bool isShortcut(const BYTE* state);

}  // namespace mk::win
