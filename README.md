# react-native-skia-image-resize

Off-thread resizing and conversion of JPEG, PNG and WebP files for React Native. The work runs in C++ with Skia, on a background thread, and writes a new file in the app cache directory. The original file is never modified.

This package is a plugin used alongside [`@shopify/react-native-skia`](https://github.com/Shopify/react-native-skia). It compiles against the Skia headers shipped in that package and uses the same prebuilt `libskia` that package installs (`react-native-skia-android` on Android, `react-native-skia-apple-ios` on iOS). It does not call `Skia.Image` or any other react-native-skia JavaScript API. The peer dependency is there so the headers and the native Skia library are present and stay on the same version.

On iOS the Skia symbols come from the copy react-native-skia already links. On Android `libskia.a` is linked into the app's native module library (`libappmodules.so`) together with this library, and react-native-skia keeps a separate copy inside `librnskia.so`.

## Install

```sh
npm install react-native-skia-image-resize @shopify/react-native-skia
```

iOS:

```sh
cd ios && pod install
```

Android autolinking picks the library up. The app needs the React Native new architecture, which current react-native-skia already requires.

On Android the copies go under `Context.getCacheDir()/skia-image-resize`. A small Java module passes that directory to C++ before the first resize. It relies on React Native's legacy native module interop, which is on by default. On iOS the module records `NSCachesDirectory` when it loads.

## Usage

```ts
import { ImageFormat, resizeFile } from 'react-native-skia-image-resize';

const result = await resizeFile(photoPath, {
  maxWidth: 1920,
  maxHeight: 1920,
  format: ImageFormat.JPEG,
  quality: 80,
});

// result.status is "resized", "converted", or "unchanged"
console.log(result.status, result.output.width, result.output.height, result.path);
```

`ImageFormat` uses the same numbers as react-native-skia: `JPEG = 3`, `PNG = 4`, `WEBP = 6`.

| Option | Type | Description |
| --- | --- | --- |
| maxWidth | `number` | Largest width of the copy, an integer >= 1. |
| maxHeight | `number` | Largest height of the copy, an integer >= 1. |
| format? | `ImageFormat` | `JPEG`, `PNG` or `WEBP`. Defaults to the input format. |
| quality? | `number` | Integer from 1 to 100, default 90. Used for JPEG and lossy WebP. Ignored for PNG. Cannot be combined with `maxBytes`. |
| maxBytes? | `number` | Largest file size of the copy in bytes, an integer >= 1. Searches for the quality. JPEG and WebP copies only. |
| minBytes? | `number` | Smallest file size wanted in bytes, an integer from 0 to `maxBytes`. Needs `maxBytes`. |
| minQuality? | `number` | Lowest quality to use, an integer from 1 to 100, default 20. Needs `maxBytes`. |
| maxQuality? | `number` | Highest quality to use, an integer from `minQuality` to 100, default 100. Needs `maxBytes`. |

`path` is an absolute path or a `file://` URI. Percent-escapes in a `file://` URI are decoded. The format is recognised from the file contents, not the extension.

The image is scaled down to fit in `maxWidth` × `maxHeight`, keeping its aspect ratio, and is never upscaled. For an upright size W×H that does not fit, the copy is `maxWidth` × max(1, ⌊H·maxWidth/W⌋) when `maxWidth`·H ≤ `maxHeight`·W, and max(1, ⌊W·maxHeight/H⌋) × `maxHeight` otherwise.

The promise resolves to:

| Field | Type | Description |
| --- | --- | --- |
| status | `"resized" \| "converted" \| "unchanged"` | `"resized"` when the size changed, `"converted"` when the size did not but the file was encoded again, to another format or to fit in `maxBytes`, `"unchanged"` when nothing had to change. |
| path | `string` | Absolute path of the copy. When the status is `"unchanged"`, nothing is written and this is the `path` that was passed in. |
| original | `{ width, height, format, orientation, fileSize }` | The input. `orientation` is the EXIF orientation, 1 to 8, or 1 when it is missing or invalid. `fileSize` is in bytes. |
| output | `{ width, height, format, fileSize, quality? }` | The copy, or the input when nothing was written. `fileSize` is in bytes. `quality` is the quality used, missing for PNG and when the status is `"unchanged"`. |

Sizes are upright, as the image is displayed. EXIF orientations 5 to 8 swap the stored width and height.

When a copy is written, the input's EXIF orientation is applied to the pixels. The copy keeps the input's EXIF metadata, including GPS, MakerNote and tags this library does not interpret. `Orientation` is set to 1, `PixelXDimension` and `PixelYDimension` are set to the copy's size, `ImageWidth` and `ImageLength` are updated when they were present, and the thumbnail is dropped. When the input has no EXIF, the copy's EXIF holds only `PixelXDimension` and `PixelYDimension`. The same input and options produce a copy with the same contents. JPEG has no transparency: fully transparent pixels of a PNG or WebP converted to JPEG come out black, because the decoder premultiplies and the JPEG encoder ignores alpha.

Copies are written under the app cache directory, in `skia-image-resize`. The system may clear that directory while the app is not running. Move a copy elsewhere to keep it.

### Fitting a file size

With `maxBytes`, `resizeFile` picks the quality itself. It reads, decodes and scales the input once, tries qualities in memory with a binary search, and writes only the chosen copy. Sizes include the EXIF metadata, so they are the sizes on disk.

```ts
const { output } = await resizeFile(photoPath, {
  maxWidth: 1080,
  maxHeight: 1080,
  format: ImageFormat.JPEG,
  minBytes: 100 * 1024,
  maxBytes: 200 * 1024,
});

console.log(output.fileSize, output.quality);
```

- With `minBytes`, the search stops at the first quality it tries whose size is in the range. That usually takes fewer encodes, and is not always the highest quality that fits.
- Without `minBytes`, or with 0, it looks for the highest quality that fits in `maxBytes`.
- When no quality gives a size in the range, the copy has the highest quality tried that fits in `maxBytes`. When not even `minQuality` fits, the copy has `minQuality` and is **larger than `maxBytes`**. The promise still resolves, so check `output.fileSize` if the limit is strict.
- An input that already fits in `maxBytes`, in the same format and dimensions, is `"unchanged"`, even when it is smaller than `minBytes`.
- PNG is lossless and has no quality to search. `maxBytes` with a PNG copy rejects with `INVALID_OPTIONS`, also when `format` is omitted and the input is a PNG.

On failure the promise rejects with an `Error` whose `code` is one of the following, and no file is written. The call itself does not throw.

| Code | Reason |
| --- | --- |
| `INVALID_PATH` | `path` is not a string, an absolute path, or a `file://` URI. |
| `INVALID_OPTIONS` | The options are missing or invalid, or `maxBytes` is set for a PNG copy. |
| `FILE_NOT_FOUND` | There is no regular file at `path`, or it cannot be read. |
| `UNSUPPORTED_FORMAT` | The file is not a JPEG, PNG or WebP image. |
| `DECODE_FAILED` | The image could not be decoded. |
| `ENCODE_FAILED` | The copy could not be encoded, for example because it is larger than the output format allows (16383 pixels a side for WebP), or its EXIF does not fit in a JPEG (64 KB). |
| `WRITE_FAILED` | The copy could not be written to the cache directory. |
| `UNSUPPORTED_PLATFORM` | Web, and any platform other than iOS and Android. |

## Platform notes

- iOS and Android run the resize on a background thread owned by this library. The promise settles on the JavaScript thread that called `resizeFile`.
- Web rejects with `UNSUPPORTED_PLATFORM`.
- An image that already fits, `maxBytes` included, and whose format is unchanged, is returned as-is. Its pixels are not rewritten, even when its EXIF orientation is not 1.

## Performance

The gain is a free JavaScript thread. Decoding, scaling and encoding a camera photo takes many times the 16.7 ms a 60 Hz frame allows. On the JS thread, that delays touches, renders and JS-driven animations. `resizeFile` does the work on a background thread, and only the path, the options and a small result object cross into JavaScript.

Resizing a 4032×3024 JPEG to 1920×1440, medians on a Linux x64 machine:

| Approach | JS thread blocked | Total time |
| --- | ---: | ---: |
| Off-thread, as `resizeFile` does | **0.16 ms** | 142 ms |
| Same C++ code on the JS thread | 142 ms | 142 ms |
| jpeg-js on the JS thread, in Node | 1017 ms | 1017 ms |
| jpeg-js on the JS thread, in Hermes 0.12.0 | 10.5 s | 10.5 s |

The native rows were measured again on this version, which decodes large JPEGs at a reduced size. On the same machine, version 0.1.0 took 247 ms off-thread and 255 ms on the JS thread, so the resize is about 1.7 times faster. Added peak memory for the off-thread resize fell from 86 to 27 MiB. The jpeg-js rows are from the earlier measurement.

### File size target

An app that needs the output file inside a size range, for example a JPEG between 100 and 200 KiB, can call `resizeFile` once per quality from JavaScript. Each call then reads, decodes and scales the photo again. With `minBytes` and `maxBytes`, the search runs inside one native call: the photo is decoded and scaled once, the small image is encoded again in memory at each quality, and only the chosen file is written.

Fitting a 4032×3024 photo in 1080×1080 and 100 to 200 KiB, on a Linux x64 machine. The portrait input is the same photo with EXIF orientation 6:

| Input | Search | Median | p95 | Added peak memory |
| --- | --- | ---: | ---: | ---: |
| Landscape 4032×3024 | In JavaScript, version 0.1.0 | 678 ms | 819 ms | 72.9 MiB |
| Landscape 4032×3024 | In JavaScript, this version | 289 ms | 331 ms | 15.2 MiB |
| Landscape 4032×3024 | One native call with `minBytes` and `maxBytes` | **116 ms** | 137 ms | 14.6 MiB |
| Portrait 3024×4032 | In JavaScript, version 0.1.0 | 1216 ms | 1287 ms | 165.8 MiB |
| Portrait 3024×4032 | In JavaScript, this version | 317 ms | 332 ms | 18.0 MiB |
| Portrait 3024×4032 | One native call with `minBytes` and `maxBytes` | **124 ms** | 135 ms | 14.7 MiB |

Compared with the search in JavaScript in version 0.1.0, one native call with the size target is about 5.8 times faster for the landscape photo and about 9.8 times faster for the portrait photo. Added peak memory drops from 73 to 15 MiB for landscape and from 166 to 15 MiB for portrait. Part of the gain applies to any resize: decoding JPEGs at a reduced size, and scaling before the EXIF rotation, make the search in JavaScript faster too. Each search tried 4 qualities and chose quality 95. The output was 158 to 161 KiB.

The inputs are generated photo-like JPEGs.

These are not phone timings: nothing was measured on an iOS or Android device. The C++ core was called through a Node addon, not JSI. Resizes run one at a time, so a batch takes as long as its images added together, while peak memory stays at about one image's worth.

See [docs/performance.md](https://github.com/spsaucier/react-native-skia-image-resize/blob/main/docs/performance.md) for dropped frames, memory, batches, the method, and how to measure on a device.

## Tests

The C++ resize and EXIF core can be built and tested on Linux x64 without a device:

```sh
yarn test:host
```

That script downloads a Linux Skia build, compiles `cpp/resize`, and checks fit, paths, resize, conversion, file size targets, EXIF, orientation and the error codes. CI also builds the example app for iOS and Android.

## License

MIT
