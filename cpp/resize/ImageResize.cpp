#include "ImageResize.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "Exif.h"
#include "ExifContainer.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdocumentation"

#include "include/codec/SkCodec.h"
#include "include/codec/SkEncodedOrigin.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPixmapUtils.h"
#include "include/codec/SkPngDecoder.h"
#include "include/codec/SkWebpDecoder.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkData.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkSize.h"
#include "include/encode/SkJpegEncoder.h"
#include "include/encode/SkPngEncoder.h"
#include "include/encode/SkWebpEncoder.h"

#pragma clang diagnostic pop

namespace skiaresize {
namespace {

int hexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool integerIn(double number, double min, double max, int64_t &out) {
  if (!std::isfinite(number) || std::floor(number) != number || number < min ||
      number > max) {
    return false;
  }
  out = static_cast<int64_t>(number);
  return true;
}

bool qualityIn(double number, int &out) {
  int64_t value = 0;
  if (!integerIn(number, 1, 100, value)) {
    return false;
  }
  out = static_cast<int>(value);
  return true;
}

Failure invalidSizeTarget() {
  return {"INVALID_OPTIONS",
          "resizeFile: maxBytes must be an integer >= 1, for a JPEG or WebP "
          "copy and without quality; minBytes (an integer from 0 to maxBytes), "
          "minQuality and maxQuality (integers from 1 to 100, 20 and 100 by "
          "default, minQuality <= maxQuality) need maxBytes"};
}

Outcome fail(Failure failure) {
  Outcome outcome;
  outcome.failure = std::move(failure);
  return outcome;
}

Outcome fail(const char *code, std::string message) {
  return fail(Failure{code, std::move(message)});
}

sk_sp<SkData> readFile(const std::string &path) {
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return nullptr;
  }
  struct stat info {};
  if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
    close(fd);
    return nullptr;
  }
  auto size = static_cast<size_t>(info.st_size);
  auto data = SkData::MakeUninitialized(size);
  auto *buffer = static_cast<uint8_t *>(data->writable_data());
  size_t done = 0;
  while (done < size) {
    ssize_t n = read(fd, buffer + done, size - done);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    done += static_cast<size_t>(n);
  }
  close(fd);
  return done == size ? data : SkData::MakeWithCopy(buffer, done);
}

std::unique_ptr<SkCodec> makeCodec(SkEncodedImageFormat format,
                                   sk_sp<SkData> data) {
  SkCodec::Result result = SkCodec::kSuccess;
  switch (format) {
  case SkEncodedImageFormat::kJPEG:
    return SkJpegDecoder::Decode(std::move(data), &result);
  case SkEncodedImageFormat::kPNG:
    return SkPngDecoder::Decode(std::move(data), &result);
  case SkEncodedImageFormat::kWEBP:
    return SkWebpDecoder::Decode(std::move(data), &result);
  default:
    return nullptr;
  }
}

sk_sp<SkData> encode(const SkPixmap &pixmap, SkEncodedImageFormat format,
                     int quality) {
  switch (format) {
  case SkEncodedImageFormat::kJPEG: {
    SkJpegEncoder::Options options;
    options.fQuality = quality;
    return SkJpegEncoder::Encode(pixmap, options);
  }
  case SkEncodedImageFormat::kWEBP: {
    SkWebpEncoder::Options options;
    options.fCompression = SkWebpEncoder::Compression::kLossy;
    options.fQuality = static_cast<float>(quality);
    return SkWebpEncoder::Encode(pixmap, options);
  }
  case SkEncodedImageFormat::kPNG:
    return SkPngEncoder::Encode(pixmap, SkPngEncoder::Options());
  default:
    return nullptr;
  }
}

const char *extension(SkEncodedImageFormat format) {
  switch (format) {
  case SkEncodedImageFormat::kJPEG:
    return ".jpg";
  case SkEncodedImageFormat::kWEBP:
    return ".webp";
  default:
    return ".png";
  }
}

