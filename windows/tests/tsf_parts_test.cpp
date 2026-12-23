// Tests the parts of the input method that work without registering it.
// With a folder as argument it also writes the candidate bar as bitmaps.
#include "candidate_view.h"
#include "key_map.h"

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace mk;
using namespace mk::win;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << "\n";
}

struct Keys {
  BYTE state[256] = {};
  HKL layout;
  std::optional<MappedKey> map(WPARAM vk, bool extended = false) const {
    UINT scan = MapVirtualKeyExW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC, layout);
    LPARAM l = 1 | (static_cast<LPARAM>(scan) << 16) | (extended ? (1 << 24) : 0);
    return mapKey(vk, l, state, layout);
  }
  char32_t ch(WPARAM vk) const {
    auto m = map(vk);
    return m && m->key == Key::Char ? m->ch : 0xFFFFFFFF;
  }
};

void keys(HKL german) {
  Keys k;
  k.layout = german;
  check(k.ch('A') == U'a' && k.ch('Z') == U'z' && k.ch('Y') == U'y', "letters");
  check(k.ch(VK_OEM_1) == U'ü' && k.ch(VK_OEM_3) == U'ö' && k.ch(VK_OEM_7) == U'ä', "umlauts");
  check(k.ch(VK_OEM_4) == U'ß' && k.ch('1') == U'1', "sharp s and digit");
  check(k.ch(VK_OEM_COMMA) == U',' && k.ch(VK_OEM_PERIOD) == U'.', "punctuation");
  k.state[VK_SHIFT] = k.state[VK_LSHIFT] = 0x80;
  check(k.ch('A') == U'A' && k.ch(VK_OEM_1) == U'Ü' && k.ch('7') == U'/', "shift");
  k = Keys{};
  k.layout = german;
  k.state[VK_CAPITAL] = 1;
  check(k.ch('A') == U'A', "caps lock");

  k = Keys{};
  k.layout = german;
  // A dead key must not leave an accent behind for the next letter.
  auto dead = k.map(VK_OEM_6);
  check(dead && dead->key == Key::Char && dead->ch == 0, "dead key");
  check(k.ch('E') == U'e', "letter after a dead key");
  BYTE none[256] = {};
  wchar_t buffer[8] = {};
  int n = ToUnicodeEx('E', MapVirtualKeyExW('E', MAPVK_VK_TO_VSC, german), none, buffer, 8, 0, german);
  check(n == 1 && buffer[0] == L'e', "keyboard state is unchanged");

  struct Named { WPARAM vk; Key key; bool extended; };
  for (const Named& x : {Named{VK_SPACE, Key::Space, false}, Named{VK_RETURN, Key::Enter, false},
                         Named{VK_BACK, Key::Backspace, false}, Named{VK_ESCAPE, Key::Escape, false},
                         Named{VK_LEFT, Key::Left, true}, Named{VK_RIGHT, Key::Right, true},
                         Named{VK_UP, Key::Up, true}, Named{VK_DOWN, Key::Down, true},
                         Named{VK_PRIOR, Key::PageUp, true}, Named{VK_NEXT, Key::PageDown, true},
                         Named{VK_TAB, Key::Tab, false}}) {
    auto m = k.map(x.vk, x.extended);
    check(m && m->key == x.key, "named key " + std::to_string(x.vk));
  }
  for (WPARAM vk : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_CAPITAL, VK_LWIN, VK_F1, VK_F12, VK_DELETE, VK_HOME,
                    VK_END, VK_INSERT, VK_VOLUME_UP}) {
    check(!k.map(vk), "no meaning for key " + std::to_string(vk));
  }
  check(k.ch(VK_NUMPAD5) == U'5' || !k.map(VK_NUMPAD5), "number pad");

  check(!isShortcut(k.state), "no shortcut");
  for (int vk : {VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
    Keys s;
    s.layout = german;
    s.state[vk] = 0x80;
    if (vk == VK_CONTROL) s.state[VK_LCONTROL] = 0x80;
    if (vk == VK_MENU) s.state[VK_LMENU] = 0x80;
    check(isShortcut(s.state) && !s.map('C') && !s.map(VK_SPACE), "shortcut with " + std::to_string(vk));
  }
  Keys g;
  g.layout = german;
  g.state[VK_CONTROL] = g.state[VK_LCONTROL] = g.state[VK_MENU] = g.state[VK_RMENU] = 0x80;
  check(!isShortcut(g.state) && g.ch('Q') == U'@' && g.ch('E') == U'€', "AltGr");
}

