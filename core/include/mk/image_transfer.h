// Clipboard images on a connection: cut into parts, so that a text copied
// meanwhile does not wait for a large image. No network, no platform calls.
#pragma once

#include "mk/sync.h"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace mk::sync {

inline constexpr std::size_t kMaxImage = 10 * 1024 * 1024;  // encoded bytes
inline constexpr std::size_t kImagePart = 64 * 1024;

// PNG or JPEG by its first bytes, and 1..kMaxImage bytes long.
bool usableImage(const Bytes& image);

// Parts: 0, size of the image (4 bytes, big endian), data - the first one;
// 1, data - every other. The connection keeps the order and proves the content.
class ImageSender {
 public:
  bool start(std::shared_ptr<const Bytes> image);  // replaces an unfinished one
  void cancel();
  bool active() const { return image_ != nullptr; }
  Bytes next();  // the next part, empty when there is none

 private:
  std::shared_ptr<const Bytes> image_;
  std::size_t at_ = 0;
};

class ImageReceiver {
 public:
  enum class Result { Bad, More, Done };
  // Done: `image` is complete. A first part replaces an unfinished image. Parts
  // that follow a reset are left over from a cancelled image and are skipped.
  Result take(const Bytes& part, Bytes& image);
  void reset();

 private:
  Bytes image_;
  std::size_t size_ = 0;  // 0: none in progress
};

}  // namespace mk::sync
