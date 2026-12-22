// Host tests for the resize and EXIF core. Built against a Linux Skia.
#include "ImageResize.h"
#include "Exif.h"
#include "ExifContainer.h"

#include "include/codec/SkCodec.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPngDecoder.h"
#include "include/codec/SkWebpDecoder.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkData.h"
#include "include/core/SkSamplingOptions.h"
#include "include/encode/SkJpegEncoder.h"
#include "include/encode/SkPngEncoder.h"
#include "include/encode/SkWebpEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using skiaresize::Exif;
using skiaresize::ExifContainer;

static int gFailures = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__,      \
                   #cond);                                                     \
      gFailures++;                                                             \
    }                                                                          \
  } while (0)

static std::vector<uint8_t> readAll(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
}

static void writeAll(const std::string &path,
                     const std::vector<uint8_t> &bytes) {
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char *>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

static SkBitmap solid(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
  SkBitmap bitmap;
  bitmap.allocPixels(SkImageInfo::Make(w, h, kN32_SkColorType, kOpaque_SkAlphaType));
  bitmap.eraseColor(SkColorSetARGB(255, r, g, b));
  return bitmap;
}

static std::vector<uint8_t> encodeJpeg(const SkBitmap &bitmap, int quality) {
  auto data = SkJpegEncoder::Encode(bitmap.pixmap(), [&] {
    SkJpegEncoder::Options options;
    options.fQuality = quality;
    return options;
  }());
  const auto *bytes = static_cast<const uint8_t *>(data->data());
  return std::vector<uint8_t>(bytes, bytes + data->size());
}

static std::vector<uint8_t> encodePng(const SkBitmap &bitmap) {
  auto data = SkPngEncoder::Encode(bitmap.pixmap(), SkPngEncoder::Options());
  const auto *bytes = static_cast<const uint8_t *>(data->data());
  return std::vector<uint8_t>(bytes, bytes + data->size());
}

// Little-endian TIFF with orientation, a GPS IFD, a MakerNote, ImageWidth,
// and a thumbnail IFD that a copy must drop.
static std::vector<uint8_t> sampleExif(uint16_t orientation, uint32_t width,
                                       uint32_t height) {
  std::vector<uint8_t> t;
  auto put16 = [&](uint16_t v) {
    t.push_back(static_cast<uint8_t>(v));
    t.push_back(static_cast<uint8_t>(v >> 8));
  };
  auto put32 = [&](uint32_t v) {
    t.push_back(static_cast<uint8_t>(v));
    t.push_back(static_cast<uint8_t>(v >> 8));
    t.push_back(static_cast<uint8_t>(v >> 16));
    t.push_back(static_cast<uint8_t>(v >> 24));
  };
  auto patch32 = [&](size_t at, uint32_t v) {
    t[at] = static_cast<uint8_t>(v);
    t[at + 1] = static_cast<uint8_t>(v >> 8);
    t[at + 2] = static_cast<uint8_t>(v >> 16);
    t[at + 3] = static_cast<uint8_t>(v >> 24);
  };

  t.push_back('I');
  t.push_back('I');
  put16(42);
  put32(8);

  // IFD0 at 8: ImageWidth, ImageLength, Orientation, MakerNote, ExifIFD,
  // GPSIFD. Next IFD filled later.
  const uint16_t ifd0Count = 6;
  put16(ifd0Count);
  auto entry = [&](uint16_t tag, uint16_t type, uint32_t count) {
    put16(tag);
    put16(type);
    put32(count);
  };
  entry(0x0100, 4, 1);
  put32(width);
  entry(0x0101, 4, 1);
  put32(height);
  entry(0x0112, 3, 1);
  put16(orientation);
  put16(0);
  entry(0x927C, 7, 4); // MakerNote, 4 bytes, stored inline
  t.push_back('M');
  t.push_back('N');
  t.push_back('O');
  t.push_back('T');
  entry(0x8769, 4, 1);
  size_t exifPtr = t.size();
  put32(0);
  entry(0x8825, 4, 1);
  size_t gpsPtr = t.size();
  put32(0);
  size_t nextIfd = t.size();
  put32(0);

  // Exif IFD: PixelXDimension, PixelYDimension
  if (t.size() % 2) {
    t.push_back(0);
  }
  patch32(exifPtr, static_cast<uint32_t>(t.size()));
  put16(2);
  entry(0xA002, 4, 1);
  put32(width);
  entry(0xA003, 4, 1);
  put32(height);
  put32(0);

  // GPS IFD: GPSLatitudeRef = "N"
  if (t.size() % 2) {
    t.push_back(0);
  }
  patch32(gpsPtr, static_cast<uint32_t>(t.size()));
  put16(1);
  entry(0x0001, 2, 2);
  t.push_back('N');
  t.push_back(0);
  t.push_back(0);
  t.push_back(0);
  put32(0);

  // IFD1 thumbnail marker: JPEGInterchangeFormat
  if (t.size() % 2) {
    t.push_back(0);
  }
  patch32(nextIfd, static_cast<uint32_t>(t.size()));
  put16(1);
  entry(0x0201, 4, 1);
  put32(0);
  put32(0);
  return t;
}

static std::vector<uint8_t> jpegWithExif(const std::vector<uint8_t> &jpeg,
                                         const std::vector<uint8_t> &tiff) {
  std::vector<uint8_t> out;
  out.push_back(0xFF);
  out.push_back(0xD8);
  const uint8_t header[] = {'E', 'x', 'i', 'f', 0, 0};
  size_t length = 2 + sizeof(header) + tiff.size();
  out.push_back(0xFF);
  out.push_back(0xE1);
  out.push_back(static_cast<uint8_t>(length >> 8));
  out.push_back(static_cast<uint8_t>(length));
  out.insert(out.end(), header, header + sizeof(header));
  out.insert(out.end(), tiff.begin(), tiff.end());
  out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
  return out;
}

static SkBitmap decodeFile(const std::string &path) {
  auto bytes = readAll(path);
  auto data = SkData::MakeWithCopy(bytes.data(), bytes.size());
  SkCodec::Result result = SkCodec::kSuccess;
  std::unique_ptr<SkCodec> codec;
  auto format = ExifContainer::sniff(bytes.data(), bytes.size());
  if (format == SkEncodedImageFormat::kPNG) {
    codec = SkPngDecoder::Decode(data, &result);
  } else if (format == SkEncodedImageFormat::kWEBP) {
    codec = SkWebpDecoder::Decode(data, &result);
  } else {
    codec = SkJpegDecoder::Decode(data, &result);
  }
  SkBitmap bitmap;
  if (!codec) {
    return bitmap;
  }
  auto info = codec->getInfo().makeColorType(kN32_SkColorType);
  bitmap.allocPixels(info);
  codec->getPixels(bitmap.pixmap());
  return bitmap;
}

static skiaresize::Outcome run(const std::string &path, int maxW, int maxH,
                               const std::string &cache,
                               std::optional<SkEncodedImageFormat> format = {},
                               int quality = 90) {
  skiaresize::ResizeOptions options;
  options.maxWidth = maxW;
  options.maxHeight = maxH;
  options.format = format;
  options.quality = quality;
  auto resolved = skiaresize::resolvePath(path);
  CHECK(resolved.has_value());
  return skiaresize::resizeFile(path, resolved.value_or(path), options, cache);
}

static skiaresize::Outcome
runToSize(const std::string &path, int max, const std::string &cache,
          const skiaresize::SizeTarget &target,
          std::optional<SkEncodedImageFormat> format = {}) {
  skiaresize::ResizeOptions options;
  options.maxWidth = max;
  options.maxHeight = max;
  options.format = format;
  options.sizeTarget = target;
  return skiaresize::resizeFile(path, path, options, cache);
}

static size_t fileCount(const std::string &directory) {
  if (!std::filesystem::exists(directory)) {
    return 0;
  }
  return static_cast<size_t>(
      std::distance(std::filesystem::directory_iterator(directory),
                    std::filesystem::directory_iterator()));
}

static std::optional<Exif::Tiff> readExif(const std::string &path) {
  auto bytes = readAll(path);
  auto format = ExifContainer::sniff(bytes.data(), bytes.size());
  if (!format) {
    return std::nullopt;
  }
  auto span = ExifContainer::findExif(*format, bytes.data(), bytes.size());
  return span ? Exif::parse(span->data, span->size) : std::nullopt;
}

// Where EXIF orientations 1 to 8 show the stored pixel (x, y) of a
// width x height image, written out from the EXIF definition: what the stored
// row 0 and column 0 are on screen.
static std::pair<int, int> uprightPosition(int orientation, int x, int y,
                                           int width, int height) {
  int right = width - 1 - x;
  int bottom = height - 1 - y;
  switch (orientation) {
  case 2: // top, right
    return {right, y};
  case 3: // bottom, right
    return {right, bottom};
  case 4: // bottom, left
    return {x, bottom};
  case 5: // left, top
    return {y, x};
  case 6: // right, top
    return {bottom, x};
  case 7: // right, bottom
    return {bottom, right};
  case 8: // left, bottom
    return {y, right};
  default: // top, left
    return {x, y};
  }
}

static bool near(SkColor a, SkColor b, int tolerance) {
  auto close = [&](int x, int y) { return std::abs(x - y) <= tolerance; };
  return close(SkColorGetR(a), SkColorGetR(b)) &&
         close(SkColorGetG(a), SkColorGetG(b)) &&
         close(SkColorGetB(a), SkColorGetB(b));
}

// Shapes, gradients and a little grain, different in every corner.
static SkBitmap photo(int width, int height) {
  SkBitmap bitmap;
  bitmap.allocPixels(SkImageInfo::Make(width, height, kRGBA_8888_SkColorType,
                                       kOpaque_SkAlphaType));
  auto channel = [](double value) {
    return static_cast<uint8_t>(std::clamp(value, 0.0, 255.0));
  };
  uint32_t random = 1;
  for (int y = 0; y < height; y++) {
    auto *row = static_cast<uint8_t *>(bitmap.getAddr(0, y));
    double v = static_cast<double>(y) / height;
    for (int x = 0; x < width; x++) {
      double u = static_cast<double>(x) / width;
      random = random * 1664525u + 1013904223u;
      double grain = static_cast<double>(random >> 28) - 7.5;
      double wave = 30 * std::sin(u * 60) * std::cos(v * 45);
      double disc = std::hypot(u - 0.3, v - 0.25) < 0.15 ? 60 : 0;
      row[x * 4] = channel(40 + 160 * u + wave + grain);
      row[x * 4 + 1] = channel(50 + 150 * v + wave + disc + grain);
      row[x * 4 + 2] = channel(200 - 90 * u - 80 * v + disc + grain);
      row[x * 4 + 3] = 255;
    }
  }
  return bitmap;
}

// Peak signal-to-noise ratio in dB, higher is closer. `expected` is in stored
// orientation, `actual` upright.
static double psnr(const SkBitmap &expected, const SkBitmap &actual,
                   int orientation) {
  double sum = 0;
  for (int y = 0; y < expected.height(); y++) {
    for (int x = 0; x < expected.width(); x++) {
      auto [ux, uy] = uprightPosition(orientation, x, y, expected.width(),
                                      expected.height());
      SkColor a = expected.getColor(x, y);
      SkColor b = actual.getColor(ux, uy);
      auto add = [&](int p, int q) { sum += (p - q) * (p - q); };
      add(SkColorGetR(a), SkColorGetR(b));
      add(SkColorGetG(a), SkColorGetG(b));
      add(SkColorGetB(a), SkColorGetB(b));
    }
  }
  double mean = sum / (3.0 * expected.width() * expected.height());
  return mean == 0 ? 100 : 10 * std::log10(255.0 * 255.0 / mean);
}

static void testOrientations(const std::filesystem::path &dir) {
  auto cache = (dir / "orientations").string();
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  auto isUpright = [](const skiaresize::Outcome &outcome) {
    auto exif = readExif(outcome.result.path);
    CHECK(exif.has_value());
    if (!exif) {
      return;
    }
    CHECK(Exif::orientation(*exif) == 1);
    const auto *x = exif->exif ? Exif::find(*exif->exif, 0xA002) : nullptr;
    const auto *y = exif->exif ? Exif::find(*exif->exif, 0xA003) : nullptr;
    CHECK(x && Exif::read32(x->value.data(), exif->bigEndian) ==
                   static_cast<uint32_t>(outcome.result.outputWidth));
    CHECK(y && Exif::read32(y->value.data(), exif->bigEndian) ==
                   static_cast<uint32_t>(outcome.result.outputHeight));
  };

  // Every pixel has its own color. Lossless in (WebP) and out (PNG), so each
  // one must come out exactly, and exactly in its place.
  SkBitmap unique = solid(kWidth, kHeight, 0, 0, 0);
  for (int y = 0; y < kHeight; y++) {
    for (int x = 0; x < kWidth; x++) {
      unique.erase(SkColorSetARGB(255, x * 2, y * 3, (x * 7 + y * 13) % 256),
                   SkIRect::MakeXYWH(x, y, 1, 1));
    }
  }
  SkWebpEncoder::Options lossless;
  lossless.fCompression = SkWebpEncoder::Compression::kLossless;
  auto webp = SkWebpEncoder::Encode(unique.pixmap(), lossless);
  CHECK(webp != nullptr);

  // A color per quadrant, to survive JPEG and scaling.
  const SkColor colors[] = {SK_ColorRED, SK_ColorGREEN, SK_ColorBLUE,
                            SK_ColorWHITE};
  SkBitmap quadrants = solid(kWidth, kHeight, 0, 0, 0);
  for (int i = 0; i < 4; i++) {
    quadrants.erase(colors[i],
                    SkIRect::MakeXYWH(i % 2 * kWidth / 2, i / 2 * kHeight / 2,
                                      kWidth / 2, kHeight / 2));
  }
  auto jpeg = encodeJpeg(quadrants, 100);

  for (int orientation = 1; orientation <= 8; orientation++) {
    bool swaps = orientation >= 5;
    auto tiff = sampleExif(static_cast<uint16_t>(orientation), kWidth, kHeight);
    auto name = "orientation-" + std::to_string(orientation);

    auto exactPath = (dir / (name + ".webp")).string();
    auto file = ExifContainer::embedExif(
        SkEncodedImageFormat::kWEBP,
        static_cast<const uint8_t *>(webp->data()), webp->size(), tiff, kWidth,
        kHeight);
    CHECK(file.has_value());
    writeAll(exactPath, file.value_or(std::vector<uint8_t>()));
    auto exact =
        run(exactPath, 1000, 1000, cache, SkEncodedImageFormat::kPNG);
    CHECK(!exact.failure.has_value());
    CHECK(exact.result.status == "converted");
    CHECK(exact.result.orientation == orientation);
    CHECK(exact.result.outputWidth == (swaps ? kHeight : kWidth));
    CHECK(exact.result.outputHeight == (swaps ? kWidth : kHeight));
    isUpright(exact);
    auto pixels = decodeFile(exact.result.path);
    CHECK(pixels.width() == exact.result.outputWidth &&
          pixels.height() == exact.result.outputHeight);
    int wrong = 0;
    if (pixels.width() == exact.result.outputWidth &&
        pixels.height() == exact.result.outputHeight) {
      for (int y = 0; y < kHeight; y++) {
        for (int x = 0; x < kWidth; x++) {
          auto [ux, uy] =
              uprightPosition(orientation, x, y, kWidth, kHeight);
          wrong += pixels.getColor(ux, uy) != unique.getColor(x, y);
        }
      }
    }
    CHECK(wrong == 0);

    // 1000: no scaling. 48: the reduced decode is the final size. 40: a
    // reduced decode, then scaling.
    auto jpegPath = (dir / (name + ".jpg")).string();
    writeAll(jpegPath, jpegWithExif(jpeg, tiff));
    for (int max : {1000, 48, 40}) {
      auto outcome = run(jpegPath, max, max, cache, SkEncodedImageFormat::kPNG);
      CHECK(!outcome.failure.has_value());
      int longSide = std::min(max, kWidth);
      int shortSide = longSide * kHeight / kWidth;
      CHECK(outcome.result.outputWidth == (swaps ? shortSide : longSide));
      CHECK(outcome.result.outputHeight == (swaps ? longSide : shortSide));
      CHECK(outcome.result.decodedWidth == (max == 1000 ? kWidth : 48));
      CHECK(outcome.result.decodedHeight == (max == 1000 ? kHeight : 32));
      isUpright(outcome);
      auto scaled = decodeFile(outcome.result.path);
      CHECK(scaled.width() == outcome.result.outputWidth &&
            scaled.height() == outcome.result.outputHeight);
      if (scaled.width() != outcome.result.outputWidth ||
          scaled.height() != outcome.result.outputHeight) {
        continue;
      }
      for (int i = 0; i < 4; i++) {
        int x = longSide / 4 + i % 2 * longSide / 2;
        int y = shortSide / 4 + i / 2 * shortSide / 2;
        auto [ux, uy] =
            uprightPosition(orientation, x, y, longSide, shortSide);
        CHECK(near(scaled.getColor(ux, uy), colors[i], 12));
      }
    }
  }
}

static void testReducedDecode(const std::filesystem::path &dir) {
  auto cache = (dir / "reduced").string();

  // The decode size covers the target, and no smaller one does.
  auto odd = encodeJpeg(solid(803, 601, 9, 9, 9), 90);
  SkCodec::Result status = SkCodec::kSuccess;
  auto codec = SkJpegDecoder::Decode(
      SkData::MakeWithCopy(odd.data(), odd.size()), &status);
  CHECK(codec != nullptr);
  if (codec) {
    for (int max = 1; max <= 803; max++) {
      auto [width, height] = skiaresize::fitSize(803, 601, max, max);
      auto target =
          SkISize::Make(static_cast<int>(width), static_cast<int>(height));
      auto size = skiaresize::reducedDecodeSize(*codec, target);
      CHECK(size.width() >= target.width() && size.height() >= target.height());
      CHECK(size.width() <= 803 && size.height() <= 601);
      for (int eighths = 1; eighths <= 8; eighths++) {
        auto other = codec->getScaledDimensions(eighths / 8.0f);
        CHECK(other.width() >= size.width() || other.width() < target.width() ||
              other.height() < target.height());
      }
    }
  }
  auto png = encodePng(solid(80, 40, 9, 9, 9));
  auto pngCodec = SkPngDecoder::Decode(
      SkData::MakeWithCopy(png.data(), png.size()), &status);
  CHECK(pngCodec && skiaresize::reducedDecodeSize(
                        *pngCodec, SkISize::Make(10, 5)) ==
                        SkISize::Make(80, 40));

  // A 12 MP photo, upright and rotated, against a full decode scaled down.
  auto source = encodeJpeg(photo(4032, 3024), 90);
  auto landscape = (dir / "landscape.jpg").string();
  auto portrait = (dir / "portrait.jpg").string();
  writeAll(landscape, source);
  writeAll(portrait, jpegWithExif(source, sampleExif(6, 4032, 3024)));
  auto full = decodeFile(landscape);
  SkBitmap expected;
  expected.allocPixels(full.info().makeWH(1080, 810));
  CHECK(full.pixmap().scalePixels(
      expected.pixmap(),
      SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear)));
  for (int orientation : {1, 6}) {
    bool swaps = orientation == 6;
    auto outcome = run(swaps ? portrait : landscape, 1080, 1080, cache,
                       std::nullopt, 95);
    CHECK(!outcome.failure.has_value());
    CHECK(outcome.result.originalWidth == (swaps ? 3024 : 4032));
    CHECK(outcome.result.outputWidth == (swaps ? 810 : 1080));
    CHECK(outcome.result.outputHeight == (swaps ? 1080 : 810));
    CHECK(outcome.result.decodes == 1);
    // 3/8. 2/8 would be 1008, below 1080.
    CHECK(outcome.result.decodedWidth == 1512);
    CHECK(outcome.result.decodedHeight == 1134);
    auto actual = decodeFile(outcome.result.path);
    bool sizeMatches = actual.width() == outcome.result.outputWidth &&
                       actual.height() == outcome.result.outputHeight;
    CHECK(sizeMatches);
    if (sizeMatches) {
      double similarity = psnr(expected, actual, orientation);
      std::printf("reduced decode, orientation %d: PSNR %.1f dB\n", orientation,
                  similarity);
      CHECK(similarity > 30);
    }
  }
}

