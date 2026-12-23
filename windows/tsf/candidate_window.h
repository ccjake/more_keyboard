#pragma once

#include "candidate_view.h"

#include <windows.h>

#include <functional>

namespace mk::win {

bool registerCandidateWindowClass(HINSTANCE module);
void unregisterCandidateWindowClass();

class CandidateWindow {
 public:
  using ChooseCallback = std::function<void(std::size_t index)>;
  using IndexCallback = std::function<void(std::size_t index)>;
  using CanRemoveCallback = std::function<bool(std::size_t index)>;

  CandidateWindow();
  ~CandidateWindow();

  CandidateWindow(const CandidateWindow&) = delete;
  CandidateWindow& operator=(const CandidateWindow&) = delete;

  void setChooseCallback(ChooseCallback callback);
  void setSelectCallback(IndexCallback callback);
  void setRemoveCallback(IndexCallback callback);
  void setCanRemoveCallback(CanRemoveCallback callback);
  void setPinCallback(IndexCallback callback);
  void setCanPinCallback(CanRemoveCallback callback);
  void setSettingsCallback(std::function<void()> callback);
  void setRetryCallback(std::function<void()> callback);
  void show(const CandidateViewModel& model, const RECT& caret);
  // Says something for a moment; the next show() or hide() ends it.
  void showNotice(const std::wstring& text, const RECT& caret);
  void update(const CandidateViewModel& model);
  // Calls the retry callback once after `ms`; hide() takes it back.
  void retryIn(UINT ms);
  void moveTo(const RECT& caret);
  void hide();
  bool visible() const { return visible_; }


  static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

 private:
  LRESULT handle(UINT msg, WPARAM wParam, LPARAM lParam);

  bool ensureWindow();
  void paint();
  void applyRoundedCorners();
  UINT dpiForCaret(const RECT& caret) const;
  RECT workArea(const RECT& caret) const;
  bool readDarkTheme() const;
  void relayout();
  void reposition();
  void selectAt(std::size_t index);
  void showWordMenu(POINT screen, bool pin, bool remove);

  HWND hwnd_ = nullptr;
  CandidateViewModel model_{};
  CandidateLayout layout_{};
  RECT caret_{};
  UINT dpi_ = 96;
  bool dark_ = false;
  bool visible_ = false;
  ChooseCallback choose_;
  IndexCallback select_;
  IndexCallback remove_;
  CanRemoveCallback canRemove_;
  IndexCallback pin_;
  CanRemoveCallback canPin_;
  std::function<void()> settings_;
  std::function<void()> retry_;
};

}  // namespace mk::win
