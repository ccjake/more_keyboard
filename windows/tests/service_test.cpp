// Loads the input method DLL like a program does, without registering it, and
// types into a small text field made for this test.
// Usage: mk_service_test <path to more_keyboard.dll>
#include <atomic>
#include "ipc.h"
#include "mk/user_words.h"

#include <windows.h>

#include <initguid.h>
#include <inputscope.h>
#include <msctf.h>
#include <olectl.h>
#include <textstor.h>

#include <algorithm>
#include <functional>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

// As in registration.cpp.
const CLSID kService = {0xB0A3C5E1, 0x7D52, 0x4F0B, {0x9C, 0x36, 0x5E, 0x8B, 0x1F, 0x6A, 0x2D, 0x74}};

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

std::string utf8(const std::wstring& s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
  return out;
}

void pump() {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
}

// Objects of the test live on the stack; only the count is kept.
template <typename... I>
struct Com : I... {
  LONG refs = 1;
  STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++refs); }
  STDMETHODIMP_(ULONG) Release() override { return static_cast<ULONG>(--refs); }
};

struct PasswordScope : Com<ITfInputScope> {
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_ITfInputScope) return E_NOINTERFACE;
    *out = static_cast<ITfInputScope*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP GetInputScopes(InputScope** scopes, UINT* count) override {
    *scopes = static_cast<InputScope*>(CoTaskMemAlloc(sizeof(InputScope)));
    if (!*scopes) return E_OUTOFMEMORY;
    **scopes = IS_PASSWORD;
    *count = 1;
    return S_OK;
  }
  STDMETHODIMP GetPhrase(BSTR**, UINT*) override { return E_NOTIMPL; }
  STDMETHODIMP GetRegularExpression(BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetSRGS(BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetXML(BSTR*) override { return E_NOTIMPL; }
};

struct Field : Com<ITextStoreACP> {
  std::wstring text;
  LONG start = 0, end = 0;
  bool password = false;
  bool refuseSync = false;
  HWND window = nullptr;
  ITextStoreACPSink* sink = nullptr;
  DWORD lock = 0;
  DWORD waiting = 0;
  bool attrAsked = false;
  PasswordScope scope;

  void runWaiting() {
    while (waiting && !lock && sink) {
      lock = waiting;
      waiting = 0;
      sink->OnLockGranted(lock);
      lock = 0;
    }
  }

  // The program replaces its text.
  void program(const std::wstring& now) {
    const TS_TEXTCHANGE change{0, size(), static_cast<LONG>(now.size())};
    text = now;
    start = end = static_cast<LONG>(now.size());
    if (!sink) return;
    sink->OnTextChange(0, &change);
    sink->OnSelectionChange();
  }

  // The program deletes its text.
  void empty() {
    const TS_TEXTCHANGE change{0, size(), 0};
    text.clear();
    start = end = 0;
    if (!sink) return;
    sink->OnTextChange(0, &change);
    sink->OnSelectionChange();
  }

  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_ITextStoreACP) return E_NOINTERFACE;
    *out = static_cast<ITextStoreACP*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP AdviseSink(REFIID, IUnknown* unknown, DWORD) override {
    if (sink) return S_OK;
    return unknown->QueryInterface(IID_ITextStoreACPSink, reinterpret_cast<void**>(&sink));
  }
  STDMETHODIMP UnadviseSink(IUnknown*) override {
    if (sink) sink->Release();
    sink = nullptr;
    return S_OK;
  }
  STDMETHODIMP RequestLock(DWORD flags, HRESULT* session) override {
    const bool sync = (flags & TS_LF_SYNC) != 0;
    const DWORD kind = flags & TS_LF_READWRITE;
    if (lock || refuseSync) {
      if (sync) {
        *session = TS_E_SYNCHRONOUS;
        return S_OK;
      }
      waiting |= kind;
      *session = TS_S_ASYNC;
      return S_OK;
    }
    lock = kind;
    *session = sink->OnLockGranted(kind);
    lock = 0;
    runWaiting();
    return S_OK;
  }
  STDMETHODIMP GetStatus(TS_STATUS* s) override {
    s->dwDynamicFlags = 0;
    s->dwStaticFlags = TS_SS_NOHIDDENTEXT;
    return S_OK;
  }
  STDMETHODIMP QueryInsert(LONG a, LONG b, ULONG, LONG* ra, LONG* rb) override {
    *ra = a;
    *rb = b;
    return S_OK;
  }
  STDMETHODIMP GetSelection(ULONG, ULONG count, TS_SELECTION_ACP* s, ULONG* fetched) override {
    *fetched = 0;
    if (!lock) return TS_E_NOLOCK;
    if (!count) return S_OK;
    s[0] = {start, end, {TS_AE_END, FALSE}};
    *fetched = 1;
    return S_OK;
  }
  STDMETHODIMP SetSelection(ULONG count, const TS_SELECTION_ACP* s) override {
    if ((lock & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
    if (count != 1 || s->acpStart < 0 || s->acpEnd > size() || s->acpStart > s->acpEnd) return TS_E_INVALIDPOS;
    start = s->acpStart;
    end = s->acpEnd;
    return S_OK;
  }
  LONG size() const { return static_cast<LONG>(text.size()); }
  STDMETHODIMP GetText(LONG a, LONG b, WCHAR* out, ULONG room, ULONG* written, TS_RUNINFO* runs, ULONG runRoom,
                       ULONG* runCount, LONG* next) override {
    if (!lock) return TS_E_NOLOCK;
    if (b == -1) b = size();
    if (a < 0 || a > b || b > size()) return TS_E_INVALIDPOS;
    ULONG n = static_cast<ULONG>(b - a);
    if (room && n > room) n = room;
    if (room) std::copy_n(text.data() + a, n, out);
    *written = room ? n : 0;
    *runCount = 0;
    if (runRoom && n) {
      runs[0] = {n, TS_RT_PLAIN};
      *runCount = 1;
    }
    *next = a + static_cast<LONG>(n);
    return S_OK;
  }
  void replace(LONG a, LONG b, const WCHAR* t, ULONG n, TS_TEXTCHANGE* change) {
    text.replace(static_cast<std::size_t>(a), static_cast<std::size_t>(b - a), t ? t : L"", t ? n : 0);
    LONG to = a + static_cast<LONG>(n);
    if (change) *change = {a, b, to};
    start = end = to;
  }
  STDMETHODIMP SetText(DWORD, LONG a, LONG b, const WCHAR* t, ULONG n, TS_TEXTCHANGE* change) override {
    if ((lock & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
    if (a < 0 || a > b || b > size()) return TS_E_INVALIDPOS;
    replace(a, b, t, n, change);
    return S_OK;
  }
  STDMETHODIMP GetFormattedText(LONG, LONG, IDataObject**) override { return E_NOTIMPL; }
  STDMETHODIMP GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
  STDMETHODIMP QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* ok) override {
    *ok = FALSE;
    return S_OK;
  }
  STDMETHODIMP InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
  STDMETHODIMP InsertTextAtSelection(DWORD flags, const WCHAR* t, ULONG n, LONG* a, LONG* b,
                                     TS_TEXTCHANGE* change) override {
    if (!lock) return TS_E_NOLOCK;
    if (flags & TS_IAS_QUERYONLY) {
      if (a) *a = start;
      if (b) *b = end;
      return S_OK;
    }
    if ((lock & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
    const LONG from = start;
    replace(start, end, t, n, change);
    if (a) *a = from;
    if (b) *b = end;
    return S_OK;
  }
  STDMETHODIMP InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*, TS_TEXTCHANGE*) override {
    return E_NOTIMPL;
  }
  void ask(ULONG n, const TS_ATTRID* ids) {
    attrAsked = false;
    for (ULONG i = 0; i < n; ++i) attrAsked = attrAsked || ids[i] == GUID_PROP_INPUTSCOPE;
  }
  STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG n, const TS_ATTRID* ids) override {
    ask(n, ids);
    return S_OK;
  }
  STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG n, const TS_ATTRID* ids, DWORD) override {
    ask(n, ids);
    return S_OK;
  }
  STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
  STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* next, BOOL* found,
                                      LONG* offset) override {
    *next = 0;
    *found = FALSE;
    *offset = 0;
    return S_OK;
  }
  STDMETHODIMP RetrieveRequestedAttrs(ULONG room, TS_ATTRVAL* values, ULONG* count) override {
    *count = 0;
    if (!room || !attrAsked || !password) return S_OK;
    values[0].idAttr = GUID_PROP_INPUTSCOPE;
    values[0].dwOverlapId = 0;
    VariantInit(&values[0].varValue);
    values[0].varValue.vt = VT_UNKNOWN;
    values[0].varValue.punkVal = &scope;
    scope.AddRef();
    *count = 1;
    return S_OK;
  }
  STDMETHODIMP GetEndACP(LONG* a) override {
    *a = size();
    return lock ? S_OK : TS_E_NOLOCK;
  }
  STDMETHODIMP GetActiveView(TsViewCookie* v) override {
    *v = 1;
    return S_OK;
  }
  STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
  STDMETHODIMP GetTextExt(TsViewCookie, LONG a, LONG b, RECT* r, BOOL* clipped) override {
    if (!lock) return TS_E_NOLOCK;
    *r = {100 + 10 * a, 100, 100 + 10 * b, 120};
    *clipped = FALSE;
    return S_OK;
  }
  STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override {
    *r = {0, 0, 800, 600};
    return S_OK;
  }
  STDMETHODIMP GetWnd(TsViewCookie, HWND* w) override {
    *w = window;
    return S_OK;
  }
};

// The program draws the candidates itself unless `showBar` is set.
struct UiSink : Com<ITfUIElementSink> {
  bool showBar = false;
  int open = 0;
  DWORD id = 0;
  STDMETHODIMP QueryInterface(REFIID i, void** out) override {
    *out = nullptr;
    if (i != IID_IUnknown && i != IID_ITfUIElementSink) return E_NOINTERFACE;
    *out = static_cast<ITfUIElementSink*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP BeginUIElement(DWORD element, BOOL* show) override {
    ++open;
    id = element;
    *show = showBar ? TRUE : FALSE;
    return S_OK;
  }
  STDMETHODIMP UpdateUIElement(DWORD) override { return S_OK; }
  STDMETHODIMP EndUIElement(DWORD) override {
    --open;
    return S_OK;
  }
};

// Windows gives keys to registered input methods only. This hands the service
// the real thread manager, except that its request for the keys always succeeds.
struct Keystrokes : Com<ITfKeystrokeMgr> {
  IUnknown* owner = nullptr;
  ITfKeyEventSink* sink = nullptr;
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (id != IID_ITfKeystrokeMgr) return owner->QueryInterface(id, out);
    *out = static_cast<ITfKeystrokeMgr*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink* s, BOOL) override {
    if (sink || !s) return E_INVALIDARG;
    sink = s;
    sink->AddRef();
    return S_OK;
  }
  STDMETHODIMP UnadviseKeyEventSink(TfClientId) override {
    if (!sink) return CONNECT_E_NOCONNECTION;
    sink->Release();
    sink = nullptr;
    return S_OK;
  }
  STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override { return E_NOTIMPL; }
  STDMETHODIMP IsPreservedKey(REFGUID, const TF_PRESERVEDKEY*, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP PreserveKey(TfClientId, REFGUID, const TF_PRESERVEDKEY*, const WCHAR*, ULONG) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnpreserveKey(REFGUID, const TF_PRESERVEDKEY*) override { return E_NOTIMPL; }
  STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override { return E_NOTIMPL; }
  STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }
};

struct Threads : Com<ITfThreadMgr> {
  ITfThreadMgrEx* real = nullptr;
  Keystrokes keystrokes;
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (id == IID_ITfKeystrokeMgr) return keystrokes.QueryInterface(id, out);
    if (id != IID_IUnknown && id != IID_ITfThreadMgr) return real->QueryInterface(id, out);
    *out = static_cast<ITfThreadMgr*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP Activate(TfClientId* id) override { return real->Activate(id); }
  STDMETHODIMP Deactivate() override { return real->Deactivate(); }
  STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr** d) override { return real->CreateDocumentMgr(d); }
  STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs** e) override { return real->EnumDocumentMgrs(e); }
  STDMETHODIMP GetFocus(ITfDocumentMgr** d) override { return real->GetFocus(d); }
  STDMETHODIMP SetFocus(ITfDocumentMgr* d) override { return real->SetFocus(d); }
  STDMETHODIMP AssociateFocus(HWND w, ITfDocumentMgr* d, ITfDocumentMgr** old) override {
    return real->AssociateFocus(w, d, old);
  }
  STDMETHODIMP IsThreadFocus(BOOL* f) override { return real->IsThreadFocus(f); }
  STDMETHODIMP GetFunctionProvider(REFCLSID id, ITfFunctionProvider** f) override {
    return real->GetFunctionProvider(id, f);
  }
  STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders** e) override { return real->EnumFunctionProviders(e); }
  STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr** c) override { return real->GetGlobalCompartment(c); }
};