void saveBitmap(const std::string& path, HDC dc, HBITMAP bitmap, SIZE size) {
  BITMAPINFOHEADER h{};
  h.biSize = sizeof(h);
  h.biWidth = size.cx;
  h.biHeight = size.cy;
  h.biPlanes = 1;
  h.biBitCount = 32;
  std::vector<char> pixels(static_cast<std::size_t>(size.cx) * size.cy * 4);
  GetDIBits(dc, bitmap, 0, size.cy, pixels.data(), reinterpret_cast<BITMAPINFO*>(&h), DIB_RGB_COLORS);
  BITMAPFILEHEADER f{};
  f.bfType = 0x4D42;
  f.bfOffBits = sizeof(f) + sizeof(h);
  f.bfSize = static_cast<DWORD>(f.bfOffBits + pixels.size());
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<char*>(&f), sizeof(f));
  out.write(reinterpret_cast<char*>(&h), sizeof(h));
  out.write(pixels.data(), static_cast<std::streamsize>(pixels.size()));
}

void view(const std::string& folder) {
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  CandidateViewModel m{{L"我们", L"Straße", L"明天", L"Entschuldigung", L"w"}, 1, false, true};
  SIZE normal{};
  for (UINT dpi : {96u, 144u, 192u}) {
    CandidateLayout l = layoutCandidates(dc, m, dpi, 4000);
    check(l.items.size() == 5 && l.size.cx > 0 && l.size.cy > 0, "layout");
    LONG right = 0;
    for (std::size_t i = 0; i < l.items.size(); ++i) {
      const RECT& r = l.items[i];
      check(r.left >= right && r.right > r.left && r.right <= l.size.cx && r.top >= 0 && r.bottom <= l.size.cy,
            "items are in order and inside");
      right = r.right;
      check(hitTest(l, {(r.left + r.right) / 2, (r.top + r.bottom) / 2}) == static_cast<int>(i), "hit");
    }
    check(hitTest(l, {-1, -1}) == -1 && hitTest(l, {l.size.cx + 5, 1}) == -1, "no hit outside");
    if (dpi == 96) normal = l.size;
    if (dpi == 192) {
      check(l.size.cx > normal.cx * 3 / 2 && l.size.cx < normal.cx * 5 / 2, "width follows dpi");
      check(l.size.cy > normal.cy * 3 / 2 && l.size.cy < normal.cy * 5 / 2, "height follows dpi");
    }
    for (bool dark : {false, true}) {
      HBITMAP b = CreateCompatibleBitmap(screen, l.size.cx, l.size.cy);
      HGDIOBJ old = SelectObject(dc, b);
      drawCandidates(dc, m, l, dpi, dark);
      COLORREF corner = GetPixel(dc, l.size.cx / 2, 2);
      check(dark ? GetRValue(corner) < 0x60 : GetRValue(corner) > 0xC0, "background");
      GdiFlush();
      SelectObject(dc, old);
      if (!folder.empty()) {
        saveBitmap(folder + "/bar_" + std::to_string(dpi) + (dark ? "_dark" : "_light") + ".bmp", dc, b, l.size);
      }
      DeleteObject(b);
    }
  }
  CandidateViewModel wide{{std::wstring(400, L'长'), std::wstring(400, L'w'), L"a", L"b", L"c"}, 0, true, true};
  check(layoutCandidates(dc, wide, 96, 600).size.cx <= 600, "never wider than allowed");
  CandidateLayout empty = layoutCandidates(dc, {}, 96, 600);
  check(empty.items.empty() && hitTest(empty, {0, 0}) == -1, "empty model");

  HBITMAP b = CreateCompatibleBitmap(screen, 700, 100);
  HGDIOBJ old = SelectObject(dc, b);
  CandidateLayout l = layoutCandidates(dc, m, 96, 700);
  drawCandidates(dc, m, l, 96, false);
  DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
  for (int i = 0; i < 300; ++i) {
    l = layoutCandidates(dc, m, 96, 700);
    drawCandidates(dc, m, l, 96, i % 2 == 0);
  }
  check(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= before + 5, "no GDI leaks");
  SelectObject(dc, old);
  DeleteObject(b);
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
}

