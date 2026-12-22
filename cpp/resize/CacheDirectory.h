#pragma once

#include <string>

namespace skiaresize {

// The directory copies are written to, which may not exist yet. Empty until
// the platform sets it: iOS when the module loads, Android from Java, using
// Context.getCacheDir(). Both functions are safe to call from any thread.
void setCacheDirectory(const std::string &directory);
std::string cacheDirectory();

} // namespace skiaresize
