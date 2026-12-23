#include "candidate_window.h"

#include "../ui/theme.h"
#include "registration.h"

#include <dwmapi.h>

namespace mk::win {
namespace {

constexpr UINT_PTR kNoticeTimer = 1;
constexpr UINT kNoticeMs = 1000;
constexpr UINT_PTR kRetryTimer = 2;
constexpr wchar_t kClassName[] = L"more_keyboard.candidate";
constexpr DWORD kCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kCornerRound = 2;        // DWMWCP_ROUND
constexpr DWORD kBorderColor = 34;       // DWMWA_BORDER_COLOR

HINSTANCE g_classModule = nullptr;
ATOM g_classAtom = 0;

UINT monitorDpi(HMONITOR monitor) {
  UINT dpi = 0;
  HMODULE shcore = LoadLibraryW(L"shcore.dll");
  if (shcore != nullptr) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"));
    if (fn != nullptr) {
      UINT x = 96;
      UINT y = 96;
      if (SUCCEEDED(fn(monitor, 0, &x, &y)) && x != 0) dpi = x;
    }
    FreeLibrary(shcore);
  }
  if (dpi == 0) {  // only without a value for this monitor
    HDC dc = GetDC(nullptr);
    if (dc != nullptr) {
      const int caps = GetDeviceCaps(dc, LOGPIXELSX);
      if (caps > 0) dpi = static_cast<UINT>(caps);
      ReleaseDC(nullptr, dc);
    }
  }
  return dpi == 0 ? 96 : dpi;
}

}  // namespace

bool registerCandidateWindowClass(HINSTANCE module) {
  if (g_classAtom != 0) return true;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
  wc.lpfnWndProc = CandidateWindow::wndProc;
  wc.hInstance = module;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClassName;
  g_classAtom = RegisterClassExW(&wc);
  if (g_classAtom == 0) return false;
  g_classModule = module;
  return true;
}

void unregisterCandidateWindowClass() {
  if (g_classAtom == 0) return;
  UnregisterClassW(kClassName, g_classModule);
  g_classAtom = 0;
  g_classModule = nullptr;
}

CandidateWindow::CandidateWindow() = default;

CandidateWindow::~CandidateWindow() {
  hide();
  if (hwnd_ != nullptr) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void CandidateWindow::setChooseCallback(ChooseCallback callback) { choose_ = std::move(callback); }

void CandidateWindow::setSelectCallback(IndexCallback callback) { select_ = std::move(callback); }

void CandidateWindow::setRemoveCallback(IndexCallback callback) { remove_ = std::move(callback); }

void CandidateWindow::setCanRemoveCallback(CanRemoveCallback callback) { canRemove_ = std::move(callback); }

void CandidateWindow::setPinCallback(IndexCallback callback) { pin_ = std::move(callback); }

void CandidateWindow::setCanPinCallback(CanRemoveCallback callback) { canPin_ = std::move(callback); }

void CandidateWindow::setSettingsCallback(std::function<void()> callback) { settings_ = std::move(callback); }

void CandidateWindow::setRetryCallback(std::function<void()> callback) { retry_ = std::move(callback); }

void CandidateWindow::selectAt(std::size_t index) {
  if (index >= model_.items.size()) return;
  model_.selected = index;
  if (hwnd_ != nullptr) InvalidateRect(hwnd_, nullptr, FALSE);
  if (select_) select_(index);
}

void CandidateWindow::showWordMenu(POINT screen, bool pin, bool remove) {
  if (hwnd_ == nullptr) return;
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) return;
  if (pin) AppendMenuW(menu, MF_STRING, 2, L"放到首位");
  if (remove) AppendMenuW(menu, MF_STRING, 1, L"删除选词");
  const HWND previous = GetForegroundWindow();
  const UINT cmd =
      TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, hwnd_, nullptr);
  PostMessageW(hwnd_, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (previous != nullptr && previous != hwnd_ && IsWindow(previous)) {
    SetForegroundWindow(previous);
  }
  if (cmd == 1 && remove_) remove_(model_.selected);
  if (cmd == 2 && pin_) pin_(model_.selected);
}

bool CandidateWindow::ensureWindow() {
  if (hwnd_ != nullptr) return true;
  HINSTANCE module = g_module != nullptr ? g_module : GetModuleHandleW(nullptr);
  if (!registerCandidateWindowClass(module)) return false;
  hwnd_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClassName, L"", WS_POPUP, 0, 0, 0, 0,
                          nullptr, nullptr, module, this);
  if (hwnd_ == nullptr) return false;
  applyRoundedCorners();
  return true;
}

void CandidateWindow::applyRoundedCorners() {
  if (hwnd_ == nullptr) return;
  DwmSetWindowAttribute(hwnd_, kCornerPreference, &kCornerRound, sizeof(kCornerRound));
}

UINT CandidateWindow::dpiForCaret(const RECT& caret) const {
  POINT pt{caret.left, caret.top};
  HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  return monitorDpi(monitor);
}

RECT CandidateWindow::workArea(const RECT& caret) const {
  POINT pt{caret.left, caret.top};
  HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) return info.rcWork;
  RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
  return work;
}

bool CandidateWindow::readDarkTheme() const {
  return systemDark();
}