std::optional<std::string> writeUniqueFile(const std::string &directory,
                                           const char *extension,
                                           const std::vector<uint8_t> &contents,
                                           std::string &error) {
  if (directory.empty()) {
    error = "this platform has no cache directory";
    return std::nullopt;
  }
  std::error_code code;
  static_cast<void>(std::filesystem::create_directories(directory, code));
  if (!std::filesystem::is_directory(directory, code)) {
    error = "could not create the directory " + directory;
    return std::nullopt;
  }
  std::string prefix = directory;
  if (prefix.back() != '/') {
    prefix.push_back('/');
  }
  static std::atomic<uint64_t> counter{0};
  auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                 std::chrono::system_clock::now().time_since_epoch())
                 .count();
  for (int attempt = 0; attempt < 100; attempt++) {
    auto path = prefix + "resized-" + std::to_string(now) + "-" +
                std::to_string(getpid()) + "-" +
                std::to_string(counter.fetch_add(1)) + extension;
    int fd =
        open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) {
      if (errno == EEXIST) {
        continue;
      }
      error = "could not create a file in " + directory;
      return std::nullopt;
    }
    size_t done = 0;
    while (done < contents.size()) {
      ssize_t n = write(fd, contents.data() + done, contents.size() - done);
      if (n < 0 && errno == EINTR) {
        continue;
      }
      if (n <= 0) {
        break;
      }
      done += static_cast<size_t>(n);
    }
    bool closed = close(fd) == 0;
    if (done != contents.size() || !closed) {
      unlink(path.c_str());
      error = "could not write " + path;
      return std::nullopt;
    }
    return path;
  }
  error = "could not find a free file name in " + directory;
  return std::nullopt;
}

// A finished copy: the exact bytes that go to disk, EXIF included.
struct Copy {
  int quality = 0;
  std::vector<uint8_t> file;
};

// Binary search over the quality for a copy in the target's size range.
// encodeCopy(quality) returns nullopt when encoding fails, which ends the
// search with nullopt. When no copy tried is in the range, the result is the
// one of the highest quality not above maxBytes, or else the one at minQuality.
template <typename EncodeCopy>
std::optional<Copy> searchQuality(const SizeTarget &target,
                                  EncodeCopy encodeCopy) {
  std::optional<Copy> best;
  int low = target.minQuality;
  int high = target.maxQuality;
  while (low <= high) {
    int quality = low + (high - low) / 2;
    std::optional<Copy> copy = encodeCopy(quality);
    if (!copy.has_value()) {
      return std::nullopt;
    }
    auto size = static_cast<int64_t>(copy->file.size());
    if (size > target.maxBytes) {
      high = quality - 1;
      // low never moved, so every quality tried was too large and best is
      // still empty. Keep this one: no smaller copy is allowed.
      if (quality == target.minQuality) {
        best = std::move(copy);
      }
      continue;
    }
    // low only goes up, so this quality is above that of any earlier best.
    best = std::move(copy);
    if (target.minBytes > 0 && size >= target.minBytes) {
      break;
    }
    low = quality + 1;
  }
  return best;
}

