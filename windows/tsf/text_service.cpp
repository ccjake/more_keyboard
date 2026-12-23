#include "text_service.h"

#include "key_map.h"
#include "mk/user_words.h"

#include <initguid.h>  // inputscope.h only declares GUID_PROP_INPUTSCOPE without it
#include <inputscope.h>
#include <oleauto.h>

#include <cwchar>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace mk::win {

struct EditData {
  enum class Kind { Apply, Finish, Caret, Password } kind = Kind::Apply;
  std::wstring commit;
  std::wstring remaining;
  std::size_t deleteBefore = 0;
  std::wstring deleteText;  // what must be there; empty: spaces
  RECT caret{};
  bool caretOk = false;
  bool selection = false;  // Caret: without a composition, where the cursor is
  ITfContextView* view = nullptr;
  bool password = false;
  bool noLearn = false;
  bool wantBefore = false;
  std::wstring before;  // the text before the cursor; never of a password field
  bool ran = false;  // false after a request: the session was refused
  std::shared_ptr<CompositionTarget> target;

  EditData() = default;
  EditData(const EditData&) = delete;
  EditData& operator=(const EditData&) = delete;

  ~EditData() {
    if (view != nullptr) {
      view->Release();
      view = nullptr;
    }
  }

  void setView(ITfContextView* next) {
    if (next != nullptr) next->AddRef();
    if (view != nullptr) view->Release();
    view = next;
  }
};

namespace {

std::wstring utf8ToWide(const std::string& text) {
  if (text.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring wide(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
  return wide;
}

std::string wideToUtf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = static_cast<int>(text.size());
  const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string out(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), size, out.data(), n, nullptr, nullptr);
  return out;
}

constexpr LONG kBeforeUnits = 80;  // UTF-16
constexpr UINT kSuggestDelayMs = 40;    // the program has written the digit by then
constexpr UINT kSuggestShownMs = 8000;  // the cursor may have moved without a key

std::wstring textBefore(ITfRange* selection, TfEditCookie cookie) {
  ITfRange* range = nullptr;
  if (FAILED(selection->Clone(&range)) || range == nullptr) return {};
  std::wstring text;
  LONG moved = 0;
  if (SUCCEEDED(range->Collapse(cookie, TF_ANCHOR_START)) &&
      SUCCEEDED(range->ShiftStart(cookie, -kBeforeUnits, &moved, nullptr)) && moved < 0) {
    WCHAR buffer[kBeforeUnits];
    ULONG got = 0;
    if (SUCCEEDED(range->GetText(cookie, 0, buffer, kBeforeUnits, &got)) && got <= static_cast<ULONG>(kBeforeUnits)) {
      text.assign(buffer, got);
    }
  }
  range->Release();
  return text;
}

template <typename T>
void safeRelease(T*& p) {
  if (p != nullptr) {
    p->Release();
    p = nullptr;
  }
}

bool sameComObject(IUnknown* left, IUnknown* right) {
  if (left == right) return true;
  if (left == nullptr || right == nullptr) return false;
  IUnknown* a = nullptr;
  IUnknown* b = nullptr;
  const bool okA = SUCCEEDED(left->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&a))) && a != nullptr;
  const bool okB = SUCCEEDED(right->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&b))) && b != nullptr;
  const bool same = okA && okB && a == b;
  if (a != nullptr) a->Release();
  if (b != nullptr) b->Release();
  return same;
}

std::shared_ptr<EditData> makeEditData() {
  auto* raw = new (std::nothrow) EditData();
  if (raw == nullptr) return {};
  return std::shared_ptr<EditData>(raw);
}

HRESULT executePayload(TextService* service, ITfContext* context, TfEditCookie cookie, EditData* payload);

class EditSession final : public ITfEditSession {
 public:
  EditSession(TextService* service, ITfContext* context, std::shared_ptr<EditData> data)
      : service_(service), context_(context), data_(std::move(data)) {
    InterlockedIncrement(&g_objectCount);
    service_->AddRef();
    context_->AddRef();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITfEditSession) {
      *ppv = static_cast<ITfEditSession*>(this);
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

  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    try {
      return executePayload(service_, context_, ec, data_.get());
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  ~EditSession() {
    context_->Release();
    service_->Release();
    InterlockedDecrement(&g_objectCount);
  }

  LONG ref_ = 1;
  TextService* service_;
  ITfContext* context_;
  std::shared_ptr<EditData> data_;
};

class DisplayAttributeInfo final : public ITfDisplayAttributeInfo {
 public:
  DisplayAttributeInfo() {
    InterlockedIncrement(&g_objectCount);
    Reset();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITfDisplayAttributeInfo) {
      *ppv = static_cast<ITfDisplayAttributeInfo*>(this);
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
  STDMETHODIMP GetGUID(GUID* pguid) override {
    if (pguid == nullptr) return E_POINTER;
    *pguid = GUID_MoreKeyboardDisplayAttribute;
    return S_OK;
  }
  STDMETHODIMP GetDescription(BSTR* pbstrDesc) override {
    if (pbstrDesc == nullptr) return E_POINTER;
    *pbstrDesc = SysAllocString(L"多元输入法");
    return *pbstrDesc != nullptr ? S_OK : E_OUTOFMEMORY;
  }
  STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) override {
    if (pda == nullptr) return E_POINTER;
    *pda = attribute_;
    return S_OK;
  }
  STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE* pda) override {
    if (pda == nullptr) return E_POINTER;
    attribute_ = *pda;
    return S_OK;
  }
  STDMETHODIMP Reset() override {
    attribute_ = {};
    attribute_.crText.type = TF_CT_NONE;
    attribute_.crBk.type = TF_CT_NONE;
    attribute_.lsStyle = TF_LS_SOLID;
    attribute_.fBoldLine = FALSE;
    attribute_.crLine.type = TF_CT_NONE;
    attribute_.bAttr = TF_ATTR_INPUT;
    return S_OK;
  }

 private:
  ~DisplayAttributeInfo() { InterlockedDecrement(&g_objectCount); }

  LONG ref_ = 1;
  TF_DISPLAYATTRIBUTE attribute_{};
};

class DisplayAttributeEnumerator final : public IEnumTfDisplayAttributeInfo {
 public:
  DisplayAttributeEnumerator() { InterlockedIncrement(&g_objectCount); }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IEnumTfDisplayAttributeInfo) {
      *ppv = static_cast<IEnumTfDisplayAttributeInfo*>(this);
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
  STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo** ppEnum) override {
    if (ppEnum == nullptr) return E_POINTER;
    auto* copy = new (std::nothrow) DisplayAttributeEnumerator();
    if (copy == nullptr) return E_OUTOFMEMORY;
    copy->index_ = index_;
    *ppEnum = copy;
    return S_OK;
  }
  STDMETHODIMP Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched) override {
    if (rgInfo == nullptr) return E_POINTER;
    ULONG fetched = 0;
    while (fetched < ulCount && index_ == 0) {
      auto* info = new (std::nothrow) DisplayAttributeInfo();
      if (info == nullptr) {
        if (pcFetched != nullptr) *pcFetched = fetched;
        return E_OUTOFMEMORY;
      }
      rgInfo[fetched++] = info;
      index_ = 1;
    }
    if (pcFetched != nullptr) *pcFetched = fetched;
    return fetched == ulCount ? S_OK : S_FALSE;
  }
  STDMETHODIMP Reset() override {
    index_ = 0;
    return S_OK;
  }
  STDMETHODIMP Skip(ULONG ulCount) override {
    if (ulCount == 0) return S_OK;
    if (index_ == 0) {
      index_ = 1;
      return ulCount == 1 ? S_OK : S_FALSE;
    }
    return S_FALSE;
  }

 private:
  ~DisplayAttributeEnumerator() { InterlockedDecrement(&g_objectCount); }

  LONG ref_ = 1;
  ULONG index_ = 0;
};

