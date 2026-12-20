#include "candidate_view.h"

#include <algorithm>
#include <string>

namespace mk::win {
namespace {

constexpr COLORREF kAccent = RGB(0x2F, 0x6F, 0xED);
constexpr COLORREF kLightBg = RGB(0xFF, 0xFF, 0xFF);
constexpr COLORREF kLightText = RGB(0x1F, 0x1F, 0x1F);
constexpr COLORREF kLightBorder = RGB(0xD9, 0xD9, 0xD9);
constexpr COLORREF kDarkBg = RGB(0x2B, 0x2B, 0x2B);
constexpr COLORREF kDarkText = RGB(0xF2, 0xF2, 0xF2);
constexpr COLORREF kDarkBorder = RGB(0x45, 0x45, 0x45);
constexpr COLORREF kGrey = RGB(0x80, 0x80, 0x80);
constexpr COLORREF kDim = RGB(0xB0, 0xB0, 0xB0);
constexpr COLORREF kDimDark = RGB(0x70, 0x70, 0x70);

int scale(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi == 0 ? 96 : dpi), 96); }

HFONT makeFont(int pt, UINT dpi) {
  const int height = -MulDiv(pt, static_cast<int>(dpi == 0 ? 96 : dpi), 72);
  return CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

SIZE measure(HDC dc, const std::wstring& text) {
  SIZE size{};
  if (!text.empty()) {
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
  }
  return size;
}

std::wstring numberLabel(std::size_t index) {
  wchar_t label[2] = {static_cast<wchar_t>(L'1' + index), 0};
  return label;
}

std::wstring ellipsize(HDC dc, const std::wstring& text, int maxWidth) {
  if (maxWidth <= 0) return L"…";
  if (measure(dc, text).cx <= maxWidth) return text;
  const std::wstring ellipsis = L"…";
  const int ellipsisWidth = measure(dc, ellipsis).cx;
  if (ellipsisWidth >= maxWidth) return ellipsis;
  std::wstring cut = text;
  while (!cut.empty()) {
    cut.pop_back();
    if (measure(dc, cut + ellipsis).cx <= maxWidth) return cut + ellipsis;
  }
  return ellipsis;
}

bool showArrows(const CandidateViewModel& model) { return model.hasPrevious || model.hasNext; }

int arrowAreaWidth(UINT dpi) { return scale(12, dpi) * 2 + scale(4, dpi); }

struct Fonts {
  HFONT text = nullptr;
  HFONT number = nullptr;
  HGDIOBJ old = nullptr;
  HDC dc = nullptr;

  Fonts(HDC device, UINT dpi) : dc(device) {
    text = makeFont(12, dpi);
    number = makeFont(9, dpi);
    old = SelectObject(dc, text);
  }
  ~Fonts() {
    if (dc && old) SelectObject(dc, old);
    if (text) DeleteObject(text);
    if (number) DeleteObject(number);
  }
  Fonts(const Fonts&) = delete;
  Fonts& operator=(const Fonts&) = delete;
};

int itemContentWidth(HDC dc, Fonts& fonts, std::size_t index, const std::wstring& text, UINT dpi) {
  SelectObject(dc, fonts.number);
  const int numberWidth = measure(dc, numberLabel(index)).cx;
  SelectObject(dc, fonts.text);
  const int textWidth = measure(dc, text).cx;
  return scale(4, dpi) + numberWidth + scale(4, dpi) + textWidth + scale(4, dpi);
}

}  // namespace

