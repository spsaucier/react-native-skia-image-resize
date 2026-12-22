#pragma once

#include <string>

namespace skiaresize {

// Directory the copies are written to. Empty until the platform sets it.
// Safe to call from the worker thread.
void setCacheDirectory(const std::string &directory);
std::string cacheDirectory();

// iOS sets this when the module loads. Android sets it from Java, using
// Context.getCacheDir(). Host tests set it explicitly. Returns the directory
// copies are written to, which may not exist yet. Empty if the platform has
// not set it.
std::string ensurePlatformCacheDirectory();

} // namespace skiaresize