void CandidateWindow::relayout() {
  if (hwnd_ == nullptr) return;
  HDC dc = GetDC(hwnd_);
  if (dc == nullptr) return;
  const RECT work = workArea(caret_);
  const int maxWidth = work.right - work.left;
  layout_ = layoutCandidates(dc, model_, dpi_, maxWidth > 0 ? maxWidth : 1);
  ReleaseDC(hwnd_, dc);
}

void CandidateWindow::reposition() {
  if (hwnd_ == nullptr || layout_.size.cx <= 0 || layout_.size.cy <= 0) return;
  const POINT p = placeBar(caret_, layout_.size, workArea(caret_), dpi_);
  SetWindowPos(hwnd_, HWND_TOPMOST, p.x, p.y, layout_.size.cx, layout_.size.cy, SWP_NOACTIVATE);
}

void CandidateWindow::show(const CandidateViewModel& model, const RECT& caret) {
  model_ = model;
  caret_ = caret;
  dpi_ = dpiForCaret(caret);
  dark_ = readDarkTheme();
  if (!ensureWindow()) return;
  KillTimer(hwnd_, kNoticeTimer);
  const COLORREF border = makeTheme(dark_).border;
  DwmSetWindowAttribute(hwnd_, kBorderColor, &border, sizeof(border));
  relayout();
  reposition();
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  InvalidateRect(hwnd_, nullptr, FALSE);
  visible_ = true;
}

void CandidateWindow::showNotice(const std::wstring& text, const RECT& caret) {
  CandidateViewModel model;
  model.items.push_back(text);
  model.notice = true;
  show(model, caret);
  if (hwnd_ != nullptr) SetTimer(hwnd_, kNoticeTimer, kNoticeMs, nullptr);
}

void CandidateWindow::update(const CandidateViewModel& model) {
  model_ = model;
  if (!visible_ || hwnd_ == nullptr) return;
  relayout();
  reposition();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void CandidateWindow::retryIn(UINT ms) {
  if (ensureWindow()) SetTimer(hwnd_, kRetryTimer, ms, nullptr);
}

void CandidateWindow::moveTo(const RECT& caret) {
  caret_ = caret;
  if (!visible_ || hwnd_ == nullptr) return;
  dpi_ = dpiForCaret(caret);
  relayout();
  reposition();
}

void CandidateWindow::hide() {
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kNoticeTimer);
    KillTimer(hwnd_, kRetryTimer);
    ShowWindow(hwnd_, SW_HIDE);
  }
  visible_ = false;
}

void CandidateWindow::paint() {
  PAINTSTRUCT ps{};
  HDC hdc = BeginPaint(hwnd_, &ps);
  if (hdc == nullptr) return;
  const int width = layout_.size.cx;
  const int height = layout_.size.cy;
  if (width > 0 && height > 0) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
    if (mem != nullptr && bitmap != nullptr) {
      HGDIOBJ old = SelectObject(mem, bitmap);
      drawCandidates(mem, model_, layout_, dpi_, dark_);
      BitBlt(hdc, 0, 0, width, height, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old);
    }
    if (bitmap != nullptr) DeleteObject(bitmap);
    if (mem != nullptr) DeleteDC(mem);
  }
  EndPaint(hwnd_, &ps);
}

LRESULT CandidateWindow::handle(UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      paint();
      return 0;
    case WM_SETCURSOR: {
      POINT pt{};
      if (GetCursorPos(&pt) && ScreenToClient(hwnd_, &pt) && hitSettings(layout_, pt)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;
    }
    case WM_TIMER:
      if (wParam == kRetryTimer) {
        KillTimer(hwnd_, kRetryTimer);
        if (retry_) retry_();
        return 0;
      }
      if (wParam != kNoticeTimer) break;
      if (model_.notice) hide();
      return 0;
    case WM_LBUTTONUP: {
      if (model_.notice) return 0;
      POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
      if (hitSettings(layout_, pt)) {
        if (settings_) settings_();
        return 0;
      }
      const int index = hitTest(layout_, pt);
      if (index >= 0 && choose_) choose_(static_cast<std::size_t>(index));
      return 0;
    }
    case WM_RBUTTONUP: {
      if (model_.notice) return 0;
      POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
      if (hitSettings(layout_, pt)) return 0;
      const int index = hitTest(layout_, pt);
      if (index < 0) return 0;
      selectAt(static_cast<std::size_t>(index));
      const bool pin = canPin_ && canPin_(static_cast<std::size_t>(index));
      const bool remove = canRemove_ && canRemove_(static_cast<std::size_t>(index));
      if (pin || remove) {
        POINT screen = pt;
        ClientToScreen(hwnd_, &screen);
        showWordMenu(screen, pin, remove);
      }
      return 0;
    }
    case WM_CONTEXTMENU:
      return 0;
    case WM_NCHITTEST:
      return HTCLIENT;
    default:
      return DefWindowProcW(hwnd_, msg, wParam, lParam);
  }
  return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

LRESULT CALLBACK CandidateWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  try {
    CandidateWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      self = static_cast<CandidateWindow*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
      if (self != nullptr) self->hwnd_ = hwnd;
    } else {
      self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) return self->handle(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  } catch (...) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }
}

}  // namespace mk::win
