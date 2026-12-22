#import <Foundation/Foundation.h>
#import "SkiaImageResizeImpl.h"
#import <ReactCommon/CxxTurboModuleUtils.h>

#include "resize/CacheDirectory.h"

@interface SkiaImageResizeOnLoad : NSObject
@end

@implementation SkiaImageResizeOnLoad

using namespace facebook::react;

+ (void)load
{
  NSArray<NSString *> *caches = NSSearchPathForDirectoriesInDomains(
      NSCachesDirectory, NSUserDomainMask, YES);
  NSString *cachesDirectory = caches.firstObject;
  if (cachesDirectory != nil) {
    NSString *directory =
        [cachesDirectory stringByAppendingPathComponent:@"skia-image-resize"];
    skiaresize::setCacheDirectory(std::string(directory.UTF8String));
  }

  registerCxxModuleToGlobalModuleMap(
    std::string(SkiaImageResizeImpl::kModuleName),
    [](std::shared_ptr<CallInvoker> jsInvoker) {
      return std::make_shared<SkiaImageResizeImpl>(jsInvoker);
    }
  );
}

@end
