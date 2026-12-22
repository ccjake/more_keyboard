// Images between the Windows clipboard (packed DIB) and PNG/JPEG. Slow for large
// images: not for a window's thread. The calling thread must have initialised COM.
#pragma once

#include "mk/sync.h"

#include <cstddef>
#include <cstdint>

namespace mk::win {

inline constexpr std::uint64_t kMaxPixels = 64ull * 1000 * 1000;

// PNG, or JPEG when the PNG would be longer than `limit`.
bool encodeDib(const std::uint8_t* dib, std::size_t size, std::size_t limit, mk::sync::Bytes& out);
// 32 bit BI_RGB for CF_DIB, turned as the EXIF data says, transparent parts on white.
bool decodeToDib(const mk::sync::Bytes& image, mk::sync::Bytes& dib);

}  // namespace mk::win
