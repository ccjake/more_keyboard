#pragma once

#include "candidate_window.h"
#include "ipc.h"
#include "key_map.h"
#include "mk/session.h"
#include "registration.h"

#include <windows.h>

#include <ctffunc.h>
#include <msctf.h>

#include <cstddef>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace mk::win {

struct EditData;

struct CompositionTarget {
  ITfContext* context = nullptr;
  ITfComposition* composition = nullptr;
  int waitingApplies = 0;

  CompositionTarget() = default;
  CompositionTarget(const CompositionTarget&) = delete;
  CompositionTarget& operator=(const CompositionTarget&) = delete;

  ~CompositionTarget() {
    forgetComposition();
    if (context != nullptr) {
      context->Release();
      context = nullptr;
    }
  }

  void setContext(ITfContext* next) {
    if (next != nullptr) next->AddRef();
    if (context != nullptr) context->Release();
    context = next;
  }

  void setComposition(ITfComposition* next) {
    if (next != nullptr) next->AddRef();
    if (composition != nullptr) composition->Release();
    composition = next;
  }

  void forgetComposition() {
    if (composition != nullptr) {
      composition->Release();
      composition = nullptr;
    }
  }
};

class TextService final : public ITfTextInputProcessorEx,
                          public ITfThreadMgrEventSink,
                          public ITfKeyEventSink,
                          public ITfCompositionSink,
                          public ITfDisplayAttributeProvider,
                          public ITfTextLayoutSink,
                          public ITfCandidateListUIElement {
 public:
  TextService();
  ~TextService();

  TextService(const TextService&) = delete;
  TextService& operator=(const TextService&) = delete;

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ITfTextInputProcessor / ITfTextInputProcessorEx
  STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
  STDMETHODIMP Deactivate() override;
  STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;

  // ITfThreadMgrEventSink
  STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
  STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
  STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
  STDMETHODIMP OnPushContext(ITfContext* pic) override;
  STDMETHODIMP OnPopContext(ITfContext* pic) override;

  // ITfKeyEventSink
  STDMETHODIMP OnSetFocus(BOOL fForeground) override;
  STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
  STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
  STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
  STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
  STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

  // ITfCompositionSink
  STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

  // ITfDisplayAttributeProvider
  STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) override;
  STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** ppInfo) override;

  // ITfTextLayoutSink
  STDMETHODIMP OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* pView) override;

  // ITfUIElement / ITfCandidateListUIElement
  STDMETHODIMP GetDescription(BSTR* pbstrDescription) override;
  STDMETHODIMP GetGUID(GUID* pguid) override;
  STDMETHODIMP Show(BOOL bShow) override;
  STDMETHODIMP IsShown(BOOL* pbShow) override;
  STDMETHODIMP GetUpdatedFlags(DWORD* pdwFlags) override;
  STDMETHODIMP GetDocumentMgr(ITfDocumentMgr** ppdim) override;
  STDMETHODIMP GetCount(UINT* puCount) override;
  STDMETHODIMP GetSelection(UINT* puIndex) override;
  STDMETHODIMP GetString(UINT uIndex, BSTR* pbstr) override;
  STDMETHODIMP GetPageIndex(UINT* puIndex, UINT uSize, UINT* puPageCnt) override;
  STDMETHODIMP SetPageIndex(UINT* puIndex, UINT uPageCnt) override;
  STDMETHODIMP GetCurrentPage(UINT* puPage) override;

  HRESULT applyCaptured(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie,
                        const std::wstring& commit, const std::wstring& remaining, std::size_t deleteBefore,
                        const std::wstring& deleteText);
  HRESULT finishCompositionKeepText(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie);
  HRESULT readCaretRect(const std::shared_ptr<CompositionTarget>& target, TfEditCookie cookie, ITfContextView* view,
                        bool selection, RECT* caret, bool* ok);

 private:
  struct KeyDecision {
    bool eaten = false;
    bool mapped = false;
    MappedKey key{};
  };

  enum class ScopeCheck { Clear, Password, Unknown };

  bool contextAllowsInput(ITfContext* context);
  bool composingInContext(ITfContext* context) const;
  bool targetIsCurrent(const std::shared_ptr<CompositionTarget>& target) const;
  bool compartmentNonZero(IUnknown* object, REFGUID guid);
  ScopeCheck passwordScope(ITfContext* context);
  // Also reads the text before the cursor, UTF-8. Empty if the program does not tell.
  bool contextMayLearn(ITfContext* context, std::string* before);
  void maybeLearn(ITfContext* context, const KeyResult& result);
  bool composingMayLearn_ = false;
  KeyDecision decideKey(ITfContext* context, WPARAM wParam, LPARAM lParam);
  bool isModifierKey(WPARAM vk) const;
  // Shift pressed and released alone switches between candidates and direct input.
  // Programs may report a key with the test calls only, or twice.
  void watchShiftDown(WPARAM wParam, LPARAM lParam);
  void watchShiftUp(ITfContext* context, WPARAM wParam);
  void showMode(ITfContext* context);
  void finishOtherContext(ITfContext* context);
  void finishCurrentTarget();
  void handleMappedKey(ITfContext* context, const MappedKey& key);
  void refreshPrefs();
  void refreshPrefsForKey(WPARAM wParam, LPARAM lParam, bool fromTest);
  void applySessionResult(ITfContext* context, const KeyResult& result);
  std::shared_ptr<CompositionTarget> makeTarget(ITfContext* context);
  std::shared_ptr<CompositionTarget> targetForTyping(ITfContext* context);
  void rememberOlderTarget(const std::shared_ptr<CompositionTarget>& target);
  std::shared_ptr<CompositionTarget> findTargetForComposition(ITfComposition* composition);
  void requestApply(ITfContext* context, const std::wstring& commit, const std::wstring& remaining, bool asyncOnly,
                    std::size_t deleteBefore, const std::wstring& deleteText);
  void requestFinish(const std::shared_ptr<CompositionTarget>& target);
  HRESULT requestEditSession(ITfContext* context, DWORD flags, const std::shared_ptr<EditData>& data,
                             HRESULT* sessionHr);
  void updateCandidateUi(ITfContext* context);
  void hideCandidateUi();
  // The server did not answer in time: the candidates come later without another key.
  void retryLater();
  void retryCandidates();
  void refreshModel();
  void maybeRestartServer();
  // Digits go to the program. When the text before the cursor ends with the whole code of a
  // phrase, the bar offers it: Tab or a click replaces the digits, any other key closes the bar.
  // Programs may report a digit with the test call only, so both calls come here.
  void followDigits(ITfContext* context, const KeyDecision& decision, WPARAM wParam);
  bool tabTakesSuggestion(ITfContext* context);
  void dropSuggestions();
  void setUiContext(ITfContext* context);
  RECT compositionCaret(ITfContext* context);
  bool fallbackCaret(RECT* caret) const;
  void startServer();
  void openSettings();
  bool processIsRestricted() const;
  HRESULT adviseSinks();
  void unadviseSinks();
  HRESULT adviseLayout(ITfContext* context);
  void unadviseLayout();
  HRESULT ensureAttributeAtom();
  void chooseCandidate(std::size_t index);
  void selectCandidate(std::size_t index);
  bool candidateCanRemove(std::size_t index) const;
  void removeCandidate(std::size_t index);
  WordKey candidatePinKey(std::size_t index) const;
  void pinCandidate(std::size_t index);
  void resetUiAndSession();

  LONG ref_ = 1;
  ITfThreadMgr* threadMgr_ = nullptr;
  TfClientId clientId_ = 0;
  DWORD threadCookie_ = TF_INVALID_COOKIE;
  DWORD layoutCookie_ = TF_INVALID_COOKIE;
  ITfContext* layoutContext_ = nullptr;
  std::shared_ptr<CompositionTarget> target_;
  std::vector<std::weak_ptr<CompositionTarget>> olderTargets_;
  TfGuidAtom attributeAtom_ = TF_INVALID_GUIDATOM;
  DWORD uiElementId_ = static_cast<DWORD>(-1);
  bool uiBegun_ = false;
  bool appDrawsUi_ = false;
  bool active_ = false;
  bool passive_ = false;
  bool endingComposition_ = false;
  bool shown_ = false;
  bool direct_ = false;  // keys go to the program; for this thread, until the service is left
  bool shiftAlone_ = false;
  ULONGLONG shiftDownAt_ = 0;
  RECT lastCaret_{};
  bool hasLastCaret_ = false;

  PipeSource source_;
  Session session_;
  int retries_ = 0;  // since the last key
  bool suggesting_ = false;  // session_ has suggestions for uiContext_
  Prefs prefs_{};
  bool prefsFetched_ = false;
  ULONGLONG prefsFetchedAt_ = 0;
  ULONGLONG lastTestKeyAt_ = 0;
  WPARAM lastTestWParam_ = 0;
  LPARAM lastTestLParam_ = 0;
  CandidateWindow window_;
  CandidateViewModel model_{};
  ITfContext* uiContext_ = nullptr;
};

HRESULT createTextService(REFIID riid, void** ppv);

}  // namespace mk::win
