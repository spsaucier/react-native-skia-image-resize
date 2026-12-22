/** JPEG = 3, PNG = 4, WEBP = 6. Same values as react-native-skia's ImageFormat. */
export enum ImageFormat {
  JPEG = 3,
  PNG = 4,
  WEBP = 6,
}

export interface ResizeFileOptions {
  /** The largest width of the copy, an integer >= 1. */
  maxWidth: number;
  /** The largest height of the copy, an integer >= 1. */
  maxHeight: number;
  /** JPEG, PNG or WEBP. Defaults to the format of the input. */
  format?: ImageFormat;
  /**
   * An integer from 1 to 100, 90 by default. Used for JPEG and WebP (lossy),
   * ignored for PNG.
   */
  quality?: number;
}

export interface ResizeFileResult {
  /**
   * `"resized"` when the size changed, `"converted"` when only the format
   * did, `"unchanged"` when neither did: then nothing is written.
   */
  status: 'resized' | 'converted' | 'unchanged';
  /**
   * The absolute path of the copy, a new file in the app's cache directory;
   * the `path` passed in, as passed, when `status` is `"unchanged"`.
   */
  path: string;
  /** The input file. Its size is upright, as displayed. */
  original: {
    width: number;
    height: number;
    format: ImageFormat;
    /** The EXIF orientation, 1 to 8 (1 when missing or invalid). */
    orientation: number;
    /** In bytes. */
    fileSize: number;
  };
  /** The copy, or the input when nothing was written. */
  output: {
    width: number;
    height: number;
    format: ImageFormat;
  };
}

export type ResizeFileErrorCode =
  | 'INVALID_PATH'
  | 'INVALID_OPTIONS'
  | 'FILE_NOT_FOUND'
  | 'UNSUPPORTED_FORMAT'
  | 'DECODE_FAILED'
  | 'ENCODE_FAILED'
  | 'WRITE_FAILED'
  | 'UNSUPPORTED_PLATFORM';

export type ResizeFileError = Error & { code: ResizeFileErrorCode };