int differentPixels(HDC dc, const RECT& r, COLORREF bg) {
  int n = 0;
  for (LONG y = r.top; y < r.bottom; ++y) {
    for (LONG x = r.left; x < r.right; ++x) {
      if (GetPixel(dc, x, y) != bg) ++n;
    }
  }
  return n;
}

void settingsButton(const std::string& folder) {
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  CandidateViewModel m{{L"我们", L"明天", L"Straße"}, 0, false, false};
  const CandidateLayout plain = layoutCandidates(dc, m, 96, 4000);
  check(IsRectEmpty(&plain.settings) && !hitSettings(plain, {plain.size.cx - 3, plain.size.cy / 2}),
        "no settings button unless asked");
  m.settings = true;
  for (UINT dpi : {96u, 144u}) {
    const CandidateLayout l = layoutCandidates(dc, m, dpi, 4000);
    const RECT& g = l.settings;
    check(!IsRectEmpty(&g) && g.left >= l.items.back().right && g.right <= l.size.cx && g.top >= 0 &&
              g.bottom <= l.size.cy,
          "settings button at the right end, inside the bar");
    check(g.right - g.left >= MulDiv(16, static_cast<int>(dpi), 96) &&
              g.bottom - g.top >= MulDiv(16, static_cast<int>(dpi), 96),
          "settings button is big enough to click");
    check(l.size.cx - g.right <= MulDiv(10, static_cast<int>(dpi), 96), "nothing after the settings button");
    const POINT c{(g.left + g.right) / 2, (g.top + g.bottom) / 2};
    check(hitSettings(l, c) && hitTest(l, c) == -1, "settings button is not a candidate");
    const RECT& first = l.items[0];
    check(!hitSettings(l, {(first.left + first.right) / 2, (first.top + first.bottom) / 2}),
          "a candidate is not the settings button");
    if (dpi == 96) {
      check(l.size.cx > plain.size.cx && l.size.cy == plain.size.cy, "settings button adds width only");
    }
    for (bool dark : {false, true}) {
      HBITMAP b = CreateCompatibleBitmap(screen, l.size.cx, l.size.cy);
      HGDIOBJ old = SelectObject(dc, b);
      drawCandidates(dc, m, l, dpi, dark);
      RECT inner = g;
      InflateRect(&inner, -2, -2);
      check(differentPixels(dc, inner, GetPixel(dc, g.left + 1, g.top + 1)) > 4, "settings button is drawn");
      GdiFlush();
      SelectObject(dc, old);
      if (!folder.empty()) {
        saveBitmap(folder + "/bar_settings_" + std::to_string(dpi) + (dark ? "_dark" : "_light") + ".bmp", dc, b,
                   l.size);
      }
      DeleteObject(b);
    }
  }
  CandidateViewModel notice{{L"直接输入"}, 0, false, false, false, true};
  const CandidateLayout ln = layoutCandidates(dc, notice, 144, 4000);
  CandidateViewModel word = notice;
  word.notice = false;
  check(ln.size.cx > 0 && ln.size.cx < layoutCandidates(dc, word, 144, 4000).size.cx, "a notice has no number");
  for (const bool dark : {false, true}) {
    CandidateViewModel tab{{L"上海市", L"Hauptstr. 5"}, 2, false, false, true};
    tab.tab = true;
    const CandidateLayout lt = layoutCandidates(dc, tab, 144, 4000);
    check(lt.items.size() == 2 && lt.items[0].right <= lt.items[1].left && lt.items[1].right <= lt.settings.left, "items with the Tab key");
    HBITMAP b = CreateCompatibleBitmap(screen, lt.size.cx, lt.size.cy);
    HGDIOBJ old = SelectObject(dc, b);
    drawCandidates(dc, tab, lt, 144, dark);
    GdiFlush();
    SelectObject(dc, old);
    if (!folder.empty()) saveBitmap(folder + (dark ? "/bar_tab_dark.bmp" : "/bar_tab_light.bmp"), dc, b, lt.size);
    DeleteObject(b);
  }
  if (!folder.empty()) {
    HBITMAP b = CreateCompatibleBitmap(screen, ln.size.cx, ln.size.cy);
    HGDIOBJ old = SelectObject(dc, b);
    drawCandidates(dc, notice, ln, 144, false);
    GdiFlush();
    SelectObject(dc, old);
    saveBitmap(folder + "/bar_notice.bmp", dc, b, ln.size);
    DeleteObject(b);
  }
  CandidateViewModel arrows = m;
  arrows.hasNext = true;
  const CandidateLayout la = layoutCandidates(dc, arrows, 96, 4000);
  arrows.settings = false;
  const CandidateLayout lb = layoutCandidates(dc, arrows, 96, 4000);
  check(la.size.cx > lb.size.cx && la.settings.left >= lb.size.cx - 7,
        "settings button after the page arrows");
  CandidateViewModel wide{{std::wstring(400, L'长'), std::wstring(400, L'w'), L"a"}, 0, true, true, true};
  const CandidateLayout lw = layoutCandidates(dc, wide, 96, 600);
  check(lw.size.cx <= 600 && !IsRectEmpty(&lw.settings) && lw.settings.right <= lw.size.cx,
        "settings button stays when the bar is full");
  const CandidateLayout none = layoutCandidates(dc, CandidateViewModel{{}, 0, false, false, true}, 96, 600);
  check(none.items.empty() && !hitSettings(none, {0, 0}), "no button without candidates");
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
}

