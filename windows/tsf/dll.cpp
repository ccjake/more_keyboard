#include "candidate_window.h"
#include "registration.h"
#include "text_service.h"

#include <new>

namespace mk::win {

HINSTANCE g_module = nullptr;
LONG g_objectCount = 0;
LONG g_lockCount = 0;

}  // namespace mk::win

namespace {

class ClassFactory final : public IClassFactory {
 public:
  ClassFactory() { InterlockedIncrement(&mk::win::g_objectCount); }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IClassFactory) {
      *ppv = static_cast<IClassFactory*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG n = InterlockedDecrement(&ref_);
    if (n == 0) delete this;
    return static_cast<ULONG>(n);
  }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
    try {
      if (ppv == nullptr) return E_POINTER;
      *ppv = nullptr;
      if (outer != nullptr) return CLASS_E_NOAGGREGATION;
      return mk::win::createTextService(riid, ppv);
    } catch (...) {
      return E_FAIL;
    }
  }
  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) mk::win::lockModule();
    else mk::win::unlockModule();
    return S_OK;
  }

 private:
  ~ClassFactory() { InterlockedDecrement(&mk::win::g_objectCount); }

  LONG ref_ = 1;
};

HRESULT maybeInitCom(bool* initialized) {
  *initialized = false;
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (hr == S_OK) {
    *initialized = true;
    return S_OK;
  }
  if (hr == S_FALSE || hr == RPC_E_CHANGED_MODE) return S_OK;
  return hr;
}

}  // namespace

BOOL APIENTRY DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    mk::win::g_module = instance;
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
  try {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(clsid, mk::win::CLSID_MoreKeyboard)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) ClassFactory();
    if (factory == nullptr) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
  } catch (...) {
    return E_FAIL;
  }
}

STDAPI DllCanUnloadNow() {
  try {
    if (mk::win::g_objectCount == 0 && mk::win::g_lockCount == 0) {
      mk::win::unregisterCandidateWindowClass();
      return S_OK;
    }
    return S_FALSE;
  } catch (...) {
    return S_FALSE;
  }
}

STDAPI DllRegisterServer() {
  try {
    bool initialized = false;
    const HRESULT init = maybeInitCom(&initialized);
    if (FAILED(init)) return init;
    const HRESULT hr = mk::win::registerServer();
    if (initialized) CoUninitialize();
    return hr;
  } catch (...) {
    return E_FAIL;
  }
}

STDAPI DllUnregisterServer() {
  try {
    bool initialized = false;
    const HRESULT init = maybeInitCom(&initialized);
    if (FAILED(init)) return init;
    const HRESULT hr = mk::win::unregisterServer();
    if (initialized) CoUninitialize();
    return hr;
  } catch (...) {
    return E_FAIL;
  }
}