CandidateLayout layoutCandidates(HDC dc, const CandidateViewModel& model, UINT dpi, int maxWidth) {
  CandidateLayout layout;
  if (dc == nullptr || model.items.empty()) return layout;
  if (dpi == 0) dpi = 96;
  if (maxWidth < 1) maxWidth = 1;

  Fonts fonts(dc, dpi);
  const int padding = scale(6, dpi);
  const int gap = scale(8, dpi);
  const int count = static_cast<int>(model.items.size());

  SelectObject(dc, fonts.text);
  const int textHeight = measure(dc, L"国Ag").cy;
  SelectObject(dc, fonts.number);
  const int numberHeight = measure(dc, L"1").cy;
  const int contentHeight = (std::max)(textHeight, numberHeight);
  layout.size.cy = padding * 2 + contentHeight;

  std::vector<int> widths(static_cast<std::size_t>(count));
  int itemsWidth = 0;
  for (int i = 0; i < count; ++i) {
    widths[static_cast<std::size_t>(i)] =
        itemContentWidth(dc, fonts, static_cast<std::size_t>(i), model.items[static_cast<std::size_t>(i)], dpi);
    itemsWidth += widths[static_cast<std::size_t>(i)];
  }

  const int arrows = showArrows(model) ? arrowAreaWidth(dpi) : 0;
  const int gaps = count > 1 ? gap * (count - 1) : 0;
  int total = padding + itemsWidth + gaps + (arrows ? gap + arrows : 0) + padding;

  if (total > maxWidth) {
    const int reserved = padding * 2 + gaps + (arrows ? gap + arrows : 0);
    int budget = maxWidth - reserved;
    if (budget < count) budget = count;
    std::vector<std::wstring> shown = model.items;
    for (;;) {
      itemsWidth = 0;
      int widest = 0;
      for (int i = 0; i < count; ++i) {
        widths[static_cast<std::size_t>(i)] =
            itemContentWidth(dc, fonts, static_cast<std::size_t>(i), shown[static_cast<std::size_t>(i)], dpi);
        itemsWidth += widths[static_cast<std::size_t>(i)];
        if (widths[static_cast<std::size_t>(i)] > widths[static_cast<std::size_t>(widest)]) widest = i;
      }
      if (itemsWidth <= budget) break;
      SelectObject(dc, fonts.text);
      const std::wstring& current = shown[static_cast<std::size_t>(widest)];
      std::wstring base = current;
      if (!base.empty() && base.back() == L'…') base.pop_back();
      if (base.empty()) break;
      const int numberAndPad =
          itemContentWidth(dc, fonts, static_cast<std::size_t>(widest), L"", dpi);
      const int textBudget = (std::max)(scale(8, dpi), budget / count - numberAndPad);
      shown[static_cast<std::size_t>(widest)] = ellipsize(dc, base, (std::max)(1, textBudget));
      if (shown[static_cast<std::size_t>(widest)] == current) {
        if (base.size() <= 1) {
          shown[static_cast<std::size_t>(widest)] = L"…";
          if (shown[static_cast<std::size_t>(widest)] == current) break;
        } else {
          base.pop_back();
          shown[static_cast<std::size_t>(widest)] = ellipsize(dc, base, (std::max)(1, textBudget));
          if (shown[static_cast<std::size_t>(widest)] == current) break;
        }
      }
    }
    total = padding + itemsWidth + gaps + (arrows ? gap + arrows : 0) + padding;
    if (total > maxWidth) total = maxWidth;
  }

  layout.size.cx = total;
  layout.items.resize(static_cast<std::size_t>(count));
  int x = padding;
  for (int i = 0; i < count; ++i) {
    RECT& r = layout.items[static_cast<std::size_t>(i)];
    r.left = x;
    r.top = padding / 2;
    r.right = x + widths[static_cast<std::size_t>(i)];
    r.bottom = layout.size.cy - padding / 2;
    if (r.right > layout.size.cx - padding) r.right = layout.size.cx - padding;
    if (r.right < r.left) r.right = r.left;
    x = r.right + gap;
  }
  return layout;
}

