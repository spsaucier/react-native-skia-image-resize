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

  @ReactMethod(isBlockingSynchronousMethod = true)
  public void install() {
    install(getReactApplicationContext());
  }

  private static void install(ReactApplicationContext context) {
    SkiaImageResizeCache.remember(context);
    try {
      SkiaImageResizeCache.installIntoNative();
    } catch (UnsatisfiedLinkError ignored) {
      // resizeFile reports WRITE_FAILED if the directory was never set.
    }
  }
}
