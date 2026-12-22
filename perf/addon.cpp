// Node-API harness around the package's own C++ core, for host measurements.
//
// resizeSync runs skiaresize::resizeFile on the calling (JavaScript) thread.
// resizeAsync posts the same call to skiaresize::Worker and settles a promise
// back on the JavaScript thread, the way cpp/SkiaImageResizeImpl.cpp does with
// JSI. The rest (parallel, stages, encodeJpeg) exists only for measuring.
#include <node_api.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ImageResize.h"
#include "Worker.h"

#include "include/codec/SkCodec.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkData.h"
#include "include/core/SkMilestone.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkStream.h"
#include "include/encode/SkJpegEncoder.h"

namespace {

using Clock = std::chrono::steady_clock;

void check(napi_status status, const char *what) {
  if (status != napi_ok) {
    std::fprintf(stderr, "Node-API call failed: %s\n", what);
    std::abort();
  }
}
#define NAPI(call) check((call), #call)

double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}

// Same clock as process.hrtime.bigint() on Linux (CLOCK_MONOTONIC).
uint64_t nowNs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          Clock::now().time_since_epoch())
          .count());
}

std::string str(napi_env env, napi_value value) {
  size_t size = 0;
  NAPI(napi_get_value_string_utf8(env, value, nullptr, 0, &size));
  std::string out(size, '\0');
  NAPI(napi_get_value_string_utf8(env, value, out.data(), size + 1, &size));
  return out;
}

double num(napi_env env, napi_value value) {
  double out = 0;
  NAPI(napi_get_value_double(env, value, &out));
  return out;
}

// nullopt when the property is undefined.
std::optional<double> numProp(napi_env env, napi_value object,
                              const char *name) {
  napi_value value;
  NAPI(napi_get_named_property(env, object, name, &value));
  napi_valuetype type;
  NAPI(napi_typeof(env, value, &type));
  if (type == napi_undefined) {
    return std::nullopt;
  }
  return num(env, value);
}

void set(napi_env env, napi_value object, const char *name, double number) {
  napi_value value;
  NAPI(napi_create_double(env, number, &value));
  NAPI(napi_set_named_property(env, object, name, value));
}

void set(napi_env env, napi_value object, const char *name,
         const std::string &text) {
  napi_value value;
  NAPI(napi_create_string_utf8(env, text.data(), text.size(), &value));
  NAPI(napi_set_named_property(env, object, name, value));
}

struct Request {
  std::string path;
  std::string cacheDirectory;
  skiaresize::ResizeOptions options;
};

// (path, options, cacheDirectory), with the options of the package.
Request readRequest(napi_env env, napi_callback_info info) {
  size_t count = 3;
  napi_value args[3];
  NAPI(napi_get_cb_info(env, info, &count, args, nullptr, nullptr));
  Request request;
  request.path = str(env, args[0]);
  request.cacheDirectory = str(env, args[2]);
  skiaresize::RawOptions raw;
  raw.maxWidth = numProp(env, args[1], "maxWidth");
  raw.maxHeight = numProp(env, args[1], "maxHeight");
  raw.format = numProp(env, args[1], "format");
  raw.quality = numProp(env, args[1], "quality");
  raw.minBytes = numProp(env, args[1], "minBytes");
  raw.maxBytes = numProp(env, args[1], "maxBytes");
  raw.minQuality = numProp(env, args[1], "minQuality");
  raw.maxQuality = numProp(env, args[1], "maxQuality");
  skiaresize::Failure failure;
  if (!skiaresize::validateOptions(raw, request.options, failure)) {
    std::fprintf(stderr, "%s\n", failure.message.c_str());
    std::abort();
  }
  return request;
}

skiaresize::Outcome run(const Request &request) {
  auto resolved = skiaresize::resolvePath(request.path);
  auto outcome = skiaresize::resizeFile(request.path, *resolved,
                                        request.options, request.cacheDirectory);
  if (outcome.failure.has_value()) {
    std::fprintf(stderr, "%s\n", outcome.failure->message.c_str());
    std::abort();
  }
  return outcome;
}

