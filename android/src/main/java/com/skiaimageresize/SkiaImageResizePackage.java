package com.skiaimageresize;

import androidx.annotation.Nullable;
import com.facebook.react.BaseReactPackage;
import com.facebook.react.ReactPackage;
import com.facebook.react.bridge.NativeModule;
import com.facebook.react.bridge.ReactApplicationContext;
import com.facebook.react.module.model.ReactModuleInfo;
import com.facebook.react.module.model.ReactModuleInfoProvider;
import com.facebook.react.uimanager.ViewManager;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Registers the cache-directory module. The resize API itself is a C++ Turbo
 * Module. `implements ReactPackage` is redundant, and required so autolinking
 * finds this class.
 */
public class SkiaImageResizePackage extends BaseReactPackage implements ReactPackage {
  @Nullable
  @Override
  public NativeModule getModule(String name, ReactApplicationContext reactContext) {
    if (SkiaImageResizeCacheModule.NAME.equals(name)) {
      return new SkiaImageResizeCacheModule(reactContext);
    }
    return null;
  }

  @Override
  public ReactModuleInfoProvider getReactModuleInfoProvider() {
    return () -> {
      Map<String, ReactModuleInfo> modules = new HashMap<>();
      modules.put(
          SkiaImageResizeCacheModule.NAME,
          new ReactModuleInfo(
              SkiaImageResizeCacheModule.NAME,
              SkiaImageResizeCacheModule.class.getName(),
              false,
              // Created at startup, after native libraries load, so the
              // cache directory is set before JavaScript calls resizeFile.
              true,
              false,
              false));
      return modules;
    };
  }

  @Override
  public List<ViewManager> createViewManagers(ReactApplicationContext reactContext) {
    return Collections.emptyList();
  }
}
