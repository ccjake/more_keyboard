#include "mk/image_transfer.h"

#include "sync_util.h"

#include <algorithm>
#include <utility>

namespace mk::sync {
namespace {

constexpr std::uint8_t kFirst = 0;
constexpr std::uint8_t kMore = 1;
constexpr std::size_t kFirstHeader = 5;

bool startsWith(const Bytes& data, const std::uint8_t* head, std::size_t size) {
  return data.size() >= size && std::equal(head, head + size, data.begin());
}

}  // namespace

bool usableImage(const Bytes& image) {
  static constexpr std::uint8_t kPng[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  static constexpr std::uint8_t kJpeg[] = {0xFF, 0xD8, 0xFF};
  if (image.size() > kMaxImage) return false;
  return startsWith(image, kPng, sizeof(kPng)) || startsWith(image, kJpeg, sizeof(kJpeg));
}

bool ImageSender::start(std::shared_ptr<const Bytes> image) {
  cancel();
  if (!image || !usableImage(*image)) return false;
  image_ = std::move(image);
  return true;
}

void ImageSender::cancel() {
  image_.reset();
  at_ = 0;
}

Bytes ImageSender::next() {
  Bytes part;
  if (!image_) return part;
  const std::size_t size = image_->size();
  const std::size_t n = std::min(kImagePart, size - at_);
  part.reserve(kFirstHeader + n);
  if (at_ == 0) {
    part.push_back(kFirst);
    for (int shift = 24; shift >= 0; shift -= 8) part.push_back(static_cast<std::uint8_t>(size >> shift));
  } else {
    part.push_back(kMore);
  }
  const auto from = image_->begin() + static_cast<std::ptrdiff_t>(at_);
  part.insert(part.end(), from, from + static_cast<std::ptrdiff_t>(n));
  at_ += n;
  if (at_ == size) cancel();
  return part;
}

ImageReceiver::Result ImageReceiver::take(const Bytes& part, Bytes& image) {
  if (part.size() < 2) return Result::Bad;
  std::size_t from = 1;
  if (part[0] == kFirst) {
    reset();
    if (part.size() <= kFirstHeader) return Result::Bad;
    std::size_t size = 0;
    for (std::size_t i = 1; i < kFirstHeader; ++i) size = (size << 8) | part[i];
    if (size == 0 || size > kMaxImage) return Result::Bad;
    size_ = size;
    image_.reserve(size);
    from = kFirstHeader;
  } else if (part[0] != kMore) {
    return Result::Bad;
  } else if (size_ == 0) {
    return Result::More;
  }
  if (part.size() - from > size_ - image_.size()) {
    reset();
    return Result::Bad;
  }
  image_.insert(image_.end(), part.begin() + static_cast<std::ptrdiff_t>(from), part.end());
  if (image_.size() < size_) return Result::More;
  image = std::move(image_);
  image_ = Bytes();
  size_ = 0;
  if (usableImage(image)) return Result::Done;
  wipeBytes(image);
  return Result::Bad;
}

void ImageReceiver::reset() {
  wipeBytes(image_);
  image_ = Bytes();
  size_ = 0;
}

}  // namespace mk::sync
