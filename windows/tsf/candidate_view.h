// Layout and drawing of the candidate bar, separate from its window so that it
// can be drawn into a bitmap in tests.
#pragma once

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

namespace mk::win {

struct CandidateViewModel {
  std::vector<std::wstring> items;
  std::size_t selected = 0;
  bool hasPrevious = false;  // earlier pages exist
  bool hasNext = false;
  bool settings = false;  // show the settings button
  bool notice = false;    // one item that says something: no number, nothing selected
  bool tab = false;       // Tab takes the first item, the others have no key
};

struct CandidateLayout {
  SIZE size{};
  std::vector<RECT> items;  // one per item, for drawing and clicks
  RECT settings{};          // empty when the button is not shown
};

// All sizes follow `dpi` (96 = 100 %). Long items are shortened with "…", so
// that the bar is never wider than `maxWidth` pixels.
CandidateLayout layoutCandidates(HDC dc, const CandidateViewModel& model, UINT dpi, int maxWidth);

void drawCandidates(HDC dc, const CandidateViewModel& model, const CandidateLayout& layout,
                    UINT dpi, bool dark);

// Index of the item at `point`, or -1.
int hitTest(const CandidateLayout& layout, POINT point);

// True when `point` is on the settings button.
bool hitSettings(const CandidateLayout& layout, POINT point);

// Top left corner of the bar: below the caret, above it if there is no room,
// always inside `work`.
POINT placeBar(const RECT& caret, SIZE bar, const RECT& work, UINT dpi);

}  // namespace mk::win
