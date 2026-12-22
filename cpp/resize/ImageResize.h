#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "include/codec/SkEncodedImageFormat.h"
#include "include/core/SkSize.h"

class SkCodec;

namespace skiaresize {

// The JavaScript ImageFormat enum repeats these numbers.
static_assert(static_cast<int>(SkEncodedImageFormat::kJPEG) == 3);
static_assert(static_cast<int>(SkEncodedImageFormat::kPNG) == 4);
static_assert(static_cast<int>(SkEncodedImageFormat::kWEBP) == 6);

// Options as the caller passed them: nullopt when omitted, NaN when the value
// is not a number. validateOptions turns them into ResizeOptions.
struct RawOptions {
  std::optional<double> maxWidth;
  std::optional<double> maxHeight;
  std::optional<double> format;
  std::optional<double> quality;
  std::optional<double> minBytes;
  std::optional<double> maxBytes;
  std::optional<double> minQuality;
  std::optional<double> maxQuality;
};

// Picks the quality from the size of the file it gives, EXIF included.
struct SizeTarget {
  // 0 for no lower bound: the highest quality that fits in maxBytes.
  int64_t minBytes = 0;
  int64_t maxBytes = 0;
  int minQuality = 20;
  int maxQuality = 100;
};

struct ResizeOptions {
  int64_t maxWidth = 0;
  int64_t maxHeight = 0;
  std::optional<SkEncodedImageFormat> format;
  // Not used when there is a sizeTarget.
  int quality = 90;
  std::optional<SizeTarget> sizeTarget;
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
  int64_t originalFileSize = 0;
  int64_t outputWidth = 0;
  int64_t outputHeight = 0;
  SkEncodedImageFormat outputFormat = SkEncodedImageFormat::kJPEG;
  int64_t outputFileSize = 0;
  // Of a JPEG or WebP copy. nullopt for PNG, and when nothing was written.
  std::optional<int> outputQuality;

  // The work done, for tests and measurements. Not passed to JavaScript.
  int decodes = 0;
  int encodes = 0;
  // The stored size the pixels were decoded at.
  int64_t decodedWidth = 0;
  int64_t decodedHeight = 0;
};

struct Outcome {
  std::optional<Failure> failure;
  ResizeResult result;
};

// Absolute path, or a file:// URI with its percent-escapes decoded.
// nullopt for a relative path, another scheme, a bad escape, or a NUL.
std::optional<std::string> resolvePath(const std::string &path);

// Fit an upright width x height inside maxWidth x maxHeight. Never upscales.
// Integer arithmetic: the free side is rounded down, and is at least 1.
std::pair<int64_t, int64_t> fitSize(int64_t width, int64_t height,
                                   int64_t maxWidth, int64_t maxHeight);

// The smallest size `codec` can decode at that still covers `target`, both in
// stored orientation. A JPEG can skip DCT coefficients, which takes less time
// and memory than decoding pixels only to drop them. Always the full size for
// the other formats.
SkISize reducedDecodeSize(const SkCodec &codec, SkISize target);

// The failure for options that are missing or of the wrong type.
Failure invalidOptions();

// Validate `raw` into `out`. On failure, sets `failure` and leaves `out` as is.
bool validateOptions(const RawOptions &raw, ResizeOptions &out,
                     Failure &failure);

// Read, resize or convert, and write a copy. callerPath is the path as the
// caller passed it: an unchanged result returns it unchanged. cacheDirectory
// is created when missing. Never modifies the original file. Does not throw.
Outcome resizeFile(const std::string &callerPath, const std::string &resolvedPath,
                   const ResizeOptions &options,
                   const std::string &cacheDirectory);

} // namespace skiaresize
