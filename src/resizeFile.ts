import type {
  ResizeFileErrorCode,
  ResizeFileOptions,
  ResizeFileResult,
} from './types';

function unsupported(): Promise<ResizeFileResult> {
  const error = new Error(
    'resizeFile is not available on this platform'
  ) as Error & { code: ResizeFileErrorCode };
  error.code = 'UNSUPPORTED_PLATFORM';
  return Promise.reject(error);
}

/**
 * Shrinks or converts a JPEG, PNG or WebP file. On Web this rejects with
 * `UNSUPPORTED_PLATFORM`. Native platforms use `resizeFile.native.ts`.
 */
export function resizeFile(
  _path: string,
  _options: ResizeFileOptions
): Promise<ResizeFileResult> {
  return unsupported();
}