static void testSizeTarget(const std::filesystem::path &dir) {
  using skiaresize::SizeTarget;
  auto cache = (dir / "size-target").string();
  auto fixedCache = (dir / "fixed-quality").string();
  auto path = (dir / "target.jpg").string();
  writeAll(path, jpegWithExif(encodeJpeg(photo(1200, 900), 92),
                              sampleExif(6, 1200, 900)));
  constexpr int kMax = 600;

  // The copy resizeFile makes at a fixed quality, to choose limits from and to
  // compare the result of a search with.
  auto fixed = [&](int quality, std::optional<SkEncodedImageFormat> format =
                                    std::nullopt) {
    auto outcome = run(path, kMax, kMax, fixedCache, format, quality);
    CHECK(!outcome.failure.has_value());
    CHECK(outcome.result.outputQuality == quality);
    return readAll(outcome.result.path);
  };
  auto sizeAt = [&](int quality, std::optional<SkEncodedImageFormat> format =
                                     std::nullopt) {
    return static_cast<int64_t>(fixed(quality, format).size());
  };
  // Runs a search and checks what holds for each: one decode, one file, the
  // reported size, and the contents of a copy at the reported quality.
  auto search = [&](const SizeTarget &target,
                    std::optional<SkEncodedImageFormat> format = std::nullopt) {
    size_t before = fileCount(cache);
    auto outcome = runToSize(path, kMax, cache, target, format);
    CHECK(!outcome.failure.has_value());
    CHECK(outcome.result.status == "resized");
    CHECK(outcome.result.outputWidth == 450 &&
          outcome.result.outputHeight == 600);
    CHECK(fileCount(cache) == before + 1);
    CHECK(outcome.result.decodes == 1);
    // ceil(log2(100 + 1)) tries at most.
    CHECK(outcome.result.encodes >= 1 && outcome.result.encodes <= 7);
    auto file = readAll(outcome.result.path);
    CHECK(outcome.result.outputFileSize == static_cast<int64_t>(file.size()));
    CHECK(outcome.result.outputQuality.has_value());
    int quality = outcome.result.outputQuality.value_or(1);
    CHECK(quality >= target.minQuality && quality <= target.maxQuality);
    CHECK(file == fixed(quality, format));
    auto exif = readExif(outcome.result.path);
    CHECK(exif && Exif::orientation(*exif) == 1);
    return outcome.result;
  };

  // A range is reached.
  int64_t low = sizeAt(60);
  int64_t high = sizeAt(75);
  CHECK(low < high);
  auto ranged = search({.minBytes = low, .maxBytes = high});
  CHECK(ranged.outputFileSize >= low && ranged.outputFileSize <= high);

  // Both limits are inclusive.
  int64_t only = sizeAt(47);
  CHECK(search({.minBytes = only, .maxBytes = only}).outputFileSize == only);

  // The first quality tried is good enough: no second encode.
  auto first = search({.minBytes = 1, .maxBytes = 100'000'000});
  CHECK(first.encodes == 1 && first.outputQuality == 60);

  // maxBytes alone gives the highest quality that fits: the next does not.
  for (auto format : {SkEncodedImageFormat::kJPEG, SkEncodedImageFormat::kWEBP}) {
    int64_t limit = sizeAt(70, format) + 1;
    auto best = search({.maxBytes = limit}, format);
    CHECK(best.outputFormat == format);
    CHECK(best.outputFileSize <= limit);
    int quality = best.outputQuality.value_or(100);
    CHECK(quality < 100 && sizeAt(quality + 1, format) > limit);
  }
  CHECK(search({.maxBytes = 100'000'000}).outputQuality == 100);

  // Even minQuality is too large: the copy at minQuality.
  auto tooLarge = search({.maxBytes = 1, .minQuality = 50});
  CHECK(tooLarge.outputQuality == 50 && tooLarge.outputFileSize > 1);

  // Even maxQuality is too small: the copy at maxQuality.
  auto tooSmall = search(
      {.minBytes = 99'000'000, .maxBytes = 100'000'000, .maxQuality = 80});
  CHECK(tooSmall.outputQuality == 80);

  // The range falls between two qualities: the one below.
  int64_t below = sizeAt(60);
  int64_t above = sizeAt(61);
  CHECK(above - below >= 2);
  auto between = search({.minBytes = below + 1, .maxBytes = above - 1});
  CHECK(between.outputQuality == 60);

  // A single quality.
  auto single = search({.maxBytes = 1, .minQuality = 33, .maxQuality = 33});
  CHECK(single.outputQuality == 33 && single.encodes == 1);

  // Small enough already, with nothing else to change: not written.
  auto original = readAll(path);
  auto originalSize = static_cast<int64_t>(original.size());
  size_t files = fileCount(cache);
  auto unchanged = runToSize(path, 5000, cache, {.maxBytes = originalSize});
  CHECK(!unchanged.failure.has_value());
  CHECK(unchanged.result.status == "unchanged");
  CHECK(unchanged.result.path == path);
  CHECK(unchanged.result.outputFileSize == originalSize);
  CHECK(!unchanged.result.outputQuality.has_value());
  CHECK(unchanged.result.decodes == 0 && unchanged.result.encodes == 0);
  CHECK(fileCount(cache) == files);

  // One byte too large: encoded again at the same dimensions.
  auto again = runToSize(path, 5000, cache, {.maxBytes = originalSize - 1});
  CHECK(!again.failure.has_value());
  CHECK(again.result.status == "converted");
  CHECK(again.result.path != path);
  CHECK(again.result.outputWidth == 900 && again.result.outputHeight == 1200);
  CHECK(again.result.outputFileSize < originalSize);
  CHECK(readAll(again.result.path).size() ==
        static_cast<size_t>(again.result.outputFileSize));
  CHECK(fileCount(cache) == files + 1);
  CHECK(readAll(path) == original);

  // A PNG that keeps its format has no quality to search, even when it is
  // small enough. Converted to JPEG, it has.
  auto png = (dir / "target.png").string();
  writeAll(png, encodePng(solid(64, 32, 1, 2, 3)));
  files = fileCount(cache);
  for (int max : {5000, 16}) {
    auto rejected = runToSize(png, max, cache, {.maxBytes = 1'000'000});
    CHECK(rejected.failure && rejected.failure->code == "INVALID_OPTIONS");
  }
  CHECK(fileCount(cache) == files);
  auto fromPng = runToSize(png, 16, cache, {.maxBytes = 1'000'000},
                           SkEncodedImageFormat::kJPEG);
  CHECK(!fromPng.failure.has_value() && fromPng.result.outputQuality == 100);

  // Without a target, PNG copies report a size and no quality.
  auto plain = run(png, 16, 16, cache);
  CHECK(!plain.failure.has_value() && !plain.result.outputQuality.has_value());
  CHECK(plain.result.outputFileSize ==
        static_cast<int64_t>(readAll(plain.result.path).size()));
}

