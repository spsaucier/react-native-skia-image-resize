// Host tests for the resize and EXIF core. Built against a Linux Skia.
#include "ImageResize.h"
#include "Exif.h"
#include "ExifContainer.h"

#include "include/codec/SkCodec.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPngDecoder.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkData.h"
#include "include/encode/SkJpegEncoder.h"
#include "include/encode/SkPngEncoder.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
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

  skiaresize::ResizeOptions options;
  skiaresize::Failure failure;
  CHECK(!skiaresize::validateOptions(0, 10, false, 0, false, 0, options, failure));
  CHECK(failure.code == "INVALID_OPTIONS");
  CHECK(!skiaresize::validateOptions(10, 10, true, 1, false, 0, options, failure));
  CHECK(skiaresize::validateOptions(10, 10, true, 3, true, 80, options, failure));
  CHECK(options.quality == 80);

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