struct Document {
  Field field;
  ITfDocumentMgr* manager = nullptr;
  ITfContext* context = nullptr;
};

struct Program {
  ITfThreadMgrEx* threads = nullptr;
  ITfSource* source = nullptr;
  TfClientId self = 0, service = 0;
  DWORD uiCookie = TF_INVALID_COOKIE;
  UiSink ui;
  HWND window = nullptr;
  IClassFactory* factory = nullptr;
  ITfTextInputProcessorEx* processor = nullptr;
  ITfKeyEventSink* keys = nullptr;
  Threads proxy;
  Document a, b;

  bool open(Document& d) {
    d.field.window = window;
    TfEditCookie cookie = 0;
    return SUCCEEDED(threads->CreateDocumentMgr(&d.manager)) &&
           SUCCEEDED(d.manager->CreateContext(self, 0, static_cast<ITextStoreACP*>(&d.field), &d.context, &cookie)) &&
           SUCCEEDED(d.manager->Push(d.context));
  }
  void close(Document& d) {
    if (d.manager) d.manager->Pop(TF_POPF_ALL);
    if (d.context) d.context->Release();
    if (d.manager) d.manager->Release();
    d.context = nullptr;
    d.manager = nullptr;
  }
  bool activate() {
    HRESULT hr = factory->CreateInstance(nullptr, IID_ITfTextInputProcessorEx, reinterpret_cast<void**>(&processor));
    if (FAILED(hr)) return false;
    proxy.real = threads;
    proxy.keystrokes.owner = threads;
    hr = processor->ActivateEx(&proxy, service, 0);
    if (FAILED(hr)) {
      std::cout << "ActivateEx: 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << "\n";
      return false;
    }
    return SUCCEEDED(processor->QueryInterface(IID_ITfKeyEventSink, reinterpret_cast<void**>(&keys)));
  }
  void deactivate() {
    if (keys) keys->Release();
    keys = nullptr;
    if (processor) {
      processor->Deactivate();
      processor->Release();
      check(!proxy.keystrokes.sink && proxy.refs == 1 && proxy.keystrokes.refs == 1, "service gives everything back");
    }
    processor = nullptr;
  }
  void focus(Document& d) {
    ITfDocumentMgr* before = nullptr;
    threads->GetFocus(&before);
    threads->SetFocus(d.manager);
    // Windows reports this only to the program in the foreground, which a test is not.
    ITfThreadMgrEventSink* events = nullptr;
    if (before != d.manager && processor &&
        SUCCEEDED(processor->QueryInterface(IID_ITfThreadMgrEventSink, reinterpret_cast<void**>(&events)))) {
      events->OnSetFocus(d.manager, before);
      events->Release();
    }
    if (before) before->Release();
    pump();
  }
  void clear(Document& d) {
    focus(b);
    focus(a);
    focus(d);
    d.field.runWaiting();
    d.field.empty();
  }
  // Returns whether the input method took the key. The program gets the rest.
  bool key(Document& d, UINT vk, std::vector<int> held = {}) {
    BYTE state[256] = {};
    for (int h : held) state[h] = 0x80;
    SetKeyboardState(state);
    const LPARAM down = 1 | (static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16);
    BOOL test = FALSE, eaten = FALSE, up = FALSE;
    keys->OnTestKeyDown(d.context, vk, down, &test);
    keys->OnKeyDown(d.context, vk, down, &eaten);
    check(test == eaten, "test and real key agree for key " + std::to_string(vk));
    keys->OnTestKeyUp(d.context, vk, down | 0xC0000000, &up);
    check(!up, "key up is passed on");
    keys->OnKeyUp(d.context, vk, down | 0xC0000000, &up);
    check(!up, "key up is passed on");
    BYTE none[256] = {};
    SetKeyboardState(none);
    return eaten != FALSE;
  }
  void type(Document& d, const std::string& s) {
    for (char c : s) {
      const bool letter = c >= 'a' && c <= 'z';
      check(key(d, c == ',' ? VK_OEM_COMMA : letter ? static_cast<UINT>(c - 'a' + 'A') : static_cast<UINT>(c)),
            std::string("key is taken: ") + c);
    }
  }
};