static void testValidateOptions() {
  using skiaresize::RawOptions;
  constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
  constexpr double kInfinity = std::numeric_limits<double>::infinity();
  // Checks options on top of a valid maxWidth and maxHeight.
  auto valid = [](RawOptions raw, skiaresize::ResizeOptions *parsed = nullptr) {
    raw.maxWidth = raw.maxWidth.value_or(10);
    raw.maxHeight = raw.maxHeight.value_or(10);
    skiaresize::ResizeOptions options;
    options.quality = 7;
    skiaresize::Failure failure;
    bool ok = skiaresize::validateOptions(raw, options, failure);
    CHECK(ok || failure.code == "INVALID_OPTIONS");
    CHECK(ok || !failure.message.empty());
    // A rejected call leaves the output alone.
    CHECK(ok || (options.quality == 7 && options.maxWidth == 0));
    if (parsed != nullptr) {
      *parsed = options;
    }
    return ok;
  };
  skiaresize::ResizeOptions options;
  skiaresize::Failure failure;

  CHECK(!skiaresize::validateOptions({}, options, failure));
  CHECK(!skiaresize::validateOptions({.maxWidth = 10}, options, failure));
  CHECK(!skiaresize::validateOptions({.maxHeight = 10}, options, failure));
  CHECK(!valid({.maxWidth = 0}));
  CHECK(!valid({.format = 1}));
  CHECK(!valid({.quality = 0}));
  CHECK(!valid({.quality = 101}));
  CHECK(!valid({.quality = kNaN}));
  CHECK(valid({.format = 3, .quality = 80}, &options));
  CHECK(options.quality == 80 && options.format == SkEncodedImageFormat::kJPEG);
  CHECK(valid({}, &options));
  CHECK(options.quality == 90 && !options.sizeTarget.has_value());
  CHECK(valid({.format = 4, .quality = 80}));

  CHECK(valid({.maxBytes = 1}, &options));
  CHECK(options.sizeTarget.has_value());
  if (options.sizeTarget) {
    CHECK(options.sizeTarget->minBytes == 0);
    CHECK(options.sizeTarget->maxBytes == 1);
    CHECK(options.sizeTarget->minQuality == 20);
    CHECK(options.sizeTarget->maxQuality == 100);
  }
  CHECK(valid({.format = 6,
               .minBytes = 200,
               .maxBytes = 200,
               .minQuality = 1,
               .maxQuality = 1},
              &options));
  if (options.sizeTarget) {
    CHECK(options.sizeTarget->minBytes == 200);
    CHECK(options.sizeTarget->minQuality == 1);
    CHECK(options.sizeTarget->maxQuality == 1);
  }
  CHECK(valid({.minBytes = 0, .maxBytes = 5}));

  for (double bad : {0.0, -1.0, 1.5, kNaN, kInfinity}) {
    CHECK(!valid({.maxBytes = bad}));
    CHECK(!valid({.maxBytes = 100, .minQuality = bad}));
    CHECK(!valid({.maxBytes = 100, .maxQuality = bad}));
  }
  for (double bad : {-1.0, 1.5, 101.0, kNaN, kInfinity}) {
    CHECK(!valid({.minBytes = bad, .maxBytes = 100}));
  }
  CHECK(!valid({.maxBytes = 100, .minQuality = 101}));
  CHECK(!valid({.maxBytes = 100, .maxQuality = 101}));
  CHECK(!valid({.maxBytes = 100, .minQuality = 60, .maxQuality = 59}));
  // Below the default minQuality of 20.
  CHECK(!valid({.maxBytes = 100, .maxQuality = 19}));
  // These need maxBytes.
  CHECK(!valid({.minBytes = 0}));
  CHECK(!valid({.minQuality = 20}));
  CHECK(!valid({.maxQuality = 100}));
  // These cannot go with it.
  CHECK(!valid({.quality = 80, .maxBytes = 100}));
  CHECK(!valid({.format = 4, .maxBytes = 100}));
}