Outcome resize(const std::string &callerPath, const std::string &path,
               const ResizeOptions &request, const std::string &cacheDirectory,
               const char *&stage) {
  stage = "FILE_NOT_FOUND";
  struct stat info {};
  if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    return fail("FILE_NOT_FOUND", "resizeFile: no file at " + callerPath);
  }
  auto data = readFile(path);
  if (data == nullptr) {
    return fail("FILE_NOT_FOUND", "resizeFile: could not read " + callerPath);
  }
  const auto *bytes = static_cast<const uint8_t *>(data->data());

  Outcome outcome;
  outcome.result.originalFileSize = static_cast<int64_t>(data->size());

  stage = "UNSUPPORTED_FORMAT";
  auto format = ExifContainer::sniff(bytes, data->size());
  if (!format.has_value()) {
    return fail("UNSUPPORTED_FORMAT",
                "resizeFile: not a JPEG, PNG or WebP file");
  }
  auto outputFormat = request.format.value_or(*format);
  // validateOptions rejects format: PNG. This is a PNG input that keeps its
  // format.
  if (request.sizeTarget.has_value() &&
      outputFormat == SkEncodedImageFormat::kPNG) {
    return fail(invalidSizeTarget());
  }
  stage = "DECODE_FAILED";
  auto codec = makeCodec(*format, data);
  if (codec == nullptr) {
    return fail("DECODE_FAILED", "resizeFile: could not decode the image");
  }
  std::optional<Exif::Tiff> exif;
  if (auto span = ExifContainer::findExif(*format, bytes, data->size())) {
    exif = Exif::parse(span->data, span->size);
  }
  int orientation = exif.has_value() ? Exif::orientation(*exif) : 1;
  auto origin = static_cast<SkEncodedOrigin>(orientation);
  auto stored = codec->dimensions();
  int64_t width = stored.width();
  int64_t height = stored.height();
  if (SkEncodedOriginSwapsWidthHeight(origin)) {
    std::swap(width, height);
  }
  auto [outputWidth, outputHeight] =
      fitSize(width, height, request.maxWidth, request.maxHeight);

  outcome.result.originalWidth = width;
  outcome.result.originalHeight = height;
  outcome.result.originalFormat = *format;
  outcome.result.orientation = orientation;
  outcome.result.outputWidth = outputWidth;
  outcome.result.outputHeight = outputHeight;
  outcome.result.outputFormat = outputFormat;
  bool resized = outputWidth != width || outputHeight != height;
  bool small = !request.sizeTarget.has_value() ||
               outcome.result.originalFileSize <= request.sizeTarget->maxBytes;
  if (!resized && outputFormat == *format && small) {
    outcome.result.status = "unchanged";
    outcome.result.path = callerPath;
    outcome.result.outputFileSize = outcome.result.originalFileSize;
    return outcome;
  }
  outcome.result.status = resized ? "resized" : "converted";

  auto decodedInfo =
      codec->getInfo()
          .makeColorType(kN32_SkColorType)
          .makeAlphaType(codec->getInfo().isOpaque() ? kOpaque_SkAlphaType
                                                    : kPremul_SkAlphaType);
  // Decode and scale in stored orientation and orient last, so that the
  // rotation needs a second bitmap of the copy's size, not the original's.
  auto uprightSize = SkISize::Make(static_cast<int>(outputWidth),
                                   static_cast<int>(outputHeight));
  auto targetSize = SkEncodedOriginSwapsWidthHeight(origin)
                        ? SkISize::Make(uprightSize.height(), uprightSize.width())
                        : uprightSize;
  SkBitmap bitmap;
  auto decodeAt = [&](SkISize size) -> std::optional<Failure> {
    bitmap.reset();
    if (!bitmap.tryAllocPixels(decodedInfo.makeDimensions(size))) {
      return Failure{"DECODE_FAILED",
                     "resizeFile: not enough memory to decode"};
    }
    outcome.result.decodes++;
    if (codec->getPixels(bitmap.pixmap()) != SkCodec::kSuccess) {
      return Failure{"DECODE_FAILED", "resizeFile: could not decode the image"};
    }
    outcome.result.decodedWidth = size.width();
    outcome.result.decodedHeight = size.height();
    return std::nullopt;
  };
  auto decodeSize = reducedDecodeSize(*codec, targetSize);
  auto decodeFailure = decodeAt(decodeSize);
  if (decodeFailure.has_value() && decodeSize != stored) {
    decodeFailure = decodeAt(stored);
  }
  if (decodeFailure.has_value()) {
    return fail(std::move(*decodeFailure));
  }
  codec.reset();

  stage = "ENCODE_FAILED";
  if (bitmap.dimensions() != targetSize) {
    SkBitmap scaled;
    if (!scaled.tryAllocPixels(bitmap.info().makeDimensions(targetSize)) ||
        !bitmap.pixmap().scalePixels(
            scaled.pixmap(),
            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear))) {
      return fail("ENCODE_FAILED", "resizeFile: could not scale the image");
    }
    bitmap = std::move(scaled);
  }
  if (origin != kTopLeft_SkEncodedOrigin) {
    SkBitmap upright;
    if (!upright.tryAllocPixels(bitmap.info().makeDimensions(uprightSize)) ||
        !SkPixmapUtils::Orient(upright.pixmap(), bitmap.pixmap(), origin)) {
      return fail("DECODE_FAILED", "resizeFile: could not orient the image");
    }
    bitmap = std::move(upright);
  }

  auto copyWidth = static_cast<uint32_t>(uprightSize.width());
  auto copyHeight = static_cast<uint32_t>(uprightSize.height());
  auto tiff = Exif::rewriteForCopy(exif, copyWidth, copyHeight);
  std::string encodeError;
  auto encodeCopy = [&](int quality) -> std::optional<Copy> {
    outcome.result.encodes++;
    auto encoded = encode(bitmap.pixmap(), outputFormat, quality);
    if (encoded == nullptr) {
      encodeError = "resizeFile: could not encode the image";
      return std::nullopt;
    }
    auto file = ExifContainer::embedExif(
        outputFormat, static_cast<const uint8_t *>(encoded->data()),
        encoded->size(), tiff, copyWidth, copyHeight);
    if (!file.has_value()) {
      encodeError = "resizeFile: could not add the EXIF metadata to the copy";
      return std::nullopt;
    }
    return Copy{quality, std::move(*file)};
  };
  auto copy = request.sizeTarget.has_value()
                  ? searchQuality(*request.sizeTarget, encodeCopy)
                  : encodeCopy(request.quality);
  if (!copy.has_value()) {
    return fail("ENCODE_FAILED", encodeError);
  }

  stage = "WRITE_FAILED";
  std::string error;
  auto written = writeUniqueFile(cacheDirectory, extension(outputFormat),
                                 copy->file, error);
  if (!written.has_value()) {
    return fail("WRITE_FAILED", "resizeFile: " + error);
  }
  outcome.result.path = std::move(*written);
  outcome.result.outputFileSize = static_cast<int64_t>(copy->file.size());
  if (outputFormat != SkEncodedImageFormat::kPNG) {
    outcome.result.outputQuality = copy->quality;
  }
  return outcome;
}

} // namespace

