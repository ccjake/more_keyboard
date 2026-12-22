#include "image_codec.h"

#include <windows.h>
#include <objbase.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstring>

namespace mk::win {
namespace {

using Microsoft::WRL::ComPtr;

ComPtr<IWICImagingFactory> makeFactory() {
  ComPtr<IWICImagingFactory> factory;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  return factory;
}

bool sizeOk(IWICBitmapSource* source, UINT& w, UINT& h) {
  return SUCCEEDED(source->GetSize(&w, &h)) && w > 0 && h > 0 &&
         static_cast<std::uint64_t>(w) * h <= kMaxPixels;
}

ComPtr<IWICBitmapSource> decode(IWICImagingFactory* factory, const std::uint8_t* data, std::size_t size,
                                ComPtr<IWICBitmapFrameDecode>& frame) {
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  UINT w = 0;
  UINT h = 0;
  if (size > MAXDWORD || FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size))) ||
      FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || !sizeOk(frame.Get(), w, h)) {
    return nullptr;
  }
  return frame;
}

bool encode(IWICImagingFactory* factory, IWICBitmapSource* source, REFGUID container, std::size_t limit,
            mk::sync::Bytes& out) {
  ComPtr<IStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> options;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
      FAILED(factory->CreateEncoder(container, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(encoder->CreateNewFrame(&frame, &options))) {
    return false;
  }
  if (container == GUID_ContainerFormatJpeg) {
    PROPBAG2 name{};
    name.pstrName = const_cast<wchar_t*>(L"ImageQuality");
    VARIANT value{};
    value.vt = VT_R4;
    value.fltVal = 0.9f;
    options->Write(1, &name, &value);
  }
  STATSTG stat{};
  if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->WriteSource(source, nullptr)) ||
      FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(stream->Stat(&stat, STATFLAG_NONAME)) ||
      stat.cbSize.QuadPart == 0 || stat.cbSize.QuadPart > limit) {
    return false;
  }
  HGLOBAL memory = nullptr;
  if (FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return false;
  const auto* data = static_cast<const std::uint8_t*>(GlobalLock(memory));
  if (data == nullptr) return false;
  out.assign(data, data + stat.cbSize.QuadPart);
  GlobalUnlock(memory);
  return true;
}

// Bytes before the pixels of a packed DIB, 0 if it makes no sense.
std::size_t pixelOffset(const std::uint8_t* dib, std::size_t size) {
  BITMAPINFOHEADER head{};
  if (dib == nullptr || size < sizeof(head)) return 0;
  std::memcpy(&head, dib, sizeof(head));
  if (head.biSize < sizeof(head) || head.biSize > size) return 0;
  std::size_t at = head.biSize;
  if (head.biSize == sizeof(head) && head.biCompression == BI_BITFIELDS) at += 12;
  if (head.biClrUsed > 256) return 0;
  std::size_t colors = head.biClrUsed;
  if (colors == 0 && head.biBitCount > 0 && head.biBitCount <= 8) colors = std::size_t{1} << head.biBitCount;
  at += colors * sizeof(RGBQUAD);
  return at < size ? at : 0;
}

WICBitmapTransformOptions orientation(IWICBitmapFrameDecode* frame) {
  ComPtr<IWICMetadataQueryReader> reader;
  if (FAILED(frame->GetMetadataQueryReader(&reader))) return WICBitmapTransformRotate0;
  PROPVARIANT value;
  PropVariantInit(&value);
  UINT turn = 1;
  if (SUCCEEDED(reader->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) && value.vt == VT_UI2) turn = value.uiVal;
  PropVariantClear(&value);
  const auto both = [](WICBitmapTransformOptions a, WICBitmapTransformOptions b) {
    return static_cast<WICBitmapTransformOptions>(a | b);
  };
  switch (turn) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return both(WICBitmapTransformRotate270, WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return both(WICBitmapTransformRotate90, WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
  }
}

}  // namespace

bool encodeDib(const std::uint8_t* dib, std::size_t size, std::size_t limit, mk::sync::Bytes& out) {
  out.clear();
  try {
    const std::size_t offset = pixelOffset(dib, size);
    if (offset == 0 || size > MAXDWORD - sizeof(BITMAPFILEHEADER)) return false;
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;  // "BM"
    file.bfSize = static_cast<DWORD>(sizeof(file) + size);
    file.bfOffBits = static_cast<DWORD>(sizeof(file) + offset);
    mk::sync::Bytes bmp(sizeof(file) + size);
    std::memcpy(bmp.data(), &file, sizeof(file));
    std::memcpy(bmp.data() + sizeof(file), dib, size);
    const auto factory = makeFactory();
    if (!factory) return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    const auto source = decode(factory.Get(), bmp.data(), bmp.size(), frame);
    if (!source) return false;
    ComPtr<IWICBitmapSource> rgb;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, source.Get(), &rgb))) return false;
    return encode(factory.Get(), rgb.Get(), GUID_ContainerFormatPng, limit, out) ||
           encode(factory.Get(), rgb.Get(), GUID_ContainerFormatJpeg, limit, out);
  } catch (...) {
    out.clear();
    return false;
  }
}

bool decodeToDib(const mk::sync::Bytes& image, mk::sync::Bytes& dib) {
  dib.clear();
  try {
    const auto factory = makeFactory();
    if (!factory) return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    const auto source = decode(factory.Get(), image.data(), image.size(), frame);
    ComPtr<IWICBitmapSource> bgra;
    if (!source || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source.Get(), &bgra))) return false;
    const auto turn = orientation(frame.Get());
    if (turn != WICBitmapTransformRotate0) {
      // Turning reads the pixels out of order: decode only once.
      ComPtr<IWICBitmap> cached;
      ComPtr<IWICBitmapFlipRotator> rotator;
      if (FAILED(factory->CreateBitmapFromSource(bgra.Get(), WICBitmapCacheOnLoad, &cached)) ||
          FAILED(factory->CreateBitmapFlipRotator(&rotator)) || FAILED(rotator->Initialize(cached.Get(), turn))) {
        return false;
      }
      bgra = rotator;
    }
    UINT w = 0;
    UINT h = 0;
    if (!sizeOk(bgra.Get(), w, h)) return false;
    const UINT stride = w * 4;
    const UINT bytes = stride * h;  // at most 4 * kMaxPixels
    BITMAPINFOHEADER head{};
    head.biSize = sizeof(head);
    head.biWidth = static_cast<LONG>(w);
    head.biHeight = static_cast<LONG>(h);  // bottom row first: some programs know nothing else
    head.biPlanes = 1;
    head.biBitCount = 32;
    head.biCompression = BI_RGB;
    head.biSizeImage = bytes;
    mk::sync::Bytes rows(bytes);
    if (FAILED(bgra->CopyPixels(nullptr, stride, bytes, rows.data()))) return false;
    dib.resize(sizeof(head) + bytes);
    std::memcpy(dib.data(), &head, sizeof(head));
    for (UINT y = 0; y < h; ++y) {
      const std::uint8_t* from = rows.data() + static_cast<std::size_t>(stride) * y;
      std::uint8_t* to = dib.data() + sizeof(head) + static_cast<std::size_t>(stride) * (h - 1 - y);
      for (UINT x = 0; x < stride; x += 4) {
        const unsigned white = 255u - from[x + 3];
        for (UINT c = 0; c < 3; ++c) to[x + c] = static_cast<std::uint8_t>(from[x + c] + white);
        to[x + 3] = 255;
      }
    }
    return true;
  } catch (...) {
    dib.clear();
    return false;
  }
}

}  // namespace mk::win
