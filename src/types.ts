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
   * ignored for PNG. Cannot be combined with `maxBytes`.
   */
  quality?: number;
  /**
   * The largest file size of the copy in bytes, an integer >= 1. The quality is
   * then searched for natively, decoding the input once and writing one file.
   * For JPEG and WebP copies only. The copy is larger than this when even
   * `minQuality` does not fit: check `output.fileSize`.
   */
  maxBytes?: number;
  /**
   * The smallest file size wanted in bytes, an integer from 0 to `maxBytes`.
   * The search stops at the first quality whose size is in the range. When
   * omitted or 0, it looks for the highest quality that fits in `maxBytes`.
   * The copy is smaller than this when no quality gives a size in the range.
   * Needs `maxBytes`.
   */
  minBytes?: number;
  /**
   * The lowest quality to use, an integer from 1 to 100, 20 by default. Needs
   * `maxBytes`.
   */
  minQuality?: number;
  /**
   * The highest quality to use, an integer from `minQuality` to 100, 100 by
   * default. Needs `maxBytes`.
   */
  maxQuality?: number;
}

export interface ResizeFileResult {
  /**
   * `"resized"` when the width or height changed. `"converted"` when neither
   * did and the file was encoded again: to another format, or to fit in
   * `maxBytes`. `"unchanged"` when nothing had to change: then nothing is
   * written.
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
    /** In bytes. */
    fileSize: number;
    /**
     * The quality the copy was encoded at, 1 to 100. Missing for PNG, and when
     * `status` is `"unchanged"`.
     */
    quality?: number;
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
