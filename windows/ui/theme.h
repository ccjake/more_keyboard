// Colours and rounded rectangles shared by the candidate bar and the settings
// window, so that both look the same. The Android app uses the same colours.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace mk::win {

struct Theme {
  bool dark = false;
  COLORREF accent = RGB(0x2F, 0x6F, 0xED);
  COLORREF onAccent = RGB(0xFF, 0xFF, 0xFF);
  COLORREF page = RGB(0xF3, 0xF4, 0xF6);  // behind the cards of the settings window
  COLORREF surface = RGB(0xFF, 0xFF, 0xFF);
  COLORREF text = RGB(0x1F, 0x1F, 0x1F);
  COLORREF secondary = RGB(0x80, 0x80, 0x80);
  COLORREF dim = RGB(0xB0, 0xB0, 0xB0);
  COLORREF border = RGB(0xD9, 0xD9, 0xD9);
  COLORREF control = RGB(0xF3, 0xF4, 0xF6);  // buttons
  COLORREF hover = RGB(0xE6, 0xE8, 0xEC);
};

inline Theme makeTheme(bool dark) {
  Theme t;
  if (!dark) return t;
  t.dark = true;
  t.page = RGB(0x1F, 0x1F, 0x1F);
  t.surface = RGB(0x2B, 0x2B, 0x2B);
  t.text = RGB(0xF2, 0xF2, 0xF2);
  t.secondary = RGB(0x9A, 0x9A, 0x9A);
  t.dim = RGB(0x70, 0x70, 0x70);
  t.border = RGB(0x45, 0x45, 0x45);
  t.control = RGB(0x3A, 0x3A, 0x3A);
  t.hover = RGB(0x48, 0x48, 0x48);
  return t;
}

inline bool systemDark() {
  DWORD light = 1, size = sizeof(light);
  return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS &&
         light == 0;
}

inline COLORREF mixColors(COLORREF a, COLORREF b, double share) {  // share of b
  auto mix = [&](int x, int y) { return static_cast<BYTE>(std::lround(x + (y - x) * share)); };
  return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

inline void fillRect(HDC dc, const RECT& r, COLORREF color) {
  const COLORREF old = SetDCBrushColor(dc, color);
  FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
  SetDCBrushColor(dc, old);
}

// GDI has no smooth curves: the pixels on the edge of the corners are mixed with what is below.
inline void fillRound(HDC dc, const RECT& r, int radius, COLORREF color) {
  const int width = r.right - r.left, height = r.bottom - r.top;
  if (width <= 0 || height <= 0) return;
  radius = (std::max)(0, (std::min)(radius, (std::min)(width, height) / 2));
  fillRect(dc, {r.left + radius, r.top, r.right - radius, r.bottom}, color);
  fillRect(dc, {r.left, r.top + radius, r.left + radius, r.bottom - radius}, color);
  fillRect(dc, {r.right - radius, r.top + radius, r.right, r.bottom - radius}, color);
  for (int y = 0; y < radius; ++y) {
    for (int x = 0; x < radius; ++x) {
      const double dx = radius - x - 0.5, dy = radius - y - 0.5;
      const double inside = radius - std::sqrt(dx * dx + dy * dy) + 0.5;
      if (inside <= 0) continue;
      for (const POINT& p : {POINT{r.left + x, r.top + y}, POINT{r.right - 1 - x, r.top + y},
                             POINT{r.left + x, r.bottom - 1 - y}, POINT{r.right - 1 - x, r.bottom - 1 - y}}) {
        SetPixelV(dc, p.x, p.y, inside >= 1 ? color : mixColors(GetPixel(dc, p.x, p.y), color, inside));
      }
    }
  }
}

inline void fillRoundFrame(HDC dc, RECT r, int radius, COLORREF color, COLORREF border, int line = 1) {
  fillRound(dc, r, radius, border);
  InflateRect(&r, -line, -line);
  fillRound(dc, r, radius - line, color);
}

}  // namespace mk::win