volatile LONG64 g_lastServerStart = 0;

HRESULT executePayload(TextService* service, ITfContext* context, TfEditCookie cookie, EditData* payload) {
  payload->ran = true;
  switch (payload->kind) {
    case EditData::Kind::Apply:
      if (payload->target != nullptr && payload->target->waitingApplies > 0) {
        --payload->target->waitingApplies;
      }
      return service->applyCaptured(payload->target, cookie, payload->commit, payload->remaining,
                                    payload->deleteBefore, payload->deleteText);
    case EditData::Kind::Finish:
      return service->finishCompositionKeepText(payload->target, cookie);
    case EditData::Kind::Caret:
      return service->readCaretRect(payload->target, cookie, payload->view, payload->selection, &payload->caret,
                                    &payload->caretOk);
    case EditData::Kind::Password: {
      payload->password = false;
      payload->noLearn = false;
      payload->before.clear();
      ITfReadOnlyProperty* prop = nullptr;
      if (FAILED(context->GetAppProperty(GUID_PROP_INPUTSCOPE, &prop))) prop = nullptr;
      if (prop == nullptr && !payload->wantBefore) return S_OK;
      TF_SELECTION sel{};
      ULONG fetched = 0;
      const HRESULT hr = context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
      if (SUCCEEDED(hr) && fetched == 1 && sel.range != nullptr) {
        VARIANT var;
        VariantInit(&var);
        if (prop != nullptr && SUCCEEDED(prop->GetValue(cookie, sel.range, &var)) && var.vt == VT_UNKNOWN && var.punkVal != nullptr) {
          ITfInputScope* scope = nullptr;
          if (SUCCEEDED(var.punkVal->QueryInterface(IID_ITfInputScope, reinterpret_cast<void**>(&scope))) &&
              scope != nullptr) {
            InputScope* scopes = nullptr;
            UINT count = 0;
            if (SUCCEEDED(scope->GetInputScopes(&scopes, &count)) && scopes != nullptr) {
              for (UINT i = 0; i < count; ++i) {
                if (scopes[i] == IS_PASSWORD || scopes[i] == IS_NUMERIC_PASSWORD || scopes[i] == IS_NUMERIC_PIN ||
                    scopes[i] == IS_ALPHANUMERIC_PIN) {
                  payload->password = true;
                  payload->noLearn = true;
                }
                if (scopes[i] == IS_URL || scopes[i] == IS_EMAIL_USERNAME || scopes[i] == IS_EMAIL_SMTPEMAILADDRESS ||
                    scopes[i] == IS_PASSWORD || scopes[i] == IS_NUMERIC_PASSWORD || scopes[i] == IS_PRIVATE) {
                  payload->noLearn = true;
                }
              }
              CoTaskMemFree(scopes);
            }
            scope->Release();
          }
        }
        VariantClear(&var);
        if (payload->wantBefore && !payload->password) payload->before = textBefore(sel.range, cookie);
        sel.range->Release();
      }
      if (prop != nullptr) prop->Release();
      return S_OK;
    }
  }
  return S_OK;
}

}  // namespace

TextService::TextService() : session_(source_) {
  InterlockedIncrement(&g_objectCount);
  session_.setPageKeys(true);  // - and = turn the pages
  session_.setSmartSpace(true);
  window_.setChooseCallback([this](std::size_t index) {
    try {
      chooseCandidate(index);
    } catch (...) {
    }
  });
  window_.setSelectCallback([this](std::size_t index) {
    try {
      selectCandidate(index);
    } catch (...) {
    }
  });
  window_.setCanRemoveCallback([this](std::size_t index) {
    try {
      return candidateCanRemove(index);
    } catch (...) {
      return false;
    }
  });
  window_.setRemoveCallback([this](std::size_t index) {
    try {
      removeCandidate(index);
    } catch (...) {
    }
  });
  window_.setCanPinCallback([this](std::size_t index) {
    try {
      return candidatePinKey(index).lang != Lang::None;
    } catch (...) {
      return false;
    }
  });
  window_.setPinCallback([this](std::size_t index) {
    try {
      pinCandidate(index);
    } catch (...) {
    }
  });
  window_.setRetryCallback([this] {
    try {
      retryCandidates();
    } catch (...) {
    }
  });
  window_.setSettingsCallback([this] {
    try {
      openSettings();
    } catch (...) {
    }
  });
}

TextService::~TextService() {
  hideCandidateUi();
  safeRelease(uiContext_);
  target_.reset();
  olderTargets_.clear();
  unadviseLayout();
  unadviseSinks();
  safeRelease(threadMgr_);
  clientId_ = 0;
  active_ = false;
  InterlockedDecrement(&g_objectCount);
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  if (riid == IID_IUnknown || riid == IID_ITfTextInputProcessor) {
    *ppv = static_cast<ITfTextInputProcessor*>(static_cast<ITfTextInputProcessorEx*>(this));
  } else if (riid == IID_ITfTextInputProcessorEx) {
    *ppv = static_cast<ITfTextInputProcessorEx*>(this);
  } else if (riid == IID_ITfThreadMgrEventSink) {
    *ppv = static_cast<ITfThreadMgrEventSink*>(this);
  } else if (riid == IID_ITfKeyEventSink) {
    *ppv = static_cast<ITfKeyEventSink*>(this);
  } else if (riid == IID_ITfCompositionSink) {
    *ppv = static_cast<ITfCompositionSink*>(this);
  } else if (riid == IID_ITfDisplayAttributeProvider) {
    *ppv = static_cast<ITfDisplayAttributeProvider*>(this);
  } else if (riid == IID_ITfTextLayoutSink) {
    *ppv = static_cast<ITfTextLayoutSink*>(this);
  } else if (riid == IID_ITfUIElement) {
    *ppv = static_cast<ITfUIElement*>(static_cast<ITfCandidateListUIElement*>(this));
  } else if (riid == IID_ITfCandidateListUIElement) {
    *ppv = static_cast<ITfCandidateListUIElement*>(this);
  }
  if (*ppv != nullptr) {
    AddRef();
    return S_OK;
  }
  return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) TextService::AddRef() { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }

STDMETHODIMP_(ULONG) TextService::Release() {
  const LONG n = InterlockedDecrement(&ref_);
  if (n == 0) delete this;
  return static_cast<ULONG>(n);
}

STDMETHODIMP TextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
  try {
    return ActivateEx(ptim, tid, 0);
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) {
  try {
    if (ptim == nullptr) return E_INVALIDARG;
    if (active_) return E_UNEXPECTED;
    threadMgr_ = ptim;
    threadMgr_->AddRef();
    clientId_ = tid;
    passive_ = (dwFlags & TF_TMAE_SECUREMODE) != 0;
    const HRESULT hr = adviseSinks();
    if (FAILED(hr)) {
      Deactivate();
      return hr;
    }
    ensureAttributeAtom();
    active_ = true;
    if (!passive_) startServer();
    return S_OK;
  } catch (...) {
    Deactivate();
    return E_FAIL;
  }
}