void placement() {
  RECT work{0, 0, 1920, 1040};
  SIZE bar{400, 40};
  POINT p = placeBar({100, 100, 102, 120}, bar, work, 96);
  check(p.x == 100 && p.y >= 120 && p.y <= 130, "below the caret");
  p = placeBar({100, 1010, 102, 1030}, bar, work, 96);
  check(p.y + bar.cy <= 1010 && p.y + bar.cy >= 1000, "above at the bottom");
  for (const RECT& caret : {RECT{1900, 500, 1902, 520}, RECT{-50, -50, -48, -30}, RECT{5000, 5000, 5002, 5020}}) {
    p = placeBar(caret, bar, work, 96);
    check(p.x >= 0 && p.y >= 0 && p.x + bar.cx <= 1920 && p.y + bar.cy <= 1040, "stays on the screen");
  }
  RECT left{-1920, 0, 0, 1040};
  p = placeBar({-1000, 200, -998, 220}, bar, left, 96);
  check(p.x == -1000, "second monitor on the left");
}

}  // namespace

int main(int argc, char** argv) {
  // Uses a loaded layout only; loading one would change the user's settings.
  HKL list[32];
  int n = GetKeyboardLayoutList(32, list);
  HKL german = nullptr;
  for (int i = 0; i < n; ++i) {
    if (HIWORD(reinterpret_cast<ULONG_PTR>(list[i])) == 0x0407) german = list[i];
  }
  if (german) keys(german);
  else std::cout << "SKIPPED key tests: no German keyboard layout is loaded\n";
  view(argc > 1 ? argv[1] : "");
  settingsButton(argc > 1 ? argv[1] : "");
  placement();
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
