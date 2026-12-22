#include "SkiaImageResizeImpl.h"

#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include <ReactCommon/CallInvoker.h>
#include <jsi/jsi.h>
#include <react/bridging/LongLivedObject.h>

#include "resize/CacheDirectory.h"
#include "resize/ImageResize.h"
#include "resize/Worker.h"

namespace facebook::react {
namespace {

using skiaresize::Failure;
using skiaresize::Outcome;
using skiaresize::ResizeOptions;

Failure invalidOptions() {
  return {"INVALID_OPTIONS",
          "resizeFile: options must be an object with integer maxWidth "
          "and maxHeight >= 1, an optional format (ImageFormat.JPEG, PNG "
          "or WEBP) and an optional integer quality from 1 to 100"};
}

// Holds the promise callbacks until the worker finishes. The runtime's
// LongLivedObjectCollection owns it, and drops it when the runtime is torn
// down. Everything else keeps a weak_ptr: jsi values must be used and destroyed
// on the JS thread, while their runtime is alive. settle() and reject() run on
// the JS thread only, called through a shared_ptr that outlives the call.
class PendingResize : public LongLivedObject {
public:
  PendingResize(jsi::Runtime &runtime, jsi::Function resolve,
                jsi::Function reject)
      : LongLivedObject(runtime), resolve_(std::move(resolve)),
        reject_(std::move(reject)) {}

  void settle(jsi::Runtime &rt, const Outcome &outcome) {
    if (outcome.failure.has_value()) {
      reject(rt, *outcome.failure);
      return;
    }
    allowRelease();
    resolve_.call(rt, resultObject(rt, outcome));
  }

  void reject(jsi::Runtime &rt, const Failure &failure) {
    allowRelease();
    auto error =
        rt.global()
            .getPropertyAsFunction(rt, "Error")
            .callAsConstructor(
                rt, jsi::String::createFromUtf8(rt, failure.message))
            .asObject(rt);
    error.setProperty(rt, "code",
                      jsi::String::createFromUtf8(rt, failure.code));
    reject_.call(rt, std::move(error));
  }

private:
  static jsi::Object resultObject(jsi::Runtime &rt, const Outcome &outcome) {
    const auto &result = outcome.result;
    jsi::Object original(rt);
    original.setProperty(rt, "width",
                         static_cast<double>(result.originalWidth));
    original.setProperty(rt, "height",
                         static_cast<double>(result.originalHeight));
    original.setProperty(rt, "format",
                         static_cast<int>(result.originalFormat));
    original.setProperty(rt, "orientation", result.orientation);
    original.setProperty(rt, "fileSize",
                         static_cast<double>(result.fileSize));

    jsi::Object output(rt);
    output.setProperty(rt, "width", static_cast<double>(result.outputWidth));
    output.setProperty(rt, "height",
                       static_cast<double>(result.outputHeight));
    output.setProperty(rt, "format", static_cast<int>(result.outputFormat));

    jsi::Object value(rt);
    value.setProperty(rt, "status",
                      jsi::String::createFromUtf8(rt, result.status));
    value.setProperty(rt, "path",
                      jsi::String::createFromUtf8(rt, result.path));
    value.setProperty(rt, "original", std::move(original));
    value.setProperty(rt, "output", std::move(output));
    return value;
  }

  jsi::Function resolve_;
  jsi::Function reject_;
};

// Reads one option. undefined means omitted. Anything that is not a number
// is reported as NaN so validation rejects it.
void readOptionalNumber(jsi::Runtime &rt, const jsi::Object &options,
                        const char *name, bool &present, double &value) {
  auto property = options.getProperty(rt, name);
  if (property.isUndefined()) {
    present = false;
    return;
  }
  present = true;
  value = property.isNumber() ? property.asNumber() : NAN;
}

} // namespace

SkiaImageResizeImpl::SkiaImageResizeImpl(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeSkiaImageResizeCxxSpec(std::move(jsInvoker)) {}

jsi::Value SkiaImageResizeImpl::resizeFile(jsi::Runtime &rt, jsi::String path,
                                           jsi::Object options) {
  std::string callerPath;
  std::string resolvedPath;
  ResizeOptions request;
  Failure failure;
  bool parsed = false;

  try {
    callerPath = path.utf8(rt);
    auto resolved = skiaresize::resolvePath(callerPath);
    if (!resolved.has_value()) {
      failure = {"INVALID_PATH",
                 "resizeFile: path must be an absolute path or a file:// URI"};
    } else {
      resolvedPath = std::move(*resolved);
      bool hasWidth = false;
      bool hasHeight = false;
      bool hasFormat = false;
      bool hasQuality = false;
      double maxWidth = 0;
      double maxHeight = 0;
      double format = 0;
      double quality = 0;
      readOptionalNumber(rt, options, "maxWidth", hasWidth, maxWidth);
      readOptionalNumber(rt, options, "maxHeight", hasHeight, maxHeight);
      readOptionalNumber(rt, options, "format", hasFormat, format);
      readOptionalNumber(rt, options, "quality", hasQuality, quality);
      if (!hasWidth || !hasHeight) {
        failure = invalidOptions();
      } else {
        parsed = skiaresize::validateOptions(maxWidth, maxHeight, hasFormat,
                                             format, hasQuality, quality,
                                             request, failure);
      }
    }
  } catch (const jsi::JSIException &) {
    failure = invalidOptions();
    parsed = false;
  }

  auto invoker = jsInvoker_;
  auto executor = jsi::Function::createFromHostFunction(
      rt, jsi::PropNameID::forAscii(rt, "executor"), 2,
      [parsed, failure, callerPath, resolvedPath, request, invoker](
          jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args,
          size_t count) -> jsi::Value {
        if (count < 2 || !args[0].isObject() ||
            !args[0].asObject(rt).isFunction(rt) || !args[1].isObject() ||
            !args[1].asObject(rt).isFunction(rt)) {
          return jsi::Value::undefined();
        }
        auto pending = std::make_shared<PendingResize>(
            rt, args[0].asObject(rt).asFunction(rt),
            args[1].asObject(rt).asFunction(rt));
        LongLivedObjectCollection::get(rt).add(pending);

        if (!parsed) {
          pending->reject(rt, failure);
          return jsi::Value::undefined();
        }

        std::weak_ptr<PendingResize> weakPending = pending;
        skiaresize::Worker::instance().post([weakPending, invoker, callerPath,
                                             resolvedPath, request]() {
          // The runtime went away while the job was queued: nobody is left to
          // use the copy.
          if (weakPending.expired()) {
            return;
          }
          auto outcome =
              skiaresize::resizeFile(callerPath, resolvedPath, request,
                                     skiaresize::cacheDirectory());
          invoker->invokeAsync([weakPending, outcome = std::move(outcome)](
                                   jsi::Runtime &rt) {
            if (auto pending = weakPending.lock()) {
              pending->settle(rt, outcome);
            }
          });
        });
        return jsi::Value::undefined();
      });

  return rt.global()
      .getPropertyAsFunction(rt, "Promise")
      .callAsConstructor(rt, executor);
}

} // namespace facebook::react