int main() {
  // fitSize: never upscales, keeps aspect, rounds the free side down.
  {
    auto [w, h] = skiaresize::fitSize(100, 50, 200, 200);
    CHECK(w == 100 && h == 50);
    auto fit = skiaresize::fitSize(4000, 3000, 1920, 1920);
    CHECK(fit.first == 1920 && fit.second == 1440);
    auto tall = skiaresize::fitSize(100, 1000, 50, 100);
    CHECK(tall.first == 10 && tall.second == 100);
    auto tiny = skiaresize::fitSize(100, 1, 10, 10);
    CHECK(tiny.first == 10 && tiny.second == 1);
  }

  // Paths
  CHECK(skiaresize::resolvePath("/tmp/a.jpg").has_value());
  CHECK(skiaresize::resolvePath("file:///tmp/a%20b.jpg") == "/tmp/a b.jpg");
  CHECK(skiaresize::resolvePath("file://localhost/tmp/a.jpg") == "/tmp/a.jpg");
  CHECK(!skiaresize::resolvePath("relative.jpg").has_value());
  CHECK(!skiaresize::resolvePath("https://example/a.jpg").has_value());
  CHECK(!skiaresize::resolvePath("file://example.com/tmp/a.jpg").has_value());
  CHECK(!skiaresize::resolvePath("file:///tmp/a%2").has_value());

  auto dir = std::filesystem::temp_directory_path() / "skia-image-resize-host";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  auto cache = (dir / "cache").string();

  // Downscale a JPEG and leave the original bytes alone.
  auto src = (dir / "photo.jpg").string();
  writeAll(src, encodeJpeg(solid(80, 40, 200, 10, 10), 90));
  auto before = readAll(src);
  auto resized = run(src, 40, 40, cache);
  CHECK(!resized.failure.has_value());
  CHECK(resized.result.status == "resized");
  CHECK(resized.result.originalWidth == 80 && resized.result.originalHeight == 40);
  CHECK(resized.result.outputWidth == 40 && resized.result.outputHeight == 20);
  CHECK(resized.result.path != src);
  CHECK(readAll(src) == before);
  auto decoded = decodeFile(resized.result.path);
  CHECK(decoded.width() == 40 && decoded.height() == 20);

  // Never upscale, and same format means unchanged: nothing written.
  auto unchanged = run(src, 800, 800, cache);
  CHECK(!unchanged.failure.has_value());
  CHECK(unchanged.result.status == "unchanged");
  CHECK(unchanged.result.path == src);
  CHECK(unchanged.result.outputWidth == 80);
  CHECK(unchanged.result.outputFileSize == static_cast<int64_t>(before.size()));
  CHECK(!unchanged.result.outputQuality.has_value());

  // Format conversion writes a copy even when the size already fits.
  auto converted =
      run(src, 800, 800, cache, SkEncodedImageFormat::kPNG);
  CHECK(!converted.failure.has_value());
  CHECK(converted.result.status == "converted");
  CHECK(converted.result.outputFormat == SkEncodedImageFormat::kPNG);
  CHECK(converted.result.path.size() > 4);
  CHECK(converted.result.path.substr(converted.result.path.size() - 4) == ".png");

  // Same input and options produce the same file contents.
  auto again = run(src, 40, 40, cache);
  CHECK(readAll(resized.result.path) == readAll(again.result.path));

  // file:// URI with a space encoded.
  auto spaced = (dir / "a b.jpg").string();
  writeAll(spaced, before);
  std::string uri = "file://" + (dir / "a%20b.jpg").string();
  auto fromUri = run(uri, 40, 40, cache);
  CHECK(!fromUri.failure.has_value());
  CHECK(fromUri.result.status == "resized");

  // Orientation 6: stored 8x4, upright 4x8. Converting bakes the rotation.
  SkBitmap wide = solid(8, 4, 0, 0, 0);
  // Left half red, right half blue, so rotation is visible.
  // eraseColor writes the native pixel layout; a raw SkColor store does not.
  wide.erase(SkColorSetARGB(255, 255, 0, 0), SkIRect::MakeXYWH(0, 0, 4, 4));
  wide.erase(SkColorSetARGB(255, 0, 0, 255), SkIRect::MakeXYWH(4, 0, 4, 4));
  auto orientedPath = (dir / "oriented.jpg").string();
  writeAll(orientedPath,
           jpegWithExif(encodeJpeg(wide, 100), sampleExif(6, 8, 4)));
  auto oriented =
      run(orientedPath, 100, 100, cache, SkEncodedImageFormat::kPNG);
  CHECK(!oriented.failure.has_value());
  CHECK(oriented.result.orientation == 6);
  CHECK(oriented.result.originalWidth == 4 && oriented.result.originalHeight == 8);
  CHECK(oriented.result.outputWidth == 4 && oriented.result.outputHeight == 8);
  auto upright = decodeFile(oriented.result.path);
  CHECK(upright.width() == 4 && upright.height() == 8);
  // 90 CW: the stored left (red) becomes the top.
  SkColor top = upright.getColor(1, 1);
  SkColor bottom = upright.getColor(1, 6);
  CHECK(SkColorGetR(top) > 200 && SkColorGetB(top) < 40);
  CHECK(SkColorGetB(bottom) > 200 && SkColorGetR(bottom) < 40);

  // EXIF survives: orientation becomes 1, dimensions update, GPS and
  // MakerNote stay, thumbnail IFD is dropped.
  auto outBytes = readAll(oriented.result.path);
  auto span = ExifContainer::findExif(SkEncodedImageFormat::kPNG, outBytes.data(),
                                      outBytes.size());
  CHECK(span.has_value());
  auto parsed = span ? Exif::parse(span->data, span->size) : std::nullopt;
  CHECK(parsed.has_value());
  if (parsed) {
    CHECK(Exif::orientation(*parsed) == 1);
    CHECK(parsed->gps.has_value());
    const auto *maker = Exif::find(parsed->ifd0, 0x927C);
    CHECK(maker != nullptr);
    CHECK(maker && maker->value.size() == 4 && maker->value[0] == 'M');
    const auto *px = parsed->exif ? Exif::find(*parsed->exif, 0xA002) : nullptr;
    CHECK(px != nullptr);
    const auto *thumb = Exif::find(parsed->ifd0, 0x0201);
    CHECK(thumb == nullptr);
    const auto *imageWidth = Exif::find(parsed->ifd0, 0x0100);
    CHECK(imageWidth != nullptr);
  }

  // A copy of an image with no EXIF still gets pixel dimensions.
  auto plainPng = (dir / "plain.png").string();
  writeAll(plainPng, encodePng(solid(16, 8, 1, 2, 3)));
  auto plain = run(plainPng, 8, 8, cache);
  CHECK(!plain.failure.has_value());
  CHECK(plain.result.status == "resized");
  auto plainBytes = readAll(plain.result.path);
  auto plainSpan = ExifContainer::findExif(SkEncodedImageFormat::kPNG,
                                           plainBytes.data(), plainBytes.size());
  CHECK(plainSpan.has_value());
  auto plainExif =
      plainSpan ? Exif::parse(plainSpan->data, plainSpan->size) : std::nullopt;
  CHECK(plainExif.has_value());
  if (plainExif && plainExif->exif) {
    const auto *x = Exif::find(*plainExif->exif, 0xA002);
    const auto *y = Exif::find(*plainExif->exif, 0xA003);
    CHECK(x && y);
    CHECK(x && Exif::read32(x->value.data(), plainExif->bigEndian) ==
                   static_cast<uint32_t>(plain.result.outputWidth));
  }

  // Thousands of entries that share one large value must not multiply it.
  {
    std::vector<uint8_t> tiff = {'I', 'I', 42, 0, 8, 0, 0, 0};
    const uint32_t entries = 2000;
    const uint32_t valueSize = 40000;
    const uint32_t valueAt = 8 + 2 + entries * 12 + 4;
    auto put = [&](uint32_t v, int n) {
      for (int i = 0; i < n; i++) {
        tiff.push_back(static_cast<uint8_t>(v >> (8 * i)));
      }
    };
    put(entries, 2);
    for (uint32_t i = 0; i < entries; i++) {
      put(0x1000 + i, 2);
      put(7, 2);
      put(valueSize, 4);
      put(valueAt, 4);
    }
    put(0, 4);
    tiff.resize(valueAt + valueSize);
    auto bomb = Exif::parse(tiff.data(), tiff.size());
    CHECK(bomb.has_value());
    size_t total = 0;
    if (bomb) {
      for (const auto &entry : bomb->ifd0.entries) {
        total += entry.value.size();
      }
    }
    CHECK(total >= valueSize && total <= 4 * tiff.size());
  }

  // Errors
  auto missing = run((dir / "nope.jpg").string(), 10, 10, cache);
  CHECK(missing.failure && missing.failure->code == "FILE_NOT_FOUND");
  auto text = (dir / "note.txt").string();
  writeAll(text, std::vector<uint8_t>{'h', 'i'});
  auto badFormat = run(text, 10, 10, cache);
  CHECK(badFormat.failure && badFormat.failure->code == "UNSUPPORTED_FORMAT");
  auto truncated = (dir / "trunc.jpg").string();
  writeAll(truncated, std::vector<uint8_t>{0xFF, 0xD8, 0xFF, 0xD9});
  auto badDecode = run(truncated, 10, 10, cache);
  CHECK(badDecode.failure && badDecode.failure->code == "DECODE_FAILED");

  testValidateOptions();
  testOrientations(dir);
  testReducedDecode(dir);
  testSizeTarget(dir);

  // A cache path that is a file cannot be created as a directory.
  auto blocked = (dir / "not-a-dir").string();
  writeAll(blocked, std::vector<uint8_t>{1});
  auto writeFailed = run(src, 10, 10, blocked);
  CHECK(writeFailed.failure && writeFailed.failure->code == "WRITE_FAILED");

  if (gFailures != 0) {
    std::fprintf(stderr, "%d checks failed\n", gFailures);
    return 1;
  }
  std::printf("all host checks passed\n");
  return 0;
}
