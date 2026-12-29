#include "preview.h"
#include <openssl/evp.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <type_traits>

namespace chubby {
  namespace {
    // Four base64 characters per 24-bit pixel. Reserve room for IDs, headers and
    // JSON on both links. Even the full set fits below the 4 MiB transport cap.
    constexpr size_t max_screens = 32, total_pixels = 768000;
    static_assert(4 * total_pixels + max_screens * 256 + 256 <= 3 * 1024 * 1024);

    struct Limit { unsigned edge; size_t pixels; };
    Limit limit_of(PreviewSize size, size_t count) {
      require(count && count <= max_screens);
      // Downsample on the host. Even an opening preview must never carry the original detail.
      if (size == PreviewSize::blurred) return {16, 256};
      if (size == PreviewSize::opening) return {1280, total_pixels};
      return {640, size == PreviewSize::tile ? 640 * 360 : std::min<size_t>(640 * 360, total_pixels / count)};
    }

    std::string encode(const void *bytes, int size) {
      std::string result(4 * (size / 3) + 1, '\0');
      const int length = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()),
                                         static_cast<const unsigned char *>(bytes), size);
      require(length > 0 && static_cast<size_t>(length) + 1 == result.size());
      result.resize(length);
      return result;
    }

    BITMAPINFOHEADER header(int width, int height) {
      BITMAPINFOHEADER info{};
      info.biSize = sizeof(info);
      info.biWidth = width;
      info.biHeight = height;
      info.biPlanes = 1;
      info.biBitCount = 24;
      info.biCompression = BI_RGB;
      return info;
    }

    // Only raw, tightly packed pixels cross the network. Construct the image
    // header here so a peer cannot supply a URL, file format or decoder options.
    std::string image_url(const Json &image, const Limit &limit) {
      const auto &pixels = image.at("pixels").get_ref<const std::string &>();
      require(image.size() == 3 && image.at("w").is_number_unsigned() && image.at("h").is_number_unsigned());
      const auto width = image.at("w").get<uint64_t>(), height = image.at("h").get<uint64_t>();
      require(width && width <= limit.edge && !(width % 4) && height && height <= limit.edge &&
              width * height <= limit.pixels && pixels.size() == 4 * width * height &&
              pixels.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/") == pixels.npos);
      const auto info = header(static_cast<int>(width), static_cast<int>(height));
      BITMAPFILEHEADER file{};
      unsigned char bytes[sizeof(file) + sizeof(info)];
      static_assert(sizeof(bytes) == 54); // Divisible by 3, no base64 padding between header and pixels.
      file.bfType = 0x4D42;
      file.bfOffBits = sizeof(bytes);
      file.bfSize = static_cast<DWORD>(sizeof(bytes) + 3 * width * height);
      std::memcpy(bytes, &file, sizeof(file));
      std::memcpy(bytes + sizeof(file), &info, sizeof(info));
      return "data:image/bmp;base64," + encode(bytes, sizeof(bytes)) + pixels;
    }
  }

  Json capture_preview(const CaptureTarget &target, PreviewSize size, size_t count) {
    if (!target.active()) return nullptr;
    using DC = std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)>;
    DC source(CreateDCW(nullptr, target.output.name, nullptr, nullptr), DeleteDC);
    if (!source) return nullptr;
    const int w = GetDeviceCaps(source.get(), HORZRES), h = GetDeviceCaps(source.get(), VERTRES);
    if (w <= 0 || h <= 0) return nullptr;
    const auto limit = limit_of(size, count);
    const double scale = std::min({1.0, double(limit.edge) / w, double(limit.edge) / h,
                                   std::sqrt(double(limit.pixels) / (double(w) * h))});
    const int width = static_cast<int>(w * scale) & ~3, height = static_cast<int>(h * scale);
    if (!width || !height) return nullptr;

    DC dest(CreateCompatibleDC(source.get()), DeleteDC);
    if (!dest || !SetStretchBltMode(dest.get(), HALFTONE) || !SetBrushOrgEx(dest.get(), 0, 0, nullptr)) return nullptr;
    BITMAPINFO info{};
    info.bmiHeader = header(width, height);
    void *pixels = nullptr;
    std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> bitmap(
        CreateDIBSection(source.get(), &info, DIB_RGB_COLORS, &pixels, nullptr, 0), DeleteObject);
    if (!bitmap || !pixels) return nullptr;
    const auto old = SelectObject(dest.get(), bitmap.get());
    if (!old) return nullptr;
    const bool copied = StretchBlt(dest.get(), 0, 0, width, height, source.get(), 0, 0, w, h, SRCCOPY) && GdiFlush();
    SelectObject(dest.get(), old);
    if (!copied || !target.active()) return nullptr;
    return {{"w",width},{"h",height},{"pixels",encode(pixels, width * height * 3)}};
  }

  Json preview_images(const Json &reply, const Json &screens, PreviewSize size, bool blurred) {
    const auto &images = reply.at("images");
    require(reply.size() == 2 && reply.at("ok") == true && images.is_object() &&
            !screens.empty() && screens.size() <= max_screens);
    Json result = Json::object();
    const size_t count = size == PreviewSize::monitors ? screens.size() : 1;
    const auto limit = limit_of(blurred ? PreviewSize::blurred : size, count);
    for (size_t i = 0; i < count; ++i) {
      const auto &id = screens.at(i).at("id").get_ref<const std::string &>();
      if (images.contains(id)) result[id] = image_url(images.at(id), limit);
    }
    require(result.size() == images.size());
    return result;
  }
}