napi_value resultObject(napi_env env, const skiaresize::ResizeResult &result) {
  napi_value original, output, work, value;
  NAPI(napi_create_object(env, &original));
  set(env, original, "width", static_cast<double>(result.originalWidth));
  set(env, original, "height", static_cast<double>(result.originalHeight));
  set(env, original, "format", static_cast<double>(result.originalFormat));
  set(env, original, "orientation", static_cast<double>(result.orientation));
  set(env, original, "fileSize", static_cast<double>(result.originalFileSize));
  NAPI(napi_create_object(env, &output));
  set(env, output, "width", static_cast<double>(result.outputWidth));
  set(env, output, "height", static_cast<double>(result.outputHeight));
  set(env, output, "format", static_cast<double>(result.outputFormat));
  set(env, output, "fileSize", static_cast<double>(result.outputFileSize));
  if (result.outputQuality.has_value()) {
    set(env, output, "quality", static_cast<double>(*result.outputQuality));
  }
  // For measuring only: the package does not return this.
  NAPI(napi_create_object(env, &work));
  set(env, work, "decodes", static_cast<double>(result.decodes));
  set(env, work, "encodes", static_cast<double>(result.encodes));
  set(env, work, "decodedWidth", static_cast<double>(result.decodedWidth));
  set(env, work, "decodedHeight", static_cast<double>(result.decodedHeight));
  NAPI(napi_create_object(env, &value));
  set(env, value, "status", result.status);
  set(env, value, "path", result.path);
  NAPI(napi_set_named_property(env, value, "original", original));
  NAPI(napi_set_named_property(env, value, "output", output));
  NAPI(napi_set_named_property(env, value, "work", work));
  return value;
}

napi_value resizeSync(napi_env env, napi_callback_info info) {
  return resultObject(env, run(readRequest(env, info)).result);
}

struct Pending {
  napi_deferred deferred = nullptr;
  napi_threadsafe_function settle = nullptr;
  skiaresize::Outcome outcome;
};

// Runs on the JavaScript thread.
void settle(napi_env env, napi_value, void *, void *data) {
  std::unique_ptr<Pending> pending(static_cast<Pending *>(data));
  uint64_t start = nowNs();
  napi_value value = resultObject(env, pending->outcome.result);
  napi_value startValue;
  NAPI(napi_create_bigint_uint64(env, start, &startValue));
  NAPI(napi_set_named_property(env, value, "settleStart", startValue));
  NAPI(napi_resolve_deferred(env, pending->deferred, value));
  NAPI(napi_release_threadsafe_function(pending->settle, napi_tsfn_release));
}

Pending *makePending(napi_env env, napi_value *promise) {
  auto *pending = new Pending;
  NAPI(napi_create_promise(env, &pending->deferred, promise));
  napi_value name;
  NAPI(napi_create_string_utf8(env, "settle", NAPI_AUTO_LENGTH, &name));
  NAPI(napi_create_threadsafe_function(env, nullptr, nullptr, name, 0, 1,
                                       nullptr, nullptr, nullptr, settle,
                                       &pending->settle));
  return pending;
}

napi_value resizeAsync(napi_env env, napi_callback_info info) {
  Request request = readRequest(env, info);
  napi_value promise;
  Pending *pending = makePending(env, &promise);
  skiaresize::Worker::instance().post([request = std::move(request), pending] {
    pending->outcome = run(request);
    NAPI(napi_call_threadsafe_function(pending->settle, pending,
                                       napi_tsfn_blocking));
  });
  return promise;
}

// Not something the package offers: one thread per call, to compare the
// package's serial worker with running resizes side by side.
napi_value resizeOwnThread(napi_env env, napi_callback_info info) {
  Request request = readRequest(env, info);
  napi_value promise;
  Pending *pending = makePending(env, &promise);
  std::thread([request = std::move(request), pending] {
    pending->outcome = run(request);
    NAPI(napi_call_threadsafe_function(pending->settle, pending,
                                       napi_tsfn_blocking));
  }).detach();
  return promise;
}