std::optional<std::string> resolvePath(const std::string &path) {
  std::string resolved;
  if (path.compare(0, 5, "file:") == 0) {
    std::string rest = path.substr(5);
    if (rest.compare(0, 2, "//") == 0) {
      auto slash = rest.find('/', 2);
      if (slash == std::string::npos) {
        return std::nullopt;
      }
      auto authority = rest.substr(2, slash - 2);
      if (!authority.empty() && authority != "localhost") {
        return std::nullopt;
      }
      rest = rest.substr(slash);
    }
    rest = rest.substr(0, rest.find_first_of("?#"));
    for (size_t i = 0; i < rest.size(); i++) {
      if (rest[i] != '%') {
        resolved.push_back(rest[i]);
        continue;
      }
      int high = i + 2 < rest.size() ? hexValue(rest[i + 1]) : -1;
      int low = i + 2 < rest.size() ? hexValue(rest[i + 2]) : -1;
      if (high < 0 || low < 0) {
        return std::nullopt;
      }
      resolved.push_back(static_cast<char>(high * 16 + low));
      i += 2;
    }
  } else {
    resolved = path;
  }
  if (resolved.empty() || resolved[0] != '/' ||
      resolved.find('\0') != std::string::npos) {
    return std::nullopt;
  }
  return resolved;
}

