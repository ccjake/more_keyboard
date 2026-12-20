#include "registration.h"

#include <cwchar>
#include <string>

namespace mk::win {

const CLSID CLSID_MoreKeyboard = {0xB0A3C5E1, 0x7D52, 0x4F0B, {0x9C, 0x36, 0x5E, 0x8B, 0x1F, 0x6A, 0x2D, 0x74}};
const GUID GUID_MoreKeyboardProfile = {0x3F9D2C68, 0x1A47, 0x4E8C, {0xA5, 0xB0, 0x92, 0xD7, 0xE4, 0x6F, 0x1B, 0x35}};
const GUID GUID_MoreKeyboardDisplayAttribute = {0x7C1E84A9, 0x65F3, 0x4B2D, {0x8E, 0x17, 0xD0, 0x4A, 0x9B, 0x53, 0xC6, 0xF2}};
const GUID GUID_MoreKeyboardCandidateUi = {0xC4E8A17B, 0x2F90, 0x4D63, {0x8B, 0x15, 0x6A, 0x9C, 0x0E, 0x47, 0xD2, 0xF1}};

namespace {

constexpr wchar_t kClsidKey[] = L"SOFTWARE\\Classes\\CLSID\\{B0A3C5E1-7D52-4F0B-9C36-5E8B1F6A2D74}";
constexpr wchar_t kName[] = L"more_keyboard";
constexpr LANGID kGerman = 0x0407;
constexpr LANGID kChinese = 0x0804;

std::wstring modulePath() {
  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  return path;
}

HRESULT writeComClass() {
  const std::wstring path = modulePath();
  if (path.empty()) return E_FAIL;

  HKEY clsid = nullptr;
  LONG err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kClsidKey, 0, nullptr, 0, KEY_WRITE, nullptr, &clsid, nullptr);
  if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);
  err = RegSetValueExW(clsid, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(kName),
                       static_cast<DWORD>((wcslen(kName) + 1) * sizeof(wchar_t)));
  if (err != ERROR_SUCCESS) {
    RegCloseKey(clsid);
    return HRESULT_FROM_WIN32(err);
  }

  HKEY inproc = nullptr;
  err = RegCreateKeyExW(clsid, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr, &inproc, nullptr);
  RegCloseKey(clsid);
  if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);

  err = RegSetValueExW(inproc, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(path.c_str()),
                       static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t)));
  if (err == ERROR_SUCCESS) {
    constexpr wchar_t kApartment[] = L"Apartment";
    err = RegSetValueExW(inproc, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(kApartment),
                         static_cast<DWORD>(sizeof(kApartment)));
  }
  RegCloseKey(inproc);
  return err == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(err);
}

HRESULT deleteComClass() {
  const LONG err = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidKey);
  if (err == ERROR_SUCCESS || err == ERROR_FILE_NOT_FOUND) return S_OK;
  return HRESULT_FROM_WIN32(err);
}

bool comClassExists() {
  HKEY key = nullptr;
  const LONG err = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kClsidKey, 0, KEY_READ, &key);
  if (err == ERROR_SUCCESS) {
    RegCloseKey(key);
    return true;
  }
  return false;
}

HRESULT registerProfiles(ITfInputProcessorProfileMgr* profiles, const std::wstring& icon) {
  const ULONG descLen = static_cast<ULONG>(wcslen(kName));
  const ULONG iconLen = static_cast<ULONG>(icon.size());
  HRESULT hr = profiles->RegisterProfile(CLSID_MoreKeyboard, kGerman, GUID_MoreKeyboardProfile, kName, descLen,
                                         icon.c_str(), iconLen, 0, nullptr, 0, FALSE, 0);
  if (FAILED(hr)) return hr;
  hr = profiles->RegisterProfile(CLSID_MoreKeyboard, kChinese, GUID_MoreKeyboardProfile, kName, descLen, icon.c_str(),
                                 iconLen, 0, reinterpret_cast<HKL>(static_cast<ULONG_PTR>(0x04070407)), 0, FALSE, 0);
  if (FAILED(hr)) {
    profiles->UnregisterProfile(CLSID_MoreKeyboard, kGerman, GUID_MoreKeyboardProfile, 0);
    return hr;
  }
  return S_OK;
}

