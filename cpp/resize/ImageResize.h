#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "include/codec/SkEncodedImageFormat.h"

namespace skiaresize {

// Same numeric values as SkEncodedImageFormat and react-native-skia's
// ImageFormat: JPEG = 3, PNG = 4, WEBP = 6.
enum class ImageFormat {
  JPEG = static_cast<int>(SkEncodedImageFormat::kJPEG),
  PNG = static_cast<int>(SkEncodedImageFormat::kPNG),
  WEBP = static_cast<int>(SkEncodedImageFormat::kWEBP),
};

struct ResizeOptions {
  int64_t maxWidth = 0;
  int64_t maxHeight = 0;
  std::optional<SkEncodedImageFormat> format;
  int quality = 90;
};

struct Failure {
  std::string code;
  std::string message;
};

struct ResizeResult {
  std::string status;
  std::string path;
  int64_t originalWidth = 0;
  int64_t originalHeight = 0;
  SkEncodedImageFormat originalFormat = SkEncodedImageFormat::kJPEG;
  int orientation = 1;
  int64_t fileSize = 0;
  int64_t outputWidth = 0;
  int64_t outputHeight = 0;
  SkEncodedImageFormat outputFormat = SkEncodedImageFormat::kJPEG;
};

struct Outcome {
  std::optional<Failure> failure;
  ResizeResult result;
};

// Absolute path, or a file:// URI with its percent-escapes decoded.
// nullopt for a relative path, another scheme, a bad escape, or a NUL.
std::optional<std::string> resolvePath(const std::string &path);

// Fit an upright width x height inside maxWidth x maxHeight. Never upscales.
// Integer arithmetic, matching the reference implementation.
std::pair<int64_t, int64_t> fitSize(int64_t width, int64_t height,
                                   int64_t maxWidth, int64_t maxHeight);

// Validate already-converted option numbers. format and quality are omitted
// when hasFormat / hasQuality are false.
bool validateOptions(double maxWidth, double maxHeight, bool hasFormat,
                     double format, bool hasQuality, double quality,
                     ResizeOptions &out, Failure &failure);

// Read, resize or convert, and write a copy. callerPath is the path as the
// caller passed it: an unchanged result returns it unchanged. cacheDirectory
// is created when missing. Never modifies the original file. Does not throw.
Outcome resizeFile(const std::string &callerPath, const std::string &resolvedPath,
                   const ResizeOptions &options,
                   const std::string &cacheDirectory);

const char *formatName(SkEncodedImageFormat format);

} // namespace skiaresize