std::atomic<bool> g_english{false};
std::atomic<int> g_stallMs{0};  // the server is busy that long, once

void expect(const Document& d, const std::wstring& want, const std::string& name) {
  check(d.field.text == want, name + ": got \"" + utf8(d.field.text) + "\", want \"" + utf8(want) + "\"");
  check(d.field.start == d.field.end && d.field.end == d.field.size(), name + ": caret at the end");
}

void setFlag(IUnknown* object, REFGUID id, TfClientId client, LONG value) {
  ITfCompartmentMgr* m = nullptr;
  ITfCompartment* c = nullptr;
  if (SUCCEEDED(object->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&m)))) {
    if (SUCCEEDED(m->GetCompartment(id, &c))) {
      VARIANT v;
      VariantInit(&v);
      v.vt = VT_I4;
      v.lVal = value;
      c->SetValue(client, &v);
      c->Release();
    }
    m->Release();
  }
}

std::wstring firstCandidate(Program& p) {
  std::wstring text;
  ITfUIElementMgr* manager = nullptr;
  ITfUIElement* element = nullptr;
  ITfCandidateListUIElement* list = nullptr;
  p.threads->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&manager));
  if (manager && SUCCEEDED(manager->GetUIElement(p.ui.id, &element)) && element) {
    element->QueryInterface(IID_ITfCandidateListUIElement, reinterpret_cast<void**>(&list));
    BSTR first = nullptr;
    if (list && SUCCEEDED(list->GetString(0, &first)) && first) text = first;
    SysFreeString(first);
  }
  if (list) list->Release();
  if (element) element->Release();
  if (manager) manager->Release();
  return text;
}