void unregisterProfiles(ITfInputProcessorProfileMgr* profiles) {
  if (profiles == nullptr) return;
  profiles->UnregisterProfile(CLSID_MoreKeyboard, kGerman, GUID_MoreKeyboardProfile, 0);
  profiles->UnregisterProfile(CLSID_MoreKeyboard, kChinese, GUID_MoreKeyboardProfile, 0);
}

const GUID kCategories[] = {
    GUID_TFCAT_TIP_KEYBOARD,
    GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER,
    GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
    GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
    GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    GUID_TFCAT_TIPCAP_COMLESS,
    GUID_TFCAT_TIPCAP_SECUREMODE,
};

HRESULT registerCategories(ITfCategoryMgr* categories) {
  for (std::size_t i = 0; i < sizeof(kCategories) / sizeof(kCategories[0]); ++i) {
    const HRESULT hr = categories->RegisterCategory(CLSID_MoreKeyboard, kCategories[i], CLSID_MoreKeyboard);
    if (FAILED(hr)) {
      for (std::size_t j = 0; j < i; ++j) {
        categories->UnregisterCategory(CLSID_MoreKeyboard, kCategories[j], CLSID_MoreKeyboard);
      }
      return hr;
    }
  }
  return S_OK;
}

void unregisterCategories(ITfCategoryMgr* categories) {
  if (categories == nullptr) return;
  for (const GUID& category : kCategories) {
    categories->UnregisterCategory(CLSID_MoreKeyboard, category, CLSID_MoreKeyboard);
  }
}

HRESULT createProfileMgr(ITfInputProcessorProfileMgr** out) {
  return CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfileMgr,
                          reinterpret_cast<void**>(out));
}

HRESULT createCategoryMgr(ITfCategoryMgr** out) {
  return CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                          reinterpret_cast<void**>(out));
}

}  // namespace

void lockModule() { InterlockedIncrement(&g_lockCount); }
void unlockModule() { InterlockedDecrement(&g_lockCount); }

HRESULT registerServer() {
  HRESULT hr = writeComClass();
  if (FAILED(hr)) {
    deleteComClass();
    return hr;
  }

  ITfInputProcessorProfileMgr* profiles = nullptr;
  hr = createProfileMgr(&profiles);
  if (FAILED(hr)) {
    deleteComClass();
    return hr;
  }

  hr = registerProfiles(profiles, modulePath());
  if (FAILED(hr)) {
    profiles->Release();
    deleteComClass();
    return hr;
  }

  ITfCategoryMgr* categories = nullptr;
  hr = createCategoryMgr(&categories);
  if (FAILED(hr)) {
    unregisterProfiles(profiles);
    profiles->Release();
    deleteComClass();
    return hr;
  }

  hr = registerCategories(categories);
  categories->Release();
  if (FAILED(hr)) {
    unregisterProfiles(profiles);
    profiles->Release();
    deleteComClass();
    return hr;
  }

  profiles->Release();
  return S_OK;
}

HRESULT unregisterServer() {
  const bool hadClass = comClassExists();

  ITfCategoryMgr* categories = nullptr;
  const HRESULT categoryHr = createCategoryMgr(&categories);
  if (SUCCEEDED(categoryHr)) {
    unregisterCategories(categories);
    categories->Release();
  }

  ITfInputProcessorProfileMgr* profiles = nullptr;
  const HRESULT profileHr = createProfileMgr(&profiles);
  if (SUCCEEDED(profileHr)) {
    unregisterProfiles(profiles);
    profiles->Release();
  }

  const HRESULT classHr = deleteComClass();
  if (!hadClass) return S_OK;
  if (FAILED(categoryHr)) return categoryHr;
  if (FAILED(profileHr)) return profileHr;
  return classHr;
}

}  // namespace mk::win
