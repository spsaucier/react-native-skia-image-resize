import { NativeModules, TurboModuleRegistry } from 'react-native';
import SkiaImageResize from './NativeSkiaImageResize';
import type {
  ResizeFileErrorCode,
  ResizeFileOptions,
  ResizeFileResult,
} from './types';

type CacheModule = { install?: () => void };

// Android records Context.getCacheDir() when this module starts. Calling
// install again covers a late start. iOS has no such module.
function installCacheDirectory() {
  const module = (TurboModuleRegistry.get('SkiaImageResizeCache') ??
    NativeModules.SkiaImageResizeCache) as CacheModule | undefined;
  module?.install?.();
}

function reject(
  code: ResizeFileErrorCode,
  message: string
): Promise<ResizeFileResult> {
  const error = new Error(message) as Error & { code: ResizeFileErrorCode };
  error.code = code;
  return Promise.reject(error);
}

/**
 * Shrinks or converts a JPEG, PNG or WebP file on disk without loading it in
 * JavaScript. Reading, decoding, encoding and writing run on a background
 * thread. The original file is never modified.
 *
 * The promise rejects with an Error whose `code` is a ResizeFileErrorCode.
 * The call itself does not throw.
 */
export function resizeFile(
  path: string,
  options: ResizeFileOptions
): Promise<ResizeFileResult> {
  if (typeof path !== 'string') {
    return reject('INVALID_PATH', 'resizeFile: path must be a string');
  }
  if (options === null || typeof options !== 'object') {
    return reject(
      'INVALID_OPTIONS',
      'resizeFile: options must be an object with integer maxWidth and maxHeight >= 1, an optional format (ImageFormat.JPEG, PNG or WEBP) and an optional integer quality from 1 to 100'
    );
  }
  try {
    installCacheDirectory();
  } catch {
    // The native call reports WRITE_FAILED if the cache directory is unset.
  }
  try {
    return SkiaImageResize.resizeFile(path, options).then(
      (result) => result as unknown as ResizeFileResult
    );
  } catch (error) {
    const message =
      error instanceof Error ? error.message : 'resizeFile: invalid arguments';
    return reject('INVALID_OPTIONS', message);
  }
}
