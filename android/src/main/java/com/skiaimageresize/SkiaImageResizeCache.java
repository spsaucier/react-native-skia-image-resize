package com.skiaimageresize;

import android.content.Context;
import java.io.File;

/** App cache directory used for resized copies. */
public final class SkiaImageResizeCache {
  private static String directory;

  private SkiaImageResizeCache() {}

  static synchronized void remember(Context context) {
    File cache = context.getCacheDir();
    if (cache != null) {
      directory = new File(cache, "skia-image-resize").getAbsolutePath();
    }
  }

  /** Pushes the remembered directory into the C++ module. */
  public static synchronized void installIntoNative() {
    String path = directory;
    if (path == null) {
      return;
    }
    nativeSetCacheDirectory(path);
  }

  private static native void nativeSetCacheDirectory(String path);
}
