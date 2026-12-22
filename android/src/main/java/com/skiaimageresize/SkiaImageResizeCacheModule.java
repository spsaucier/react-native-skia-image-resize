package com.skiaimageresize;

import com.facebook.react.bridge.ReactApplicationContext;
import com.facebook.react.bridge.ReactContextBaseJavaModule;
import com.facebook.react.bridge.ReactMethod;

/** Passes Context.getCacheDir() to the C++ resize module. */
public class SkiaImageResizeCacheModule extends ReactContextBaseJavaModule {
  public static final String NAME = "SkiaImageResizeCache";

  public SkiaImageResizeCacheModule(ReactApplicationContext context) {
    super(context);
    install(context);
  }

  @Override
  public String getName() {
    return NAME;
  }

  /**
   * Returns whether C++ has the directory. Must not return void: React Native
   * rejects a module with a blocking synchronous method that does.
   */
  @ReactMethod(isBlockingSynchronousMethod = true)
  public boolean install() {
    return install(getReactApplicationContext());
  }

  private static boolean install(ReactApplicationContext context) {
    SkiaImageResizeCache.remember(context);
    try {
      return SkiaImageResizeCache.installIntoNative();
    } catch (UnsatisfiedLinkError ignored) {
      // resizeFile reports WRITE_FAILED if the directory was never set.
      return false;
    }
  }
}
