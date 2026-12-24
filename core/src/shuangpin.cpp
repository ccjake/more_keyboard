#include "shuangpin.h"

namespace mk {
namespace detail {
namespace {

struct Final {
  std::string_view text;
  char key;
};

constexpr Final kFinals[] = {
    {"a", 'a'},    {"o", 'o'},   {"e", 'e'},   {"i", 'i'},    {"u", 'u'},    {"v", 'v'},   {"iu", 'q'},
    {"ei", 'w'},   {"uan", 'r'}, {"ue", 't'},  {"ve", 't'},   {"un", 'y'},   {"uo", 'o'},  {"ie", 'p'},
    {"ong", 's'},  {"iong", 's'}, {"ai", 'd'}, {"en", 'f'},   {"eng", 'g'},  {"ang", 'h'}, {"an", 'j'},
    {"uai", 'k'},  {"ing", 'k'}, {"iang", 'l'}, {"uang", 'l'}, {"ou", 'z'},  {"ua", 'x'},  {"ia", 'x'},
    {"ao", 'c'},   {"ui", 'v'},  {"in", 'b'},  {"iao", 'n'},  {"ian", 'm'},
};

char finalKey(std::string_view text) {
  for (const Final& f : kFinals) {
    if (f.text == text) return f.key;
  }
  return 0;
}

}  // namespace

std::array<char, 2> xiaoheKeys(std::string_view syllable) {
  constexpr std::array<char, 2> none{0, 0};
  if (syllable.empty()) return none;
  const char lead = syllable[0];
  if (lead == 'a' || lead == 'o' || lead == 'e') {
    // No initial: "aa", "an", "ah" (ang). Two letters stay as they are, also "er".
    if (syllable.size() == 2) return {lead, syllable[1]};
    const char key = finalKey(syllable);
    return key != 0 ? std::array<char, 2>{lead, key} : none;
  }
  char first = lead;
  std::string_view rest = syllable.substr(1);
  if (!rest.empty() && rest[0] == 'h' && (lead == 'z' || lead == 'c' || lead == 's')) {
    first = lead == 'z' ? 'v' : (lead == 'c' ? 'i' : 'u');
    rest.remove_prefix(1);
  }
  const char key = finalKey(rest);  // none for "n", "ng", "hm"
  return key != 0 ? std::array<char, 2>{first, key} : none;
}

}  // namespace detail
}  // namespace mk
