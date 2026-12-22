#pragma once

#include <SkiaImageResizeSpecJSI.h>

#include <memory>

namespace facebook::react {

class SkiaImageResizeImpl
    : public NativeSkiaImageResizeCxxSpec<SkiaImageResizeImpl> {
public:
  SkiaImageResizeImpl(std::shared_ptr<CallInvoker> jsInvoker);

  jsi::Value resizeFile(jsi::Runtime &rt, jsi::String path, jsi::Object options);
};

} // namespace facebook::react
