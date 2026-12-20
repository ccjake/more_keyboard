// mk::sync::Crypto with the Windows library (CNG).
#pragma once

#include "mk/sync.h"

#include <memory>

namespace mk::win {

// Null if the library cannot be used.
std::unique_ptr<mk::sync::Crypto> makeCrypto();

}  // namespace mk::win
