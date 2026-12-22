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
| quality? | `number` | Integer from 1 to 100, default 90. Used for JPEG and lossy WebP. Ignored for PNG. |

`path` is an absolute path or a `file://` URI. Percent-escapes in a `file://` URI are decoded. The format is recognised from the file contents, not the extension.

The image is scaled down to fit in `maxWidth` × `maxHeight`, keeping its aspect ratio, and is never upscaled. For an upright size W×H that does not fit, the copy is `maxWidth` × max(1, ⌊H·maxWidth/W⌋) when `maxWidth`·H ≤ `maxHeight`·W, and max(1, ⌊W·maxHeight/H⌋) × `maxHeight` otherwise.

The promise resolves to:

| Field | Type | Description |
| --- | --- | --- |
| status | `"resized" \| "converted" \| "unchanged"` | `"resized"` when the size changed, `"converted"` when only the format did, `"unchanged"` when neither did. |
| path | `string` | Absolute path of the copy. When the status is `"unchanged"`, nothing is written and this is the `path` that was passed in. |
| original | `{ width, height, format, orientation, fileSize }` | The input. `orientation` is the EXIF orientation, 1 to 8, or 1 when it is missing or invalid. `fileSize` is in bytes. |
| output | `{ width, height, format }` | The copy, or the input when nothing was written. |

Sizes are upright, as the image is displayed. EXIF orientations 5 to 8 swap the stored width and height.

When a copy is written, the input's EXIF orientation is applied to the pixels. The copy keeps the input's EXIF metadata, including GPS, MakerNote and tags this library does not interpret. `Orientation` is set to 1, `PixelXDimension` and `PixelYDimension` are set to the copy's size, `ImageWidth` and `ImageLength` are updated when they were present, and the thumbnail is dropped. When the input has no EXIF, the copy's EXIF holds only `PixelXDimension` and `PixelYDimension`. The same input and options produce a copy with the same contents. JPEG has no transparency: fully transparent pixels of a PNG or WebP converted to JPEG come out black, because the decoder premultiplies and the JPEG encoder ignores alpha.

Copies are written under the app cache directory, in `skia-image-resize`. The system may clear that directory while the app is not running. Move a copy elsewhere to keep it.

On failure the promise rejects with an `Error` whose `code` is one of the following, and no file is written. The call itself does not throw.

| Code | Reason |
| --- | --- |
| `INVALID_PATH` | `path` is not a string, an absolute path, or a `file://` URI. |
| `INVALID_OPTIONS` | The options are missing or invalid. |
| `FILE_NOT_FOUND` | There is no regular file at `path`, or it cannot be read. |
| `UNSUPPORTED_FORMAT` | The file is not a JPEG, PNG or WebP image. |
| `DECODE_FAILED` | The image could not be decoded. |
| `ENCODE_FAILED` | The copy could not be encoded, for example because it is larger than the output format allows (16383 pixels a side for WebP), or its EXIF does not fit in a JPEG (64 KB). |
| `WRITE_FAILED` | The copy could not be written to the cache directory. |
| `UNSUPPORTED_PLATFORM` | Web, and any platform other than iOS and Android. |

## Platform notes

- iOS and Android run the resize on a background thread owned by this library. The promise settles on the JavaScript thread that called `resizeFile`.
- Web rejects with `UNSUPPORTED_PLATFORM`.
- An image that already fits, and whose format is unchanged, is returned as-is. Its pixels are not rewritten, even when its EXIF orientation is not 1.

## Performance

The gain is a free JavaScript thread. Decoding, scaling and encoding a camera photo takes many times the 16.7 ms a 60 Hz frame allows. On the JS thread, that delays touches, renders and JS-driven animations. `resizeFile` does the work on a background thread, and only the path, the options and a small result object cross into JavaScript.

Resizing a 4032×3024 JPEG to 1920×1440, medians on a Linux x64 machine:

| Approach | JS thread blocked | Total time |
| --- | ---: | ---: |
| Off-thread, as `resizeFile` does | **0.17 ms** | 268 ms |
| Same C++ code on the JS thread | 253 ms | 253 ms |
| jpeg-js on the JS thread, in Node | 1017 ms | 1017 ms |
| jpeg-js on the JS thread, in Hermes v0.13.0 | 10.5 s | 10.5 s |

These are not phone timings: nothing was measured on an iOS or Android device. The C++ core was called through a Node addon, not JSI. Resizes run one at a time, so a batch takes as long as its images added together, while peak memory stays at about one image's worth.

See [docs/performance.md](./docs/performance.md) for dropped frames, memory, batches, the method, and how to measure on a device.

## Tests

The C++ resize and EXIF core can be built and tested on Linux x64 without a device:

```sh
yarn test:host
```

That script downloads a Linux Skia build, compiles `cpp/resize`, and checks fit, paths, resize, conversion, EXIF, orientation and the error codes. CI also builds the example app for iOS and Android.

## License

MIT
