// Double pinyin: every syllable is two keys.
#pragma once

#include <array>
#include <string_view>

namespace mk {
namespace detail {

// The two keys of a full syllable in the Xiaohe (flypy) scheme, or two zeros if it has none.
// `syllable` is in ASCII lower case with v for ü ("lve"). The table follows rime's
// double_pinyin_flypy.schema.yaml (github.com/rime/rime-double-pinyin).
std::array<char, 2> xiaoheKeys(std::string_view syllable);

}  // namespace detail
}  // namespace mk