void drawCandidates(HDC dc, const CandidateViewModel& model, const CandidateLayout& layout, UINT dpi, bool dark) {
  if (dc == nullptr || layout.size.cx <= 0 || layout.size.cy <= 0) return;
  if (dpi == 0) dpi = 96;

  const COLORREF bg = dark ? kDarkBg : kLightBg;
  const COLORREF fg = dark ? kDarkText : kLightText;
  const COLORREF border = dark ? kDarkBorder : kLightBorder;
  const COLORREF dim = dark ? kDimDark : kDim;

  HBRUSH bgBrush = CreateSolidBrush(bg);
  HPEN borderPen = CreatePen(PS_SOLID, 1, border);
  HGDIOBJ oldBrush = SelectObject(dc, bgBrush);
  HGDIOBJ oldPen = SelectObject(dc, borderPen);
  Rectangle(dc, 0, 0, layout.size.cx, layout.size.cy);
  SelectObject(dc, oldPen);
  SelectObject(dc, oldBrush);
  DeleteObject(borderPen);
  DeleteObject(bgBrush);

  Fonts fonts(dc, dpi);
  SetBkMode(dc, TRANSPARENT);

  const std::size_t count = (std::min)(model.items.size(), layout.items.size());
  for (std::size_t i = 0; i < count; ++i) {
    const RECT& r = layout.items[i];
    const bool selected = i == model.selected;
    if (selected) {
      HBRUSH accent = CreateSolidBrush(kAccent);
      HGDIOBJ prev = SelectObject(dc, accent);
      HPEN none = CreatePen(PS_NULL, 0, kAccent);
      HGDIOBJ prevPen = SelectObject(dc, none);
      Rectangle(dc, r.left, r.top, r.right, r.bottom);
      SelectObject(dc, prevPen);
      SelectObject(dc, prev);
      DeleteObject(none);
      DeleteObject(accent);
    }

    const int inner = scale(4, dpi);
    SelectObject(dc, fonts.number);
    SetTextColor(dc, selected ? RGB(0xFF, 0xFF, 0xFF) : kGrey);
    const std::wstring label = numberLabel(i);
    const SIZE numberSize = measure(dc, label);
    const int numberY = r.top + ((r.bottom - r.top) - numberSize.cy) / 2;
    TextOutW(dc, r.left + inner, numberY, label.c_str(), static_cast<int>(label.size()));

    SelectObject(dc, fonts.text);
    SetTextColor(dc, selected ? RGB(0xFF, 0xFF, 0xFF) : fg);
    const int textLeft = r.left + inner + numberSize.cx + inner;
    const int textBudget = r.right - inner - textLeft;
    const std::wstring shown = ellipsize(dc, model.items[i], textBudget);
    const SIZE textSize = measure(dc, shown);
    const int textY = r.top + ((r.bottom - r.top) - textSize.cy) / 2;
    if (!shown.empty() && textBudget > 0) {
      TextOutW(dc, textLeft, textY, shown.c_str(), static_cast<int>(shown.size()));
    }
  }

  if (showArrows(model) && count > 0) {
    const int arrowW = scale(12, dpi);
    const int midY = layout.size.cy / 2;
    const int right = layout.size.cx - scale(6, dpi);
    const int nextLeft = right - arrowW;
    const int prevLeft = nextLeft - scale(4, dpi) - arrowW;
    const int ah = scale(4, dpi);

    auto drawArrow = [&](int left, bool leftFacing, bool enabled) {
      POINT pts[3];
      if (leftFacing) {
        pts[0] = {left + arrowW - scale(3, dpi), midY - ah};
        pts[1] = {left + scale(3, dpi), midY};
        pts[2] = {left + arrowW - scale(3, dpi), midY + ah};
      } else {
        pts[0] = {left + scale(3, dpi), midY - ah};
        pts[1] = {left + arrowW - scale(3, dpi), midY};
        pts[2] = {left + scale(3, dpi), midY + ah};
      }
      HBRUSH brush = CreateSolidBrush(enabled ? fg : dim);
      HPEN pen = CreatePen(PS_SOLID, 1, enabled ? fg : dim);
      HGDIOBJ pb = SelectObject(dc, brush);
      HGDIOBJ pp = SelectObject(dc, pen);
      Polygon(dc, pts, 3);
      SelectObject(dc, pp);
      SelectObject(dc, pb);
      DeleteObject(pen);
      DeleteObject(brush);
    };

    drawArrow(prevLeft, true, model.hasPrevious);
    drawArrow(nextLeft, false, model.hasNext);
  }
}

int hitTest(const CandidateLayout& layout, POINT point) {
  for (std::size_t i = 0; i < layout.items.size(); ++i) {
    const RECT& r = layout.items[i];
    if (point.x >= r.left && point.x < r.right && point.y >= r.top && point.y < r.bottom) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

POINT placeBar(const RECT& caret, SIZE bar, const RECT& work, UINT dpi) {
  if (dpi == 0) dpi = 96;
  const int gap = scale(2, dpi);
  POINT p{};
  p.x = caret.left;
  p.y = caret.bottom + gap;
  if (p.y + bar.cy > work.bottom) p.y = caret.top - gap - bar.cy;

  if (p.x + bar.cx > work.right) p.x = work.right - bar.cx;
  if (p.x < work.left) p.x = work.left;
  if (p.y + bar.cy > work.bottom) p.y = work.bottom - bar.cy;
  if (p.y < work.top) p.y = work.top;
  return p;
}

}  // namespace mk::win
