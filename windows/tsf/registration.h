#pragma once

#include <windows.h>

#include <msctf.h>

namespace mk::win {

// {B0A3C5E1-7D52-4F0B-9C36-5E8B1F6A2D74}
extern const CLSID CLSID_MoreKeyboard;
// {3F9D2C68-1A47-4E8C-A5B0-92D7E46F1B35}
extern const GUID GUID_MoreKeyboardProfile;
// {7C1E84A9-65F3-4B2D-8E17-D04A9B53C6F2}
extern const GUID GUID_MoreKeyboardDisplayAttribute;
// {C4E8A17B-2F90-4D63-8B15-6A9C0E47D2F1}
extern const GUID GUID_MoreKeyboardCandidateUi;

extern HINSTANCE g_module;
extern LONG g_objectCount;
extern LONG g_lockCount;

void lockModule();
void unlockModule();

HRESULT registerServer();
HRESULT unregisterServer();

}  // namespace mk::win