// Repeats the Skia calls ImageResize.cpp makes for an upright JPEG, timing
// each. EXIF handling and the output file write are not included.
napi_value stages(napi_env env, napi_callback_info info) {
  Request request = readRequest(env, info);
  napi_value out;
  NAPI(napi_create_object(env, &out));

  auto start = Clock::now();
  auto data = SkData::MakeFromFileName(request.path.c_str());
  auto copy = SkData::MakeWithCopy(data->data(), data->size());
  set(env, out, "read", msSince(start));

  start = Clock::now();
  SkCodec::Result status = SkCodec::kSuccess;
  auto codec = SkJpegDecoder::Decode(copy, &status);
  auto stored = codec->dimensions();
  auto [width, height] =
      skiaresize::fitSize(stored.width(), stored.height(),
                          request.options.maxWidth, request.options.maxHeight);
  auto target =
      SkISize::Make(static_cast<int>(width), static_cast<int>(height));
  auto decodedInfo =
      codec->getInfo()
          .makeColorType(kN32_SkColorType)
          .makeAlphaType(kOpaque_SkAlphaType)
          .makeDimensions(skiaresize::reducedDecodeSize(*codec, target));
  SkBitmap decoded;
  decoded.allocPixels(decodedInfo);
  if (codec->getPixels(decoded.pixmap()) != SkCodec::kSuccess) {
    std::abort();
  }
  set(env, out, "decode", msSince(start));

  start = Clock::now();
  SkBitmap scaled;
  scaled.allocPixels(decodedInfo.makeDimensions(target));
  if (!decoded.pixmap().scalePixels(
          scaled.pixmap(),
          SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear))) {
    std::abort();
  }
  set(env, out, "scale", msSince(start));

  start = Clock::now();
  SkJpegEncoder::Options options;
  options.fQuality = request.options.quality;
  auto encoded = SkJpegEncoder::Encode(scaled.pixmap(), options);
  set(env, out, "encode", msSince(start));

  set(env, out, "inputBytes", static_cast<double>(copy->size()));
  set(env, out, "decodedBytes", static_cast<double>(decoded.computeByteSize()));
  set(env, out, "scaledBytes", static_cast<double>(scaled.computeByteSize()));
  set(env, out, "encodedBytes", static_cast<double>(encoded->size()));
  return out;
}

// (rgba, width, height, quality, path)
napi_value encodeJpeg(napi_env env, napi_callback_info info) {
  size_t count = 5;
  napi_value args[5];
  NAPI(napi_get_cb_info(env, info, &count, args, nullptr, nullptr));
  void *pixels = nullptr;
  size_t size = 0;
  NAPI(napi_get_typedarray_info(env, args[0], nullptr, &size, &pixels, nullptr,
                                nullptr));
  int width = static_cast<int>(num(env, args[1]));
  int height = static_cast<int>(num(env, args[2]));
  SkPixmap pixmap(SkImageInfo::Make(width, height, kRGBA_8888_SkColorType,
                                    kOpaque_SkAlphaType),
                  pixels, static_cast<size_t>(width) * 4);
  SkJpegEncoder::Options options;
  options.fQuality = static_cast<int>(num(env, args[3]));
  auto encoded = SkJpegEncoder::Encode(pixmap, options);
  SkFILEWStream stream(str(env, args[4]).c_str());
  if (encoded == nullptr || !stream.write(encoded->data(), encoded->size())) {
    std::abort();
  }
  return nullptr;
}

napi_value init(napi_env env, napi_value exports) {
  const std::pair<const char *, napi_callback> functions[] = {
      {"resizeSync", resizeSync},
      {"resizeAsync", resizeAsync},
      {"resizeOwnThread", resizeOwnThread},
      {"stages", stages},
      {"encodeJpeg", encodeJpeg},
  };
  for (const auto &[name, callback] : functions) {
    napi_value function;
    NAPI(napi_create_function(env, name, NAPI_AUTO_LENGTH, callback, nullptr,
                              &function));
    NAPI(napi_set_named_property(env, exports, name, function));
  }
  set(env, exports, "skiaMilestone", SK_MILESTONE);
  set(env, exports, "compiler", std::string(__VERSION__));
  return exports;
}

} // namespace

NAPI_MODULE(skia_image_resize_perf, init)
