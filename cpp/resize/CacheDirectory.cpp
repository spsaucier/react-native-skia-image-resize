#include "CacheDirectory.h"

#include <mutex>
#include <string>

#if defined(__ANDROID__)
#include <jni.h>
#endif

namespace skiaresize {
namespace {

std::mutex &mutex() {
  static std::mutex *const value = new std::mutex;
  return *value;
}

std::string &slot() {
  static std::string *const value = new std::string;
  return *value;
}

} // namespace

void setCacheDirectory(const std::string &directory) {
  std::lock_guard<std::mutex> lock(mutex());
  slot() = directory;
}

std::string cacheDirectory() {
  std::lock_guard<std::mutex> lock(mutex());
  return slot();
}

std::string ensurePlatformCacheDirectory() {
  return cacheDirectory();
}

} // namespace skiaresize

#if defined(__ANDROID__)
// Called from SkiaImageResizePackage after React Native has loaded native
// libraries. The path comes from Context.getCacheDir(), a public API.
extern "C" JNIEXPORT void JNICALL
Java_com_skiaimageresize_SkiaImageResizeCache_nativeSetCacheDirectory(
    JNIEnv *env, jclass, jstring path) {
  if (path == nullptr) {
    return;
  }
  const char *chars = env->GetStringUTFChars(path, nullptr);
  if (chars == nullptr) {
    return;
  }
  skiaresize::setCacheDirectory(chars);
  env->ReleaseStringUTFChars(path, chars);
}
#endif