STDMETHODIMP TextService::Deactivate() {
  try {
    finishCurrentTarget();
    hideCandidateUi();
    unadviseLayout();
    unadviseSinks();
    session_.reset();
    direct_ = false;
    shiftAlone_ = false;
    safeRelease(uiContext_);
    safeRelease(threadMgr_);
    active_ = false;
    passive_ = false;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr*) { return S_OK; }
STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr*) { return S_OK; }

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr*, ITfDocumentMgr*) {
  try {
    shiftAlone_ = false;
    finishCurrentTarget();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnPushContext(ITfContext*) { return S_OK; }
STDMETHODIMP TextService::OnPopContext(ITfContext*) { return S_OK; }

STDMETHODIMP TextService::OnSetFocus(BOOL fForeground) {
  try {
    shiftAlone_ = false;
    if (fForeground) return S_OK;
    finishCurrentTarget();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
  try {
    if (pfEaten == nullptr) return E_POINTER;
    *pfEaten = FALSE;
    watchShiftDown(wParam, lParam);
    refreshPrefsForKey(wParam, lParam, true);
    const KeyDecision decision = decideKey(pic, wParam, lParam);
    *pfEaten = decision.eaten ? TRUE : FALSE;
    followDigits(pic, decision, wParam);
    return S_OK;
  } catch (...) {
    if (pfEaten != nullptr) *pfEaten = FALSE;
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
  try {
    if (pfEaten == nullptr) return E_POINTER;
    *pfEaten = FALSE;
    watchShiftDown(wParam, lParam);
    refreshPrefsForKey(wParam, lParam, false);
    finishOtherContext(pic);
    const KeyDecision decision = decideKey(pic, wParam, lParam);
    *pfEaten = decision.eaten ? TRUE : FALSE;
    if (decision.eaten && suggesting_ && !session_.composing() && decision.key.key == Key::Tab) {
      chooseCandidate(0);
      return S_OK;
    }
    followDigits(pic, decision, wParam);
    if (decision.eaten && decision.mapped) handleMappedKey(pic, decision.key);
    return S_OK;
  } catch (...) {
    if (pfEaten != nullptr) *pfEaten = FALSE;
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
  if (pfEaten == nullptr) return E_POINTER;
  *pfEaten = FALSE;  // the program must see that Shift is up
  try {
    watchShiftUp(pic, wParam);
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten) {
  if (pfEaten == nullptr) return E_POINTER;
  *pfEaten = FALSE;  // the program must see that Shift is up
  try {
    watchShiftUp(pic, wParam);
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* pfEaten) {
  if (pfEaten == nullptr) return E_POINTER;
  *pfEaten = FALSE;
  return S_OK;
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie, ITfComposition* pComposition) {
  try {
    const std::shared_ptr<CompositionTarget> owner = findTargetForComposition(pComposition);
    if (endingComposition_) {
      if (owner != nullptr) owner->forgetComposition();
      else if (pComposition == nullptr && target_ != nullptr) target_->forgetComposition();
      return S_OK;
    }
    if (owner != nullptr && targetIsCurrent(owner)) {
      resetUiAndSession();
      owner->forgetComposition();
      rememberOlderTarget(target_);
      target_.reset();
      unadviseLayout();
      return S_OK;
    }
    if (owner != nullptr) {
      owner->forgetComposition();
      return S_OK;
    }
    if (pComposition == nullptr && target_ != nullptr) {
      resetUiAndSession();
      target_->forgetComposition();
      rememberOlderTarget(target_);
      target_.reset();
      unadviseLayout();
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
  try {
    if (ppEnum == nullptr) return E_POINTER;
    auto* enumerator = new (std::nothrow) DisplayAttributeEnumerator();
    if (enumerator == nullptr) return E_OUTOFMEMORY;
    *ppEnum = enumerator;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) {
  try {
    if (ppInfo == nullptr) return E_POINTER;
    *ppInfo = nullptr;
    if (!IsEqualGUID(guid, GUID_MoreKeyboardDisplayAttribute)) return E_INVALIDARG;
    auto* info = new (std::nothrow) DisplayAttributeInfo();
    if (info == nullptr) return E_OUTOFMEMORY;
    *ppInfo = info;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* pView) {
  try {
    if (lcode == TF_LC_DESTROY) {
      hideCandidateUi();
      return S_OK;
    }
    if (!session_.composing() || pic == nullptr || !composingInContext(pic)) return S_OK;
    RECT caret{};
    bool ok = false;
    std::shared_ptr<EditData> data = makeEditData();
    if (data != nullptr) {
      data->kind = EditData::Kind::Caret;
      data->target = target_;
      data->setView(pView);
      std::shared_ptr<EditData> result = data;
      HRESULT sessionHr = S_OK;
      if (SUCCEEDED(requestEditSession(pic, TF_ES_SYNC | TF_ES_READ, data, &sessionHr)) && SUCCEEDED(sessionHr) &&
          result->caretOk) {
        caret = result->caret;
        ok = true;
      }
    }
    if (!ok) ok = fallbackCaret(&caret);
    if (!ok && hasLastCaret_) {
      caret = lastCaret_;
      ok = true;
    }
    if (ok) {
      lastCaret_ = caret;
      hasLastCaret_ = true;
      if (!appDrawsUi_ && shown_) window_.moveTo(caret);
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::GetDescription(BSTR* pbstrDescription) {
  if (pbstrDescription == nullptr) return E_POINTER;
  *pbstrDescription = SysAllocString(L"多元输入法");
  return *pbstrDescription != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::GetGUID(GUID* pguid) {
  if (pguid == nullptr) return E_POINTER;
  *pguid = GUID_MoreKeyboardCandidateUi;
  return S_OK;
}

STDMETHODIMP TextService::Show(BOOL bShow) {
  try {
    shown_ = bShow != FALSE;
    if (!shown_) {
      window_.hide();
    } else if (active_ && !appDrawsUi_ && session_.composing() && uiContext_ != nullptr) {
      window_.show(model_, compositionCaret(uiContext_));
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::IsShown(BOOL* pbShow) {
  if (pbShow == nullptr) return E_POINTER;
  *pbShow = shown_ ? TRUE : FALSE;
  return S_OK;
}

STDMETHODIMP TextService::GetUpdatedFlags(DWORD* pdwFlags) {
  if (pdwFlags == nullptr) return E_POINTER;
  *pdwFlags = TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING | TF_CLUIE_PAGEINDEX |
              TF_CLUIE_CURRENTPAGE;
  return S_OK;
}

STDMETHODIMP TextService::GetDocumentMgr(ITfDocumentMgr** ppdim) {
  if (ppdim == nullptr) return E_POINTER;
  *ppdim = nullptr;
  if (uiContext_ == nullptr) return E_FAIL;
  return uiContext_->GetDocumentMgr(ppdim);
}

STDMETHODIMP TextService::GetCount(UINT* puCount) {
  if (puCount == nullptr) return E_POINTER;
  *puCount = static_cast<UINT>(model_.items.size());
  return S_OK;
}

STDMETHODIMP TextService::GetSelection(UINT* puIndex) {
  if (puIndex == nullptr) return E_POINTER;
  *puIndex = static_cast<UINT>(model_.selected);
  return S_OK;
}

STDMETHODIMP TextService::GetString(UINT uIndex, BSTR* pbstr) {
  if (pbstr == nullptr) return E_POINTER;
  *pbstr = nullptr;
  if (uIndex >= model_.items.size()) return E_INVALIDARG;
  *pbstr = SysAllocString(model_.items[uIndex].c_str());
  return *pbstr != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::GetPageIndex(UINT* puIndex, UINT uSize, UINT* puPageCnt) {
  if (puPageCnt == nullptr) return E_POINTER;
  const UINT pages = model_.tab ? 1 : static_cast<UINT>(session_.pageCount());
  *puPageCnt = pages;
  if (puIndex == nullptr || uSize == 0) return S_OK;
  const UINT n = pages < uSize ? pages : uSize;
  for (UINT i = 0; i < n; ++i) puIndex[i] = i * static_cast<UINT>(Session::kPageSize);
  return S_OK;
}

STDMETHODIMP TextService::SetPageIndex(UINT*, UINT) { return E_NOTIMPL; }

STDMETHODIMP TextService::GetCurrentPage(UINT* puPage) {
  if (puPage == nullptr) return E_POINTER;
  *puPage = static_cast<UINT>(session_.pageIndex());
  return S_OK;
}

bool TextService::isModifierKey(WPARAM vk) const {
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

bool TextService::compartmentNonZero(IUnknown* object, REFGUID guid) {
  if (object == nullptr) return false;
  ITfCompartmentMgr* mgr = nullptr;
  if (FAILED(object->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&mgr))) || mgr == nullptr) {
    return false;
  }
  ITfCompartment* compartment = nullptr;
  const HRESULT hrGet = mgr->GetCompartment(guid, &compartment);
  mgr->Release();
  if (FAILED(hrGet) || compartment == nullptr) return false;
  VARIANT var;
  VariantInit(&var);
  const HRESULT hr = compartment->GetValue(&var);
  compartment->Release();
  bool set = false;
  if (SUCCEEDED(hr)) {
    if (var.vt == VT_I4) set = var.lVal != 0;
    else if (var.vt == VT_INT) set = var.intVal != 0;
    else if (var.vt == VT_UI4) set = var.ulVal != 0;
  }
  VariantClear(&var);
  return set;
}

bool TextService::composingInContext(ITfContext* context) const {
  if (!session_.composing() || context == nullptr || target_ == nullptr) return false;
  return sameComObject(target_->context, context);
}

bool TextService::targetIsCurrent(const std::shared_ptr<CompositionTarget>& target) const {
  return target != nullptr && target_ != nullptr && target.get() == target_.get();
}

TextService::ScopeCheck TextService::passwordScope(ITfContext* context) {
  std::shared_ptr<EditData> data = makeEditData();
  if (data == nullptr) return ScopeCheck::Unknown;
  data->kind = EditData::Kind::Password;
  std::shared_ptr<EditData> result = data;
  HRESULT sessionHr = S_OK;
  const HRESULT hr = requestEditSession(context, TF_ES_SYNC | TF_ES_READ, data, &sessionHr);
  if (FAILED(hr)) return ScopeCheck::Unknown;
  if (FAILED(sessionHr)) return ScopeCheck::Unknown;
  return result->password ? ScopeCheck::Password : ScopeCheck::Clear;
}

bool TextService::contextMayLearn(ITfContext* context, std::string* before) {
  before->clear();
  if (context == nullptr || passive_) return false;
  std::shared_ptr<EditData> data = makeEditData();
  if (data == nullptr) return false;
  data->kind = EditData::Kind::Password;
  data->wantBefore = true;
  std::shared_ptr<EditData> result = data;
  HRESULT sessionHr = S_OK;
  const HRESULT hr = requestEditSession(context, TF_ES_SYNC | TF_ES_READ, data, &sessionHr);
  if (FAILED(hr) || FAILED(sessionHr) || !result->ran) return false;
  *before = wideToUtf8(result->before);
  return !result->password && !result->noLearn;
}

void TextService::maybeLearn(ITfContext*, const KeyResult& result) {
  if (result.learned.empty()) return;
  if (!composingMayLearn_) return;
  source_.learn(result.learned);
}

bool TextService::contextAllowsInput(ITfContext* context) {
  if (context == nullptr || threadMgr_ == nullptr || passive_) return false;

  ITfDocumentMgr* focus = nullptr;
  if (FAILED(threadMgr_->GetFocus(&focus)) || focus == nullptr) return false;
  focus->Release();

  ITfDocumentMgr* doc = nullptr;
  if (FAILED(context->GetDocumentMgr(&doc)) || doc == nullptr) return false;
  doc->Release();

  TF_STATUS status{};
  if (SUCCEEDED(context->GetStatus(&status)) && (status.dwDynamicFlags & TF_SD_READONLY) != 0) return false;
  if (compartmentNonZero(threadMgr_, GUID_COMPARTMENT_KEYBOARD_DISABLED)) return false;
  if (compartmentNonZero(context, GUID_COMPARTMENT_KEYBOARD_DISABLED)) return false;
  if (compartmentNonZero(context, GUID_COMPARTMENT_EMPTYCONTEXT)) return false;
  if (!(session_.composing() && target_ != nullptr && sameComObject(target_->context, context))) {
    const ScopeCheck scope = passwordScope(context);
    if (scope != ScopeCheck::Clear) return false;
  }
  return true;
}

TextService::KeyDecision TextService::decideKey(ITfContext* context, WPARAM wParam, LPARAM lParam) {
  KeyDecision decision;
  if (direct_) return decision;
  if (!contextAllowsInput(context)) return decision;
  if (isModifierKey(wParam)) return decision;

  BYTE state[256] = {};
  if (!GetKeyboardState(state)) return decision;
  const auto mapped = mapKey(wParam, lParam, state, GetKeyboardLayout(0));
  if (composingInContext(context)) {
    if (!mapped) {
      decision.eaten = true;
      return decision;
    }
    decision.mapped = true;
    decision.key = *mapped;
    decision.eaten = session_.wouldHandle(mapped->key, mapped->ch);
    return decision;
  }
  if (!mapped) return decision;
  decision.mapped = true;
  decision.key = *mapped;
  // OnKeyDown resets the session first when the key comes from another field
  // (finishOtherContext), so decide as a fresh session does.
  const bool otherField = target_ != nullptr && !sameComObject(target_->context, context);
  if (session_.composing() || otherField) {
    Session idle(source_);
    idle.setPageKeys(true);
    idle.setSmartSpace(true);
    idle.setEnglishPunct(prefs_.englishPunct);
    decision.eaten = idle.wouldHandle(mapped->key, mapped->ch);
    return decision;
  }
  decision.eaten = session_.wouldHandle(mapped->key, mapped->ch) ||
                   (mapped->key == Key::Tab && (state[VK_SHIFT] & 0x80) == 0 && tabTakesSuggestion(context));
  return decision;
}

bool TextService::tabTakesSuggestion(ITfContext* context) {
  // Only what the user can see: a scanner types a number and Tab at once.
  if (!suggesting_ || !shown_ || !sameComObject(uiContext_, context)) return false;
  std::string before;
  contextMayLearn(context, &before);
  const std::string& typed = session_.suggestedFor();
  return !typed.empty() && before.size() >= typed.size() &&
         before.compare(before.size() - typed.size(), typed.size(), typed) == 0;
}

void TextService::followDigits(ITfContext* context, const KeyDecision& decision, WPARAM wParam) {
  if (isModifierKey(wParam)) return;
  if (decision.eaten && suggesting_ && !session_.composing() && decision.key.key == Key::Tab) return;
  const bool digit = decision.mapped && !decision.eaten && !session_.composing() && decision.key.key == Key::Char &&
                     decision.key.ch >= U'0' && decision.key.ch <= U'9';
  dropSuggestions();
  if (!digit) return;
  std::string before;
  contextMayLearn(context, &before);
  before.push_back(static_cast<char>(decision.key.ch));  // the program writes it after this call
  if (!session_.suggest(before)) return;
  suggesting_ = true;
  setUiContext(context);
  window_.retryIn(kSuggestDelayMs);
}

void TextService::dropSuggestions() {
  if (!suggesting_) return;
  suggesting_ = false;
  session_.dropSuggestions();
  hideCandidateUi();
}

void TextService::setUiContext(ITfContext* context) {
  if (context != nullptr) context->AddRef();
  ITfContext* previous = uiContext_;
  uiContext_ = context;
  if (previous != nullptr) previous->Release();
}

namespace {

bool isShiftKey(WPARAM vk) { return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT; }

// Of these the service may hear nothing. Also resets what was pressed since the last call.
bool otherInputSinceLastCall() {
  bool used = false;
  for (int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
    if (GetAsyncKeyState(key) != 0) used = true;
  }
  return used;
}

}  // namespace

void TextService::watchShiftDown(WPARAM wParam, LPARAM lParam) {
  if (!isShiftKey(wParam)) {
    shiftAlone_ = false;
    return;
  }
  if ((lParam & (1 << 30)) != 0) return;  // held down
  const ULONGLONG now = GetTickCount64();
  if (shiftAlone_ && now - shiftDownAt_ < 20) return;  // the same key, first tested, then sent
  BYTE state[256] = {};
  otherInputSinceLastCall();
  shiftAlone_ = GetKeyboardState(state) && (state[VK_CONTROL] & 0x80) == 0 && (state[VK_MENU] & 0x80) == 0 &&
                (state[VK_LWIN] & 0x80) == 0 && (state[VK_RWIN] & 0x80) == 0 && (state[VK_LBUTTON] & 0x80) == 0;
  shiftDownAt_ = now;
}

void TextService::watchShiftUp(ITfContext* context, WPARAM wParam) {
  if (!isShiftKey(wParam) || !shiftAlone_) return;
  shiftAlone_ = false;
  // Held longer it was meant for something else, such as a selection with the mouse.
  if (GetTickCount64() - shiftDownAt_ > 500 || otherInputSinceLastCall()) return;
  if (!contextAllowsInput(context)) return;
  if (!direct_) finishCurrentTarget();  // the letters stay as typed
  direct_ = !direct_;
  showMode(context);
}

void TextService::showMode(ITfContext* context) {
  RECT caret{};
  bool ok = false;
  const std::shared_ptr<CompositionTarget> target = makeTarget(context);
  const std::shared_ptr<EditData> data = makeEditData();
  if (target != nullptr && data != nullptr) {
    data->kind = EditData::Kind::Caret;
    data->target = target;
    data->selection = true;
    HRESULT sessionHr = S_OK;
    ok = SUCCEEDED(requestEditSession(context, TF_ES_SYNC | TF_ES_READ, data, &sessionHr)) && SUCCEEDED(sessionHr) &&
         data->caretOk && data->caret.bottom > data->caret.top;
    if (ok) caret = data->caret;
  }
  if (!ok && !fallbackCaret(&caret)) return;
  window_.showNotice(direct_ ? L"直接输入" : L"选词", caret);
}

void TextService::finishOtherContext(ITfContext* context) {
  if (context == nullptr || target_ == nullptr) return;
  if (sameComObject(target_->context, context)) return;
  finishCurrentTarget();
}

void TextService::finishCurrentTarget() {
  if (target_ == nullptr) {
    resetUiAndSession();
    return;
  }
  const std::shared_ptr<CompositionTarget> finishing = target_;
  target_.reset();
  rememberOlderTarget(finishing);
  requestFinish(finishing);
  resetUiAndSession();
  unadviseLayout();
}

void TextService::handleMappedKey(ITfContext* context, const MappedKey& key) {
  // Decided once per composition, on the key path where a synchronous read is
  // allowed; a candidate clicked with the mouse later uses the same answer.
  if (!session_.composing()) {
    std::string before;
    composingMayLearn_ = contextMayLearn(context, &before);
    session_.setBefore(before);
  }
  retries_ = 0;
  const KeyResult result = session_.onKey(key.key, key.ch);
  if (!result.handled) return;
  applySessionResult(context, result);
}

void TextService::refreshPrefs() {
  const ULONGLONG now = GetTickCount64();
  if (prefsFetched_ && now >= prefsFetchedAt_ && now - prefsFetchedAt_ < 1000) return;
  Prefs got;
  if (source_.prefs(got)) {
    prefs_ = got;
    session_.setEnglishPunct(prefs_.englishPunct);
  }
  prefsFetched_ = true;
  prefsFetchedAt_ = now;
}

void TextService::refreshPrefsForKey(WPARAM wParam, LPARAM lParam, bool fromTest) {
  const ULONGLONG now = GetTickCount64();
  if (!fromTest && lastTestKeyAt_ != 0 && now >= lastTestKeyAt_ && now - lastTestKeyAt_ < 1000 &&
      lastTestWParam_ == wParam && lastTestLParam_ == lParam) {
    return;
  }
  if (fromTest) {
    lastTestKeyAt_ = now;
    lastTestWParam_ = wParam;
    lastTestLParam_ = lParam;
  }
  refreshPrefs();
}

void TextService::applySessionResult(ITfContext* context, const KeyResult& result) {
  requestApply(context, utf8ToWide(result.commit), utf8ToWide(session_.input()), false, result.deleteBefore,
               utf8ToWide(result.deleteText));
  maybeRestartServer();
  updateCandidateUi(context);
  maybeLearn(context, result);
}

std::shared_ptr<CompositionTarget> TextService::makeTarget(ITfContext* context) {
  if (context == nullptr) return {};
  auto* raw = new (std::nothrow) CompositionTarget();
  if (raw == nullptr) return {};
  std::shared_ptr<CompositionTarget> target(raw);
  target->setContext(context);
  return target;
}

std::shared_ptr<CompositionTarget> TextService::targetForTyping(ITfContext* context) {
  if (context == nullptr) return {};
  if (target_ != nullptr && sameComObject(target_->context, context)) return target_;
  if (target_ != nullptr) rememberOlderTarget(target_);
  std::shared_ptr<CompositionTarget> created = makeTarget(context);
  if (created == nullptr) return {};
  target_ = created;
  return target_;
}

void TextService::rememberOlderTarget(const std::shared_ptr<CompositionTarget>& target) {
  if (target == nullptr) return;
  std::vector<std::weak_ptr<CompositionTarget>> kept;
  kept.reserve(olderTargets_.size() + 1);
  for (const std::weak_ptr<CompositionTarget>& older : olderTargets_) {
    const std::shared_ptr<CompositionTarget> live = older.lock();
    if (live != nullptr && live.get() != target.get()) kept.push_back(older);
  }
  kept.push_back(target);
  olderTargets_.swap(kept);
}

std::shared_ptr<CompositionTarget> TextService::findTargetForComposition(ITfComposition* composition) {
  if (composition == nullptr) return {};
  if (target_ != nullptr && sameComObject(target_->composition, composition)) return target_;
  for (const std::weak_ptr<CompositionTarget>& older : olderTargets_) {
    const std::shared_ptr<CompositionTarget> live = older.lock();
    if (live != nullptr && sameComObject(live->composition, composition)) return live;
  }
  return {};
}

HRESULT TextService::requestEditSession(ITfContext* context, DWORD flags, const std::shared_ptr<EditData>& data,
                                        HRESULT* sessionHr) {
  if (sessionHr != nullptr) *sessionHr = E_FAIL;
  if (context == nullptr || data == nullptr) return E_INVALIDARG;
  auto* edit = new (std::nothrow) EditSession(this, context, data);
  if (edit == nullptr) return E_OUTOFMEMORY;
  HRESULT localSession = S_OK;
  const HRESULT hr = context->RequestEditSession(clientId_, edit, flags, &localSession);
  edit->Release();
  if (sessionHr != nullptr) *sessionHr = localSession;
  return hr;
}

void TextService::requestApply(ITfContext* context, const std::wstring& commit, const std::wstring& remaining,
                               bool asyncOnly, std::size_t deleteBefore, const std::wstring& deleteText) {
  if (context == nullptr) return;
  const std::shared_ptr<CompositionTarget> target = targetForTyping(context);
  if (target == nullptr) return;
  ++target->waitingApplies;
  if (!asyncOnly) {
    std::shared_ptr<EditData> data = makeEditData();
    if (data != nullptr) {
      data->kind = EditData::Kind::Apply;
      data->commit = commit;
      data->remaining = remaining;
      data->deleteBefore = deleteBefore;
      data->deleteText = deleteText;
      data->target = target;
      // A refusal is reported in the session result while the call itself succeeds.
      requestEditSession(target->context, TF_ES_SYNC | TF_ES_READWRITE, data, nullptr);
      if (data->ran) return;
    }
  }
  std::shared_ptr<EditData> data = makeEditData();
  if (data == nullptr) {
    if (target->waitingApplies > 0) --target->waitingApplies;
    return;
  }
  data->kind = EditData::Kind::Apply;
  data->commit = commit;
  data->remaining = remaining;
  data->deleteBefore = deleteBefore;
  data->deleteText = deleteText;
  data->target = target;
  if (FAILED(requestEditSession(target->context, TF_ES_ASYNC | TF_ES_READWRITE, data, nullptr)) && !data->ran) {
    if (target->waitingApplies > 0) --target->waitingApplies;
  }
}

void TextService::requestFinish(const std::shared_ptr<CompositionTarget>& target) {
  if (target == nullptr || target->context == nullptr) return;
  if (target->composition == nullptr && target->waitingApplies <= 0) return;
  std::shared_ptr<EditData> data = makeEditData();
  if (data == nullptr) return;
  data->kind = EditData::Kind::Finish;
  data->target = target;
  requestEditSession(target->context, TF_ES_SYNC | TF_ES_READWRITE, data, nullptr);
  if (data->ran) return;
  std::shared_ptr<EditData> asyncData = makeEditData();
  if (asyncData == nullptr) return;
  asyncData->kind = EditData::Kind::Finish;
  asyncData->target = target;
  requestEditSession(target->context, TF_ES_ASYNC | TF_ES_READWRITE, asyncData, nullptr);
}

HRESULT TextService::applyCaptured(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie,
                                   const std::wstring& wanted, const std::wstring& remaining,
                                   std::size_t deleteBefore, const std::wstring& deleteText) {
  std::wstring commit = wanted;
  if (target == nullptr || target->context == nullptr) return E_FAIL;
  ITfContext* context = target->context;
  ITfContextComposition* compositions = nullptr;
  HRESULT hr = context->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&compositions));
  if (FAILED(hr) || compositions == nullptr) return FAILED(hr) ? hr : E_FAIL;

  ITfRange* range = nullptr;
  if (target->composition != nullptr) {
    target->composition->GetRange(&range);
  } else {
    TF_SELECTION sel{};
    ULONG fetched = 0;
    hr = context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
    if (FAILED(hr) || fetched != 1) {
      compositions->Release();
      return FAILED(hr) ? hr : E_FAIL;
    }
    range = sel.range;
  }
  if (range == nullptr) {
    compositions->Release();
    return E_FAIL;
  }

  auto setAttribute = [&](ITfRange* dest) {
    if (attributeAtom_ == TF_INVALID_GUIDATOM) return;
    ITfProperty* prop = nullptr;
    if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &prop)) || prop == nullptr) return;
    VARIANT var;
    VariantInit(&var);
    var.vt = VT_I4;
    var.lVal = static_cast<LONG>(attributeAtom_);
    prop->SetValue(cookie, dest, &var);
    VariantClear(&var);
    prop->Release();
  };

  auto clearAttribute = [&](ITfRange* dest) {
    if (dest == nullptr) return;
    ITfProperty* prop = nullptr;
    if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &prop)) || prop == nullptr) return;
    prop->Clear(cookie, dest);
    prop->Release();
  };

  auto setCaret = [&](ITfRange* dest) {
    ITfRange* caret = nullptr;
    if (FAILED(dest->Clone(&caret)) || caret == nullptr) return;
    caret->Collapse(cookie, TF_ANCHOR_END);
    TF_SELECTION sel{};
    sel.range = caret;
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = FALSE;
    context->SetSelection(cookie, 1, &sel);
    caret->Release();
  };

  auto startComposition = [&](ITfRange* dest) -> HRESULT {
    ITfComposition* started = nullptr;
    const HRESULT startHr =
        compositions->StartComposition(cookie, dest, static_cast<ITfCompositionSink*>(this), &started);
    if (FAILED(startHr) || started == nullptr) return FAILED(startHr) ? startHr : E_FAIL;
    target->setComposition(started);
    started->Release();
    if (active_ && targetIsCurrent(target)) adviseLayout(context);
    return S_OK;
  };

  auto endCurrent = [&]() {
    if (target->composition == nullptr) return;
    ITfRange* compositionRange = nullptr;
    target->composition->GetRange(&compositionRange);
    if (compositionRange != nullptr) {
      clearAttribute(compositionRange);
      compositionRange->Release();
    }
    endingComposition_ = true;
    target->composition->EndComposition(cookie);
    endingComposition_ = false;
    target->forgetComposition();
  };

  if (deleteBefore > 0) {
    bool deleted = false;
    const bool composed = target->composition != nullptr;
    if (!deleteText.empty() && composed) {  // the letters after these digits
      range->SetText(cookie, 0, L"", 0);
      endCurrent();
    }
    BOOL empty = FALSE;
    if (target->composition == nullptr && SUCCEEDED(range->IsEmpty(cookie, &empty)) && empty != FALSE &&
        deleteBefore <= static_cast<std::size_t>((std::numeric_limits<LONG>::max)()) &&
        deleteBefore <= static_cast<std::size_t>((std::numeric_limits<ULONG>::max)())) {
      const LONG want = static_cast<LONG>(deleteBefore);
      ITfRange* probe = nullptr;
      if (SUCCEEDED(range->Clone(&probe)) && probe != nullptr) {
        probe->Collapse(cookie, TF_ANCHOR_START);
        LONG moved = 0;
        bool expected = false;
        if (SUCCEEDED(probe->ShiftStart(cookie, -want, &moved, nullptr)) && moved == -want) {
          std::vector<WCHAR> before(deleteBefore, L'\0');
          ULONG got = 0;
          if (SUCCEEDED(probe->GetText(cookie, 0, before.data(), static_cast<ULONG>(deleteBefore), &got)) &&
              got == deleteBefore) {
            const std::wstring there(before.begin(), before.end());
            expected = there == (deleteText.empty() ? std::wstring(deleteBefore, L' ') : deleteText);
          }
        }
        probe->Release();
        if (expected) {
          LONG shifted = 0;
          range->ShiftStart(cookie, -want, &shifted, nullptr);
          deleted = true;
        }
      }
    }
    if (!deleted && !deleteText.empty() && !composed) {  // the cursor is elsewhere by now
      range->Release();
      compositions->Release();
      return S_OK;
    }
    // The space that should move is not there: only the mark.
    if (!deleted && deleteText.empty() && commit.size() > 1 && commit.back() == L' ') commit.pop_back();
  }

  if (!commit.empty() || remaining.empty()) {
    if (target->composition == nullptr && !commit.empty()) {
      hr = startComposition(range);
      if (FAILED(hr)) {
        range->Release();
        compositions->Release();
        return hr;
      }
    }
    range->SetText(cookie, 0, commit.empty() ? L"" : commit.c_str(), static_cast<LONG>(commit.size()));
    range->Collapse(cookie, TF_ANCHOR_END);
    endCurrent();
    setCaret(range);
    if (!remaining.empty()) {
      hr = startComposition(range);
      if (SUCCEEDED(hr)) {
        range->SetText(cookie, 0, remaining.c_str(), static_cast<LONG>(remaining.size()));
        setAttribute(range);
        setCaret(range);
      }
    } else if (layoutContext_ != nullptr && sameComObject(layoutContext_, context)) {
      unadviseLayout();
    }
  } else {
    if (target->composition == nullptr) {
      hr = startComposition(range);
      if (FAILED(hr)) {
        range->Release();
        compositions->Release();
        return hr;
      }
    }
    range->SetText(cookie, 0, remaining.c_str(), static_cast<LONG>(remaining.size()));
    setAttribute(range);
    setCaret(range);
  }

  range->Release();
  compositions->Release();
  return S_OK;
}

HRESULT TextService::finishCompositionKeepText(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie) {
  if (target == nullptr || target->composition == nullptr) return S_OK;
  ITfContext* context = target->context;
  ITfRange* range = nullptr;
  target->composition->GetRange(&range);
  if (range != nullptr && context != nullptr) {
    ITfProperty* prop = nullptr;
    if (SUCCEEDED(context->GetProperty(GUID_PROP_ATTRIBUTE, &prop)) && prop != nullptr) {
      prop->Clear(cookie, range);
      prop->Release();
    }
  }
  endingComposition_ = true;
  target->composition->EndComposition(cookie);
  endingComposition_ = false;
  if (range != nullptr) range->Release();
  target->forgetComposition();
  if (context != nullptr && layoutContext_ != nullptr && sameComObject(layoutContext_, context)) unadviseLayout();
  return S_OK;
}

HRESULT TextService::readCaretRect(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie,
                                   ITfContextView* view, bool selection, RECT* caret, bool* ok) {
  *ok = false;
  if (target == nullptr) return S_OK;
  ITfRange* range = nullptr;
  if (target->composition != nullptr) {
    target->composition->GetRange(&range);
  } else if (selection && target->context != nullptr) {
    TF_SELECTION sel{};
    ULONG fetched = 0;
    if (SUCCEEDED(target->context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && fetched == 1) {
      range = sel.range;
    }
  }
  if (range == nullptr) return S_OK;
  ITfContextView* localView = view;
  if (localView != nullptr) localView->AddRef();
  HRESULT hr = S_OK;
  if (localView == nullptr && target->context != nullptr) hr = target->context->GetActiveView(&localView);
  if (SUCCEEDED(hr) && localView != nullptr) {
    BOOL clipped = FALSE;
    if (SUCCEEDED(localView->GetTextExt(cookie, range, caret, &clipped))) *ok = true;
    localView->Release();
  }
  range->Release();
  return S_OK;
}

void TextService::refreshModel() {
  model_ = {};
  model_.settings = true;
  if (suggesting_ && !session_.composing()) {
    for (const Candidate& candidate : session_.suggestions()) model_.items.push_back(utf8ToWide(candidate.text));
    model_.selected = model_.items.size();  // none
    model_.tab = true;
    return;
  }
  if (!session_.composing()) return;
  const auto page = session_.page();
  for (const Candidate& candidate : page) model_.items.push_back(utf8ToWide(candidate.text));
  model_.selected = session_.selected();
  model_.hasPrevious = session_.pageIndex() > 0;
  model_.hasNext = session_.pageIndex() + 1 < session_.pageCount();
}

void TextService::maybeRestartServer() {
  if (passive_ || !session_.composing()) return;
  if (session_.pageCount() != 1) return;
  const auto page = session_.page();
  if (page.size() != 1) return;
  if (page[0].lang != Lang::Raw || page[0].text != session_.input()) return;
  startServer();
}

RECT TextService::compositionCaret(ITfContext* context) {
  RECT caret{};
  bool ok = false;
  if (context != nullptr) {
    std::shared_ptr<EditData> data = makeEditData();
    if (data != nullptr) {
      data->kind = EditData::Kind::Caret;
      data->target = suggesting_ ? makeTarget(context) : target_;
      data->selection = suggesting_;
      std::shared_ptr<EditData> result = data;
      HRESULT sessionHr = S_OK;
      if (SUCCEEDED(requestEditSession(context, TF_ES_SYNC | TF_ES_READ, data, &sessionHr)) && SUCCEEDED(sessionHr) &&
          result->caretOk) {
        caret = result->caret;
        ok = true;
      }
    }
  }
  if (!ok) ok = fallbackCaret(&caret);
  if (!ok && hasLastCaret_) {
    caret = lastCaret_;
    ok = true;
  }
  if (ok) {
    lastCaret_ = caret;
    hasLastCaret_ = true;
  }
  return caret;
}

bool TextService::fallbackCaret(RECT* caret) const {
  GUITHREADINFO info{};
  info.cbSize = sizeof(info);
  if (!GetGUIThreadInfo(0, &info) || info.hwndCaret == nullptr) return false;
  POINT a{info.rcCaret.left, info.rcCaret.top};
  POINT b{info.rcCaret.right, info.rcCaret.bottom};
  if (!ClientToScreen(info.hwndCaret, &a) || !ClientToScreen(info.hwndCaret, &b)) return false;
  caret->left = a.x;
  caret->top = a.y;
  caret->right = b.x;
  caret->bottom = b.y;
  return true;
}

void TextService::updateCandidateUi(ITfContext* context) {
  refreshModel();
  if (!active_ || (!session_.composing() && !suggesting_) || model_.items.empty()) {
    hideCandidateUi();
    return;
  }
  setUiContext(context);

  ITfUIElementMgr* ui = nullptr;
  if (threadMgr_ != nullptr) threadMgr_->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&ui));
  if (ui != nullptr && !uiBegun_) {
    BOOL show = TRUE;
    if (SUCCEEDED(ui->BeginUIElement(static_cast<ITfCandidateListUIElement*>(this), &show, &uiElementId_))) {
      uiBegun_ = true;
      appDrawsUi_ = show == FALSE;
    }
  } else if (ui != nullptr && uiBegun_) {
    ui->UpdateUIElement(uiElementId_);
  }
  shown_ = true;
  if (!appDrawsUi_) window_.show(model_, compositionCaret(context));
  else window_.hide();
  if (ui != nullptr) ui->Release();
  if (suggesting_) window_.retryIn(kSuggestShownMs);
  else retryLater();
}

void TextService::retryLater() {
  constexpr int kMaxRetries = 40;  // about 20 seconds, enough for a server that starts
  if (source_.answered() || retries_ >= kMaxRetries) return;
  window_.retryIn(retries_ == 0 ? 100 : retries_ == 1 ? 200 : 500);
}

void TextService::retryCandidates() {
  if (suggesting_) {
    if (shown_ || !active_ || uiContext_ == nullptr) {
      dropSuggestions();
      return;
    }
    AddRef();
    ITfContext* context = uiContext_;
    context->AddRef();
    updateCandidateUi(context);
    context->Release();
    Release();
    return;
  }
  if (!active_ || !session_.composing() || uiContext_ == nullptr || source_.answered()) return;
  AddRef();
  ITfContext* context = uiContext_;
  context->AddRef();
  ++retries_;
  session_.requery();
  if (source_.answered()) {
    updateCandidateUi(context);
  } else {
    maybeRestartServer();
    retryLater();
  }
  context->Release();
  Release();
}

void TextService::hideCandidateUi() {
  window_.hide();
  shown_ = false;
  if (uiBegun_ && threadMgr_ != nullptr) {
    ITfUIElementMgr* ui = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&ui))) && ui != nullptr) {
      ui->EndUIElement(uiElementId_);
      ui->Release();
    }
  }
  uiBegun_ = false;
  appDrawsUi_ = false;
  uiElementId_ = static_cast<DWORD>(-1);
  model_ = {};
}

void TextService::chooseCandidate(std::size_t index) {
  AddRef();
  ITfContext* context = uiContext_;
  if (context != nullptr) context->AddRef();
  if (session_.composing() && context != nullptr) {
    const KeyResult result = session_.choose(index);
    if (result.handled) applySessionResult(context, result);
  } else if (suggesting_ && context != nullptr) {
    const KeyResult result = session_.takeSuggestion(index);
    dropSuggestions();
    if (result.handled) applySessionResult(context, result);
  }
  if (context != nullptr) context->Release();
  Release();
}

void TextService::selectCandidate(std::size_t index) {
  if (!session_.composing()) return;
  const std::vector<Candidate> page = session_.page();
  if (index >= page.size()) return;
  std::size_t current = session_.pageIndex() * Session::kPageSize + session_.selected();
  const std::size_t want = session_.pageIndex() * Session::kPageSize + index;
  while (current < want) {
    session_.onKey(Key::Right);
    ++current;
  }
  while (current > want) {
    session_.onKey(Key::Left);
    --current;
  }
  refreshModel();
  if (!appDrawsUi_ && shown_) window_.update(model_);
}

bool TextService::candidateCanRemove(std::size_t index) const {
  if (!session_.composing()) return false;
  const std::vector<Candidate> page = session_.page();
  if (index >= page.size()) return false;
  return page[index].lang != Lang::Raw;
}

void TextService::removeCandidate(std::size_t index) {
  AddRef();
  ITfContext* context = uiContext_;
  if (context != nullptr) context->AddRef();
  if (session_.composing() && context != nullptr) {
    const std::vector<Candidate> page = session_.page();
    if (index < page.size() && page[index].lang != Lang::Raw) {
      // Put first by the user: that goes too.
      const WordKey pinned = candidatePinKey(index);
      const bool unpinned = pinned.lang != Lang::None && source_.remove(pinned);
      // A phrase whose code is not typed to its end yet is not among those of the input.
      const bool removed = page[index].key() != pinned && source_.remove(page[index].key());
      if (unpinned || removed) {
        session_.requery();
        updateCandidateUi(context);
      }
    }
  }
  if (context != nullptr) context->Release();
  Release();
}

WordKey TextService::candidatePinKey(std::size_t index) const {
  if (!session_.composing() || index >= session_.page().size()) return {};
  return session_.pinKey(session_.pageIndex() * Session::kPageSize + index);
}

void TextService::pinCandidate(std::size_t index) {
  AddRef();
  ITfContext* context = uiContext_;
  if (context != nullptr) context->AddRef();
  if (context != nullptr) {
    const WordKey key = candidatePinKey(index);
    if (key.lang != Lang::None && source_.pin(key)) {
      session_.requery();
      updateCandidateUi(context);
    }
  }
  if (context != nullptr) context->Release();
  Release();
}

void TextService::resetUiAndSession() {
  suggesting_ = false;
  session_.reset();
  hideCandidateUi();
}

bool TextService::processIsRestricted() const {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return true;
  DWORD appContainer = 0;
  DWORD size = sizeof(appContainer);
  bool restricted = false;
  if (GetTokenInformation(token, TokenIsAppContainer, &appContainer, sizeof(appContainer), &size) && appContainer != 0) {
    restricted = true;
  }
  TOKEN_ELEVATION elevation{};
  size = sizeof(elevation);
  if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated != 0) {
    restricted = true;
  }
  CloseHandle(token);
  return restricted;
}

void TextService::startServer() {
  const LONG64 now = static_cast<LONG64>(GetTickCount64());
  for (;;) {
    const LONG64 last = InterlockedCompareExchange64(&g_lastServerStart, 0, 0);
    if (last != 0 && now >= last && now - last < 10000) return;
    if (InterlockedCompareExchange64(&g_lastServerStart, now, last) == last) break;
  }

  const std::wstring pipe = defaultPipeName();
  if (WaitNamedPipeW(pipe.c_str(), 1)) return;
  if (GetLastError() != ERROR_FILE_NOT_FOUND) return;
  if (processIsRestricted()) return;

  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  const std::wstring full(path, n);
  const std::size_t slash = full.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return;
  const std::wstring dir = full.substr(0, slash);
  const std::wstring exe = dir + L"\\mk_server.exe";
  std::wstring cmd = L"\"" + exe + L"\"";

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si,
                     &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

void TextService::openSettings() {
  AllowSetForegroundWindow(ASFW_ANY);
  if (source_.openSettings()) return;
  if (processIsRestricted()) return;

  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  const std::wstring full(path, n);
  const std::size_t slash = full.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return;
  const std::wstring dir = full.substr(0, slash);
  const std::wstring exe = dir + L"\\mk_server.exe";
  std::wstring cmd = L"\"" + exe + L"\" --settings";

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si,
                     &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

HRESULT TextService::adviseSinks() {
  ITfSource* source = nullptr;
  HRESULT hr = threadMgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source));
  if (FAILED(hr) || source == nullptr) return FAILED(hr) ? hr : E_FAIL;
  hr = source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this), &threadCookie_);
  source->Release();
  if (FAILED(hr)) return hr;

  ITfKeystrokeMgr* keys = nullptr;
  hr = threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keys));
  if (FAILED(hr) || keys == nullptr) return FAILED(hr) ? hr : E_FAIL;
  hr = keys->AdviseKeyEventSink(clientId_, static_cast<ITfKeyEventSink*>(this), TRUE);
  keys->Release();
  return hr;
}

