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

Outcome fail(const char *code, std::string message) {
  Outcome outcome;
  outcome.failure = Failure{code, std::move(message)};
  return outcome;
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
  outcome.result.fileSize = static_cast<int64_t>(data->size());

  stage = "UNSUPPORTED_FORMAT";
  auto format = ExifContainer::sniff(bytes, data->size());
  if (!format.has_value()) {
    return fail("UNSUPPORTED_FORMAT",
                "resizeFile: not a JPEG, PNG or WebP file");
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
  auto outputFormat = request.format.value_or(*format);

  outcome.result.originalWidth = width;
  outcome.result.originalHeight = height;
  outcome.result.originalFormat = *format;
  outcome.result.orientation = orientation;
  outcome.result.outputWidth = outputWidth;
  outcome.result.outputHeight = outputHeight;
  outcome.result.outputFormat = outputFormat;
  bool resized = outputWidth != width || outputHeight != height;
  if (!resized && outputFormat == *format) {
    outcome.result.status = "unchanged";
    outcome.result.path = callerPath;
    return outcome;
  }
  outcome.result.status = resized ? "resized" : "converted";

  auto decodedInfo =
      codec->getInfo()
          .makeColorType(kN32_SkColorType)
          .makeAlphaType(codec->getInfo().isOpaque() ? kOpaque_SkAlphaType
                                                    : kPremul_SkAlphaType);
  SkBitmap decoded;
  if (!decoded.tryAllocPixels(decodedInfo)) {
    return fail("DECODE_FAILED", "resizeFile: not enough memory to decode");
  }
  if (codec->getPixels(decoded.pixmap()) != SkCodec::kSuccess) {
    return fail("DECODE_FAILED", "resizeFile: could not decode the image");
  }
  codec.reset();
  SkBitmap upright = decoded;
  if (origin != kTopLeft_SkEncodedOrigin) {
    auto uprightInfo = SkEncodedOriginSwapsWidthHeight(origin)
                           ? SkPixmapUtils::SwapWidthHeight(decodedInfo)
                           : decodedInfo;
    upright = SkBitmap();
    if (!upright.tryAllocPixels(uprightInfo) ||
        !SkPixmapUtils::Orient(upright.pixmap(), decoded.pixmap(), origin)) {
      return fail("DECODE_FAILED", "resizeFile: could not orient the image");
    }
    decoded.reset();
  }
  stage = "ENCODE_FAILED";
  SkBitmap scaled = upright;
  if (resized) {
    scaled = SkBitmap();
    if (!scaled.tryAllocPixels(upright.info().makeWH(
            static_cast<int>(outputWidth), static_cast<int>(outputHeight))) ||
        !upright.pixmap().scalePixels(
            scaled.pixmap(),
            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear))) {
      return fail("ENCODE_FAILED", "resizeFile: could not scale the image");
    }
  }

  auto encoded = encode(scaled.pixmap(), outputFormat, request.quality);
  if (encoded == nullptr) {
    return fail("ENCODE_FAILED", "resizeFile: could not encode the image");
  }
  auto tiff = Exif::rewriteForCopy(exif, static_cast<uint32_t>(outputWidth),
                                   static_cast<uint32_t>(outputHeight));
  auto file = ExifContainer::embedExif(
      outputFormat, static_cast<const uint8_t *>(encoded->data()),
      encoded->size(), tiff, static_cast<uint32_t>(outputWidth),
      static_cast<uint32_t>(outputHeight));
  if (!file.has_value()) {
    return fail("ENCODE_FAILED",
                "resizeFile: could not add the EXIF metadata to the copy");
  }

  stage = "WRITE_FAILED";
  std::string error;
  auto written =
      writeUniqueFile(cacheDirectory, extension(outputFormat), *file, error);
  if (!written.has_value()) {
    return fail("WRITE_FAILED", "resizeFile: " + error);
  }
  outcome.result.path = std::move(*written);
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

bool validateOptions(double maxWidth, double maxHeight, bool hasFormat,
                     double format, bool hasQuality, double quality,
                     ResizeOptions &out, Failure &failure) {
  failure = {"INVALID_OPTIONS",
             "resizeFile: options must be an object with integer maxWidth "
             "and maxHeight >= 1, an optional format (ImageFormat.JPEG, PNG "
             "or WEBP) and an optional integer quality from 1 to 100"};
  constexpr double kMaxInteger = 9007199254740991.0;
  if (!integerIn(maxWidth, 1, kMaxInteger, out.maxWidth) ||
      !integerIn(maxHeight, 1, kMaxInteger, out.maxHeight)) {
    return false;
  }
  if (hasFormat) {
    int64_t value = 0;
    if (!integerIn(format, 0, 255, value)) {
      return false;
    }
    auto encoded = static_cast<SkEncodedImageFormat>(value);
    if (encoded != SkEncodedImageFormat::kJPEG &&
        encoded != SkEncodedImageFormat::kPNG &&
        encoded != SkEncodedImageFormat::kWEBP) {
      return false;
    }
    out.format = encoded;
  }
  if (hasQuality) {
    int64_t value = 0;
    if (!integerIn(quality, 1, 100, value)) {
      return false;
    }
    out.quality = static_cast<int>(value);
  }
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

const char *formatName(SkEncodedImageFormat format) {
  switch (format) {
  case SkEncodedImageFormat::kJPEG:
    return "jpeg";
  case SkEncodedImageFormat::kPNG:
    return "png";
  case SkEncodedImageFormat::kWEBP:
    return "webp";
  default:
    return "unknown";
  }
}

} // namespace skiaresize