void run(Program& p) {
  Document& a = p.a;
  Document& b = p.b;

  p.clear(a);
  check(!p.key(a, VK_SPACE) && !p.key(a, VK_RETURN) && !p.key(a, VK_BACK), "idle keys belong to the program");
  p.type(a, "nihao");
  expect(a, L"nihao", "input is shown");
  check(p.ui.open == 1, "candidates are announced");
  ITfUIElementMgr* uim = nullptr;
  ITfUIElement* element = nullptr;
  p.threads->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&uim));
  if (uim && SUCCEEDED(uim->GetUIElement(p.ui.id, &element)) && element) {
    ITfCandidateListUIElement* list = nullptr;
    element->QueryInterface(IID_ITfCandidateListUIElement, reinterpret_cast<void**>(&list));
    UINT count = 0;
    BSTR first = nullptr;
    check(list && SUCCEEDED(list->GetCount(&count)) && count > 0 && SUCCEEDED(list->GetString(0, &first)) &&
              first && std::wstring(first) == L"你好", "program can read the candidates");
    SysFreeString(first);
    if (list) list->Release();
    element->Release();
  } else {
    check(false, "candidate list is available");
  }
  if (uim) uim->Release();
  check(p.key(a, VK_SPACE), "space is taken");
  expect(a, L"你好", "word is committed");
  check(p.ui.open == 0, "candidates are closed");

  p.type(a, ",");
  expect(a, L"你好，", "punctuation without composition");
  p.type(a, "haus");
  p.key(a, VK_SPACE);
  expect(a, L"你好，Haus ", "German follows without switching");
  p.type(a, "nihao");
  p.key(a, VK_BACK);
  expect(a, L"你好，Haus niha", "backspace edits the input");
  p.key(a, VK_ESCAPE);
  expect(a, L"你好，Haus ", "escape removes only the input");
  p.type(a, "xyz");
  p.key(a, VK_RETURN);
  expect(a, L"你好，Haus xyz", "enter commits the input");

  p.clear(a);
  p.type(a, "nihaohaus");
  p.type(a, "1");
  check(a.field.text.rfind(L"你好", 0) == 0 || a.field.text == L"nihaohaus", "first part is committed");
  p.clear(a);

  check(!p.key(a, 'C', {VK_CONTROL, VK_LCONTROL}), "shortcut while idle");
  p.type(a, "ni");
  check(p.key(a, 'C', {VK_CONTROL, VK_LCONTROL}), "shortcut while composing is ignored");
  check(p.key(a, VK_DELETE), "unknown key while composing is ignored");
  check(!p.key(a, VK_CONTROL), "modifier key is passed on");
  expect(a, L"ni", "and changes nothing");

  // Another field gets the focus.
  p.focus(b);
  check(a.field.text == L"ni" && p.ui.open == 0, "text stays when the focus moves");
  check(!p.key(b, VK_BACK), "no composition in the new field");
  p.clear(b);
  p.type(b, "nihao");
  p.key(b, VK_SPACE);
  expect(b, L"你好", "typing goes on in the new field");

  // The program ends the composition.
  p.clear(a);
  p.type(a, "nihao");
  ITfContextOwnerCompositionServices* owner = nullptr;
  a.context->QueryInterface(IID_ITfContextOwnerCompositionServices, reinterpret_cast<void**>(&owner));
  check(owner && SUCCEEDED(owner->TerminateComposition(nullptr)), "composition can be ended");
  if (owner) owner->Release();
  pump();
  check(a.field.text == L"nihao" && !p.key(a, VK_BACK) && p.ui.open == 0, "program ended the composition");

  // The whole program loses the focus.
  p.clear(a);
  p.type(a, "nihao");
  p.keys->OnSetFocus(FALSE);
  pump();
  check(a.field.text == L"nihao" && p.ui.open == 0 && !p.key(a, VK_BACK), "program loses the focus");
  p.keys->OnSetFocus(TRUE);

  // Edits are only allowed later.
  p.clear(a);
  p.type(a, "nihao");
  a.field.refuseSync = true;
  check(p.key(a, VK_SPACE), "space is taken although edits are refused");
  check(a.field.text == L"nihao", "nothing is written yet");
  a.field.refuseSync = false;
  a.field.runWaiting();
  pump();
  expect(a, L"你好", "late edit is written exactly once");

  // The focus moves while edits are still waiting.
  p.clear(a);
  p.type(a, "nihao");
  a.field.refuseSync = true;
  p.key(a, VK_SPACE);
  p.focus(b);
  p.type(b, "hao");
  p.key(b, VK_SPACE);
  check(a.field.text == L"nihao", "waiting edit has not run");
  expect(b, L"你好好", "other field is not disturbed");
  a.field.refuseSync = false;
  a.field.runWaiting();
  pump();
  expect(a, L"你好", "waiting edit reaches its own field");
  p.clear(b);
  a.field.empty();
  p.focus(a);
  a.field.refuseSync = true;
  p.keys->OnSetFocus(FALSE);
  a.field.refuseSync = false;
  p.type(a, "ha");
  a.field.refuseSync = true;
  p.key(a, 'O');
  p.focus(b);
  p.type(b, "ni");
  a.field.refuseSync = false;
  a.field.runWaiting();
  pump();
  expect(a, L"hao", "unfinished input stays in its own field");
  expect(b, L"ni", "new input is not disturbed");
  p.key(b, VK_SPACE);
  expect(b, L"你", "new input goes on");
  p.focus(a);
  p.type(a, "ni");
  p.key(a, VK_SPACE);
  expect(a, L"hao你", "old input is not replaced");

  // Passwords and disabled fields.
  p.clear(a);
  a.field.password = true;
  for (char c : std::string("NIHAO1")) check(!p.key(a, static_cast<UINT>(c)), "password key is not touched");
  check(a.field.text.empty() && p.ui.open == 0, "nothing is shown for a password");
  a.field.password = false;
  a.field.refuseSync = true;
  check(!p.key(a, 'N'), "unknown kind of field is not touched");
  a.field.refuseSync = false;
  a.field.runWaiting();
  for (REFGUID id : {GUID_COMPARTMENT_KEYBOARD_DISABLED, GUID_COMPARTMENT_EMPTYCONTEXT}) {
    setFlag(a.context, id, p.self, 1);
    check(!p.key(a, 'N') && a.field.text.empty(), "disabled field is not touched");
    setFlag(a.context, id, p.self, 0);
  }
  p.clear(a);

  // A click on the second candidate.
  p.ui.showBar = true;
  p.type(a, "hao");
  HWND bar = nullptr;
  EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM out) -> BOOL {
    wchar_t name[64] = {};
    GetClassNameW(w, name, 64);
    if (std::wstring(name) != L"more_keyboard.candidate" || !IsWindowVisible(w)) return TRUE;
    *reinterpret_cast<HWND*>(out) = w;
    return FALSE;
  }, reinterpret_cast<LPARAM>(&bar));
  check(bar != nullptr, "bar is visible");
  if (bar) {
    check(GetFocus() != bar && GetActiveWindow() != bar, "bar does not take the focus");
    RECT r{};
    GetClientRect(bar, &r);
    SendMessageW(bar, WM_PAINT, 0, 0);
    for (int x = 0; x < r.right && a.field.text == L"hao"; x += 4) {
      // From the right, so that not the first candidate is hit.
      SendMessageW(bar, WM_LBUTTONUP, 0, MAKELPARAM(r.right - 1 - x, r.bottom / 2));
    }
    pump();
    check(a.field.text != L"hao" || !p.key(a, VK_BACK), "click chooses a candidate");
    check(!IsWindowVisible(bar), "bar is hidden afterwards");
  }
  p.clear(a);
  p.ui.showBar = false;

  // Anything goes, in any order.
  std::mt19937 rng(11);
  const std::vector<UINT> pool{'A', 'H', 'I', 'N', 'O', 'U', 'S', '1', '2', '3', '6', VK_SPACE, VK_SPACE, VK_RETURN,
                               VK_BACK, VK_ESCAPE, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_TAB, VK_OEM_COMMA,
                               VK_OEM_PERIOD, VK_DELETE, VK_OEM_6};
  for (int i = 0; i < 3000; ++i) {
    Document& d = rng() % 2 ? a : b;
    if (rng() % 40 == 0) p.focus(d);
    d.field.refuseSync = rng() % 10 == 0;
    p.key(d, pool[rng() % pool.size()]);
    d.field.refuseSync = false;
    if (rng() % 3 == 0) {
      a.field.runWaiting();
      b.field.runWaiting();
    }
    if (i % 50 == 0) pump();
  }
  a.field.runWaiting();
  b.field.runWaiting();
  p.clear(a);
  p.type(a, "nihao");
  p.key(a, VK_SPACE);
  check(a.field.text.size() >= 2 && a.field.text.substr(a.field.text.size() - 2) == L"你好",
        "still works after random keys");
  p.clear(a);

  // A German word gets a space; a period right after it changes places with the space.
  p.type(a, "haus");
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  expect(a, L"Haus ", "German word and its space");
  check(p.key(a, VK_OEM_PERIOD), "period after the space is taken");
  a.field.runWaiting();
  expect(a, L"Haus. ", "period and space change places");
  check(p.key(a, VK_SPACE), "a space out of habit is taken");
  a.field.runWaiting();
  expect(a, L"Haus. ", "and does not become a second space");
  p.type(a, "haus");
  p.key(a, VK_SPACE);
  p.key(a, VK_OEM_COMMA);
  a.field.runWaiting();
  expect(a, L"Haus. Haus, ", "the next word follows");
  p.clear(a);
  // Not when the space is not ours any more.
  p.type(a, "haus");
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  a.field.program(L"Haus!");
  p.key(a, VK_OEM_PERIOD);
  a.field.runWaiting();
  check(a.field.text.rfind(L"Haus!", 0) == 0, "text that changed is never deleted: " + utf8(a.field.text));
  check(a.field.text.find(L' ') == std::wstring::npos, "and gets no space: " + utf8(a.field.text));
  p.clear(a);

  // Shift alone: keys go to the program as they are, until Shift alone again.
  p.type(a, "nihao");
  check(!p.key(a, VK_SHIFT), "Shift is passed on");
  a.field.runWaiting();
  expect(a, L"nihao", "the letters stay as typed");
  check(p.ui.open == 0, "Shift closes the candidates");
  for (UINT vk : {static_cast<UINT>('N'), static_cast<UINT>('1'), static_cast<UINT>(VK_OEM_COMMA), static_cast<UINT>(VK_SPACE)}) {
    check(!p.key(a, vk), "direct input: the program gets key " + std::to_string(vk));
  }
  check(!p.key(a, 'N', {VK_SHIFT, VK_LSHIFT}), "also a capital letter");
  p.clear(a);
  check(!p.key(a, 'N'), "it stays in another field");
  p.key(a, VK_SHIFT);
  p.type(a, "nihao");
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  expect(a, L"你好", "Shift again: candidates are back");
  p.clear(a);
  // Shift used with something else is not a switch.
  const LPARAM shiftKey = 1 | (static_cast<LPARAM>(MapVirtualKeyW(VK_SHIFT, MAPVK_VK_TO_VSC)) << 16);
  BOOL eaten = FALSE;
  auto shift = [&](bool down) {
    if (down) p.keys->OnTestKeyDown(a.context, VK_SHIFT, shiftKey, &eaten);
    else p.keys->OnTestKeyUp(a.context, VK_SHIFT, shiftKey | 0xC0000000, &eaten);
  };
  shift(true);
  p.key(a, 'H', {VK_SHIFT, VK_LSHIFT});
  shift(false);
  p.type(a, "aus");
  check(p.ui.open == 1, "a capital letter does not switch");
  p.clear(a);
  shift(true);
  Sleep(600);
  shift(false);
  p.type(a, "ni");
  check(p.ui.open == 1, "Shift held for long does not switch");
  p.clear(a);
  p.key(a, VK_SHIFT, {VK_CONTROL});
  p.type(a, "ni");
  check(p.ui.open == 1, "Ctrl+Shift does not switch");
  p.clear(a);
  shift(true);
  shift(false);  // many programs only test the keys they do not get
  check(!p.key(a, 'N'), "the test calls are enough");
  shift(true);
  shift(false);
  p.type(a, "ni");
  p.clear(a);

  // The language of the text that is already there goes first, whoever wrote it.
  struct Before {
    const wchar_t* text;
    const wchar_t* want;
  };
  for (const Before& t : {Before{L"Danke, Haus ", L"Danke, Haus man "}, Before{L"你好你好", L"你好你好慢"},
                          Before{L"Haus, danke.\n你好，好", L"Haus, danke.\n你好，好慢"}}) {
    p.clear(a);  // also forgets the last word
    a.field.program(t.text);
    p.type(a, "man");
    p.key(a, VK_SPACE);
    a.field.runWaiting();
    expect(a, t.want, "language of the text before");
  }
  p.clear(a);
  // Only what stands before the cursor counts.
  a.field.program(L"你好你好 Haus danke Haus ");
  a.field.start = a.field.end = 4;
  a.field.sink->OnSelectionChange();
  p.type(a, "man");
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  check(a.field.text == L"你好你好慢 Haus danke Haus ", "text behind the cursor does not count: " + utf8(a.field.text));
  p.clear(a);

  // Codes of phrases that start with digits. The digits go to the program, as ever.
  auto digits = [&](Document& d, const std::string& s) {
    for (char c : s) {
      check(!p.key(d, static_cast<UINT>(c)), std::string("digit goes to the program: ") + c);
      d.field.program(d.field.text + static_cast<wchar_t>(c));
    }
  };
  auto offered = [&] {
    const ULONGLONG begin = GetTickCount64();
    while (GetTickCount64() - begin < 200) {
      pump();
      Sleep(5);
    }
    return p.ui.open == 1 ? firstCandidate(p) : std::wstring();
  };
  a.field.program(L"Tel. ");
  digits(a, "77");
  check(offered().empty(), "nothing before the code is complete");
  digits(a, "8");
  check(offered() == L"上海市", "the phrase is offered");
  check(p.key(a, VK_TAB), "Tab takes it");
  a.field.runWaiting();
  expect(a, L"Tel. 上海市", "in place of the digits");
  check(p.ui.open == 0 && !p.key(a, VK_TAB), "the next Tab belongs to the program");
  for (UINT vk : {static_cast<UINT>(VK_SPACE), static_cast<UINT>(VK_RETURN), static_cast<UINT>(VK_BACK), static_cast<UINT>(VK_ESCAPE),
                  static_cast<UINT>(VK_LEFT), static_cast<UINT>('1')}) {
    p.clear(a);
    digits(a, "778");
    check(offered() == L"上海市", "offered again");
    check(!p.key(a, vk) && p.ui.open == 0, "another key keeps the digits: " + std::to_string(vk));
    a.field.runWaiting();
    expect(a, L"778", "digits stay");
  }
  p.clear(a);
  digits(a, "778");
  check(!p.key(a, VK_TAB), "Tab right after the digits belongs to the program");
  check(offered().empty(), "and ends it");
  p.clear(a);
  digits(a, "9778");
  check(offered().empty(), "not at the end of a longer number");
  p.clear(a);
  digits(a, "778");
  offered();
  check(!p.key(a, VK_TAB, {VK_SHIFT, VK_LSHIFT}), "Shift+Tab belongs to the program");
  p.clear(a);
  digits(a, "778");
  offered();
  a.field.program(L"778 and more");
  check(!p.key(a, VK_TAB), "nothing is replaced elsewhere");
  expect(a, L"778 and more", "text that changed stays");
  p.clear(a);
  a.field.password = true;
  digits(a, "778");
  check(offered().empty(), "nothing for a password");
  a.field.password = false;
  p.clear(a);
  digits(a, "778");
  offered();
  p.focus(b);
  check(p.ui.open == 0 && !p.key(b, VK_TAB), "another field ends it");
  p.focus(a);
  p.clear(a);
  a.field.program(L"Nr. ");
  digits(a, "7");
  p.type(a, "ni");
  check(firstCandidate(p) == L"北京市", "letters after the digit: " + utf8(firstCandidate(p)));
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  expect(a, L"Nr. 北京市", "digit and letters are replaced");
  p.clear(a);

  // Chinese punctuation after Chinese, unless the server says English only.
  p.type(a, "nihao");
  p.key(a, VK_SPACE);
  p.key(a, VK_OEM_COMMA);
  a.field.runWaiting();
  expect(a, L"你好，", "Chinese comma after Chinese");
  p.clear(a);
  g_english = true;
  Sleep(1200);  // the input method asks again after a second
  p.type(a, "nihao");
  p.key(a, VK_SPACE);
  check(!p.key(a, VK_OEM_COMMA), "comma goes to the program as it is");
  a.field.runWaiting();
  expect(a, L"你好", "no Chinese comma with English punctuation");
  g_english = false;
  Sleep(1200);
  p.clear(a);

  // A server that is busy for a moment: the candidates come without another key.
  Sleep(1100);  // the next key asks for the settings, which is where the server waits
  g_stallMs = 700;
  p.type(a, "nihao");
  check(firstCandidate(p) == L"nihao", "only the letters while the server is busy");
  const ULONGLONG begin = GetTickCount64();
  while (firstCandidate(p) != L"你好" && GetTickCount64() - begin < 5000) {
    pump();
    Sleep(10);
  }
  check(firstCandidate(p) == L"你好", "candidates come by themselves");
  p.key(a, VK_SPACE);
  a.field.runWaiting();
  expect(a, L"你好", "and can be taken");
  p.clear(a);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc != 2) return 2;
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;

  // Answers instead of the installed server, with a few words only.
  mk::Engine engine;
  std::istringstream zh("你好\tni hao\t100\n好\thao\t50\n号\thao\t40\n你\tni\t60\n慢\tman\t30\n");
  std::istringstream de("Haus\t50\ndanke\t100\nman\t30\n");
  engine.loadPinyin(zh);
  engine.loadGerman(de);
  mk::UserWords words("0123456789abcdef0123456789abcdef");
  words.addPhrase(mk::UserWords::phraseKey("778", "上海市"), 1);
  words.addPhrase(mk::UserWords::phraseKey("7ni", "北京市"), 2);
  engine.setUserWords(words);
  mk::win::PipeServer server(engine, mk::win::defaultPipeName(), {}, {}, [] {
    Sleep(static_cast<DWORD>(g_stallMs.exchange(0)));
    mk::win::Prefs prefs;
    prefs.englishPunct = g_english.load();
    return prefs;
  });
  if (!server.start()) {
    std::cout << "SKIPPED: the input method server is already running\n";
    return 77;
  }

  HMODULE dll = LoadLibraryW(argv[1]);
  check(dll != nullptr, "DLL loads");
  if (!dll) return 1;
  auto getClass = reinterpret_cast<HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**)>(
      reinterpret_cast<void*>(GetProcAddress(dll, "DllGetClassObject")));
  auto canUnload = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(
      reinterpret_cast<void*>(GetProcAddress(dll, "DllCanUnloadNow")));
  check(getClass && canUnload, "exports");
  if (!getClass || !canUnload) return 1;
  check(canUnload() == S_OK, "unused at first");

  static Program p;
  p.window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
  void* none = nullptr;
  check(getClass(IID_IUnknown, IID_IClassFactory, &none) == CLASS_E_CLASSNOTAVAILABLE, "unknown class");
  check(SUCCEEDED(getClass(kService, IID_IClassFactory, reinterpret_cast<void**>(&p.factory))), "class factory");
  bool ready = p.factory && SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfThreadMgrEx,
                                          reinterpret_cast<void**>(&p.threads)));
  // Without other input methods, and with the candidates given to the program.
  ready = ready && SUCCEEDED(p.threads->ActivateEx(&p.self, TF_TMAE_NOACTIVATETIP | TF_TMAE_UIELEMENTENABLEDONLY));
  ITfClientId* ids = nullptr;
  ready = ready && SUCCEEDED(p.threads->QueryInterface(IID_ITfClientId, reinterpret_cast<void**>(&ids)));
  ready = ready && SUCCEEDED(ids->GetClientId(kService, &p.service));
  if (ids) ids->Release();
  ready = ready && SUCCEEDED(p.threads->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&p.source)));
  ready = ready && SUCCEEDED(p.source->AdviseSink(IID_ITfUIElementSink, static_cast<ITfUIElementSink*>(&p.ui), &p.uiCookie));
  ready = ready && p.open(p.a) && p.open(p.b);
  check(ready, "text fields are ready");

  if (ready) {
    for (int round = 0; round < 2; ++round) {
      p.focus(p.a);
      const bool active = p.activate();
      check(active, "service is activated");
      if (active) {
        run(p);
        check(canUnload() == S_FALSE, "in use");
        // Ends in the middle of a word.
        p.type(p.a, "nihao");
      }
      p.deactivate();
      pump();
      check(p.ui.open == 0, "no candidates are left open");
      if (active) check(p.a.field.text == L"nihao", "text stays after deactivation");
      p.a.field.empty();
    }
  }
  if (p.source) {
    p.source->UnadviseSink(p.uiCookie);
    p.source->Release();
  }
  p.close(p.a);
  p.close(p.b);
  if (p.threads) {
    p.threads->Deactivate();
    p.threads->Release();
  }
  if (p.factory) p.factory->Release();
  pump();
  check(canUnload() == S_OK, "nothing is left, DLL can be unloaded");
  FreeLibrary(dll);
  DestroyWindow(p.window);
  server.stop();
  CoUninitialize();
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