void TextService::unadviseSinks() {
  if (threadMgr_ == nullptr) return;
  ITfKeystrokeMgr* keys = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keys))) && keys != nullptr) {
    keys->UnadviseKeyEventSink(clientId_);
    keys->Release();
  }
  if (threadCookie_ != TF_INVALID_COOKIE) {
    ITfSource* source = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source != nullptr) {
      source->UnadviseSink(threadCookie_);
      source->Release();
    }
    threadCookie_ = TF_INVALID_COOKIE;
  }
}

HRESULT TextService::adviseLayout(ITfContext* context) {
  if (context == nullptr) return E_INVALIDARG;
  if (layoutContext_ == context && layoutCookie_ != TF_INVALID_COOKIE) return S_OK;
  unadviseLayout();
  ITfSource* source = nullptr;
  HRESULT hr = context->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source));
  if (FAILED(hr) || source == nullptr) return FAILED(hr) ? hr : E_FAIL;
  hr = source->AdviseSink(IID_ITfTextLayoutSink, static_cast<ITfTextLayoutSink*>(this), &layoutCookie_);
  source->Release();
  if (SUCCEEDED(hr)) {
    layoutContext_ = context;
    layoutContext_->AddRef();
  }
  return hr;
}

void TextService::unadviseLayout() {
  if (layoutContext_ != nullptr && layoutCookie_ != TF_INVALID_COOKIE) {
    ITfSource* source = nullptr;
    if (SUCCEEDED(layoutContext_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) &&
        source != nullptr) {
      source->UnadviseSink(layoutCookie_);
      source->Release();
    }
  }
  layoutCookie_ = TF_INVALID_COOKIE;
  safeRelease(layoutContext_);
}

HRESULT TextService::ensureAttributeAtom() {
  if (attributeAtom_ != TF_INVALID_GUIDATOM) return S_OK;
  ITfCategoryMgr* categories = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                                reinterpret_cast<void**>(&categories));
  if (FAILED(hr) || categories == nullptr) return FAILED(hr) ? hr : E_FAIL;
  hr = categories->RegisterGUID(GUID_MoreKeyboardDisplayAttribute, &attributeAtom_);
  categories->Release();
  return hr;
}

HRESULT createTextService(REFIID riid, void** ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  auto* service = new (std::nothrow) TextService();
  if (service == nullptr) return E_OUTOFMEMORY;
  const HRESULT hr = service->QueryInterface(riid, ppv);
  service->Release();
  return hr;
}

}  // namespace mk::win