std::pair<int64_t, int64_t> fitSize(int64_t width, int64_t height,
                                   int64_t maxWidth, int64_t maxHeight) {
  constexpr int64_t kMaxDimension = INT32_MAX;
  maxWidth = std::min(maxWidth, kMaxDimension);
  maxHeight = std::min(maxHeight, kMaxDimension);
  if (width <= maxWidth && height <= maxHeight) {
    return {width, height};
  }
  if (maxWidth * height <= maxHeight * width) {
    return {maxWidth, std::max<int64_t>(1, height * maxWidth / width)};
  }
  return {std::max<int64_t>(1, width * maxHeight / height), maxHeight};
}

SkISize reducedDecodeSize(const SkCodec &codec, SkISize target) {
  auto full = codec.dimensions();
  if (codec.getEncodedFormat() != SkEncodedImageFormat::kJPEG) {
    return full;
  }
  // The JPEG decoder scales by eighths. For any other scale it picks the
  // nearest eighth, which can be too small, so ask for each from the smallest.
  for (int eighths = 1; eighths < 8; eighths++) {
    auto size = codec.getScaledDimensions(static_cast<float>(eighths) / 8.0f);
    if (size.width() >= target.width() && size.height() >= target.height()) {
      return size;
    }
  }
  return full;
}

Failure invalidOptions() {
  return {"INVALID_OPTIONS",
          "resizeFile: options must be an object with integer maxWidth "
          "and maxHeight >= 1, an optional format (ImageFormat.JPEG, PNG "
          "or WEBP) and an optional integer quality from 1 to 100"};
}

bool validateOptions(const RawOptions &raw, ResizeOptions &out,
                     Failure &failure) {
  constexpr double kMaxInteger = 9007199254740991.0;
  ResizeOptions options;
  failure = invalidOptions();
  if (!raw.maxWidth.has_value() || !raw.maxHeight.has_value() ||
      !integerIn(*raw.maxWidth, 1, kMaxInteger, options.maxWidth) ||
      !integerIn(*raw.maxHeight, 1, kMaxInteger, options.maxHeight)) {
    return false;
  }
  if (raw.format.has_value()) {
    int64_t value = 0;
    if (!integerIn(*raw.format, 0, 255, value)) {
      return false;
    }
    auto format = static_cast<SkEncodedImageFormat>(value);
    if (format != SkEncodedImageFormat::kJPEG &&
        format != SkEncodedImageFormat::kPNG &&
        format != SkEncodedImageFormat::kWEBP) {
      return false;
    }
    options.format = format;
  }
  if (raw.quality.has_value() && !qualityIn(*raw.quality, options.quality)) {
    return false;
  }

  failure = invalidSizeTarget();
  if (raw.maxBytes.has_value()) {
    SizeTarget target;
    if (raw.quality.has_value() ||
        options.format == SkEncodedImageFormat::kPNG ||
        !integerIn(*raw.maxBytes, 1, kMaxInteger, target.maxBytes)) {
      return false;
    }
    if (raw.minBytes.has_value() &&
        !integerIn(*raw.minBytes, 0, *raw.maxBytes, target.minBytes)) {
      return false;
    }
    if (raw.minQuality.has_value() &&
        !qualityIn(*raw.minQuality, target.minQuality)) {
      return false;
    }
    if (raw.maxQuality.has_value() &&
        !qualityIn(*raw.maxQuality, target.maxQuality)) {
      return false;
    }
    if (target.minQuality > target.maxQuality) {
      return false;
    }
    options.sizeTarget = target;
  } else if (raw.minBytes.has_value() || raw.minQuality.has_value() ||
             raw.maxQuality.has_value()) {
    return false;
  }
  failure = {};
  out = options;
  return true;
}

Outcome resizeFile(const std::string &callerPath,
                   const std::string &resolvedPath, const ResizeOptions &options,
                   const std::string &cacheDirectory) {
  const char *stage = "DECODE_FAILED";
  try {
    return resize(callerPath, resolvedPath, options, cacheDirectory, stage);
  } catch (const std::exception &error) {
    return fail(stage, std::string("resizeFile: ") + error.what());
  } catch (...) {
    return fail(stage, "resizeFile: failed");
  }
}

} // namespace skiaresize
