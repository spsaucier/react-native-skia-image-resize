# Performance

`resizeFile` does not make the resize itself faster than the same native code would be on the JavaScript thread. It moves the work off that thread. In the measurements below, resizing a 12.2 MP JPEG holds the JavaScript thread for 0.17 ms instead of 253 ms. Compared with a resize written in JavaScript, the total time drops as well.

All timings here come from a Linux x64 machine. **Nothing was measured on an iOS or Android device or simulator.** Use the numbers to compare approaches, not to predict times on a phone. [Measuring on a device](#measuring-on-a-device) explains how to get those.

The native figures were measured at a commit that decoded every image at full size. JPEGs are now [decoded at a reduced size](#reduced-size-jpeg-decoding) when the copy is small enough, and these figures have not been measured again.

## What was compared

| Approach | Where the work runs |
| --- | --- |
| Off-thread | This library's C++ core on its background worker, with a promise settled on the JS thread. This is the design `resizeFile` uses. |
| Native, on the JS thread | The same C++ function, called synchronously. It shows the effect of the thread alone. |
| JavaScript, on the JS thread | [jpeg-js](https://github.com/jpeg-js/jpeg-js) decode, an area-average downscale loop, jpeg-js encode. |

## JS thread time and total time

At 60 Hz a frame lasts 16.7 ms. Anything that holds the JS thread longer delays touch handlers, React renders, timers and JS-driven animations. "JS thread blocked" is the time the thread could do nothing else. For the synchronous approaches, that is the whole run.

Medians in Node, in milliseconds:

| Input → output | Approach | JS thread blocked | Total time |
| --- | --- | ---: | ---: |
| 4032×3024 → 1920×1440 (12.2 MP, 3.0 MB) | Off-thread | **0.17** | 268 |
| | Native, on the JS thread | 253 | 253 |
| | JavaScript, on the JS thread | 1017 | 1017 |
| 2048×1536 → 1024×768 (3.1 MP, 0.79 MB) | Off-thread | **0.13** | 69 |
| | Native, on the JS thread | 65 | 65 |
| | JavaScript, on the JS thread | 297 | 297 |
| 1024×768 → 512×384 (0.8 MP, 0.20 MB) | Off-thread | **0.11** | 21 |
| | Native, on the JS thread | 16 | 16 |
| | JavaScript, on the JS thread | 81 | 81 |

The off-thread total is slightly longer than the native on-thread one. The off-thread JS time is the call (0.04 ms) plus settling the promise (0.06 to 0.12 ms). It barely changes with image size, because no pixels reach JavaScript.

### In Hermes

Node compiles hot JavaScript to machine code. React Native normally runs Hermes, which executes bytecode, so the Node figures flatter the JavaScript approach. The same JavaScript in the Hermes command-line shell, without file I/O, on the same machine:

| Input | JS thread blocked = total time (median) |
| --- | ---: |
| 12.2 MP | 10.5 s |
| 3.1 MP | 2.9 s |
| 0.8 MP | 0.71 s |

This is the Hermes 0.12.0 release build. It is older than the engine in current React Native.

## Dropped frames

A 60 Hz ticker ran on the Node JS thread during one 12.2 MP resize, standing in for per-frame JavaScript work. Medians:

| Approach | Missed ticks | Longest gap between ticks |
| --- | ---: | ---: |
| Idle, no resize | 0 | 17 ms |
| Off-thread | 0 | 18 ms |
| Native, on the JS thread | 14 | 262 ms |
| JavaScript, on the JS thread | 62 | 1054 ms |

In an app, those missed ticks are taps that respond late, JS-driven animations that freeze, and lists that show blank rows while they wait for a render.

## UI thread

`resizeFile` does no work on the UI thread, and neither does a resize on the JS thread. Native scrolling and animations that run on the UI thread, such as Reanimated worklets or `useNativeDriver`, can therefore stay smooth even while the JS thread is blocked. What suffers is anything that needs JavaScript. The UI thread can also stall if it has to wait for the JS thread synchronously.

Moving the work off the JS thread does not make it free. The worker still uses a CPU core and memory, so on a busy or low-memory device it can compete with the UI thread. This was not measured.

## Memory and copies

Only the path, the options and a small result object cross JSI. The file bytes and the pixels stay in C++, and the worker reads and writes the files itself.

A resize in JavaScript first has to get the file into the JS runtime. File APIs that return base64 make that string a third larger than the file, and it then has to be decoded to bytes. The decoded pixels are also held as JS typed arrays, which adds garbage collector pressure. Passing the result back to native for saving is another crossing.

A decoded image is much larger than its file: the 3.0 MB, 12.2 MP JPEG decodes to 48.8 MB of pixels in either approach. Peak memory added by one 12.2 MP resize in a fresh Node process, median:

| Approach | Added peak memory |
| --- | ---: |
| Off-thread | 86 MiB |
| JavaScript, on the JS thread | 339 MiB |

## Where the time goes

Median cost of each native step, in milliseconds:

| Input | Read | Decode | Scale | Encode |
| --- | ---: | ---: | ---: | ---: |
| 12.2 MP | 0.75 | 110 | 76 | 49 |
| 3.1 MP | 0.13 | 24 | 20 | 14 |
| 0.8 MP | 0.05 | 6.1 | 5.0 | 3.7 |

The steps were timed by repeating the core's Skia calls one by one, without EXIF handling or the final write. At full size, decoding is the largest cost. Every step here runs on the worker with `resizeFile`.

An image that already fits, in the same format, returns early without decoding its pixels.

### Reduced-size JPEG decoding

A JPEG decoder can produce an image at 1/8 to 7/8 of its size by using only part of each block's DCT coefficients. `resizeFile` picks the smallest eighth that is not below the copy's size, then scales down from there to the exact size. A 4032×3024 photo that becomes 1080×810 decodes at 3/8, 1512×1134: 6.9 MB of pixels instead of 48.8 MB. A copy above 7/8 of the input's size needs a full decode. So do PNG and WebP inputs.

### Rotated photos

Pixels are scaled in the orientation they are stored in, and the EXIF orientation is applied to the scaled image. The rotation then needs a second bitmap the size of the copy, not of the photo.

## Fitting a file size

An app that needs a file below some size can call `resizeFile` with one `quality` after another. Each call then reads, decodes and scales the photo again, and writes a file. With `maxBytes`, the search runs inside one call: only encoding is repeated, in memory, and one file is written. The default range, quality 20 to 100, takes at most 7 encodes. With `minBytes`, the search stops as soon as a size is in the range, which often takes fewer. See [Fitting a file size](../README.md#fitting-a-file-size) for the options.

[`perf/bench-size-target.mjs`](../perf/bench-size-target.mjs) compares the two on this Linux x64 host for a generated 4032×3024 photo (~3.0 MB), both upright (EXIF orientation 1) and rotated (EXIF orientation 6, 3024×4032 upright), targeting 1080×1080 and 100 to 200 KiB (quality 20–100, 5 rounds × 6 iterations after 2 warm-ups, raw data in [`perf/results/size-target.json`](../perf/results/size-target.json)):

| Input | Mode | Median | p95 | Added peak RSS | Decodes | Encodes | Output | Quality | PSNR |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Landscape 4032×3024 | JS search, baseline (`2255dcd`) | 678.1 ms | 819.4 ms | 72.9 MiB | 4 | 4 | 158,369 B | 95 | 40.6 dB |
| Landscape 4032×3024 | JS search, new core | 289.3 ms | 331.0 ms | 15.2 MiB | 4 | 4 | 161,189 B | 95 | 40.2 dB |
| Landscape 4032×3024 | Native `minBytes`/`maxBytes` | 116.1 ms | 136.8 ms | 14.6 MiB | 1 | 4 | 161,189 B | 95 | 40.2 dB |
| Portrait 3024×4032 (rot 6) | JS search, baseline (`2255dcd`) | 1215.5 ms | 1286.6 ms | 165.8 MiB | 4 | 4 | 158,263 B | 95 | 40.6 dB |
| Portrait 3024×4032 (rot 6) | JS search, new core | 317.4 ms | 332.1 ms | 18.0 MiB | 4 | 4 | 161,296 B | 95 | 40.2 dB |
| Portrait 3024×4032 (rot 6) | Native `minBytes`/`maxBytes` | 124.2 ms | 135.1 ms | 14.7 MiB | 1 | 4 | 161,296 B | 95 | 40.2 dB |

On landscape (orientation 1), reduced-size JPEG decoding cuts the JS search from 678 ms to 289 ms (and added peak memory from 72.9 to 15.2 MiB), and moving the quality search into native cuts it further to 116 ms (5.8× faster than baseline). On portrait (orientation 6), scaling before rotating also eliminates the full-size orientation copy, bringing the total from 1216 ms and 165.8 MiB down to 124 ms and 14.7 MiB (9.8× faster, 11.3× less added peak memory), with a 0.4 dB PSNR difference (40.2 vs 40.6 dB against an area-averaged quality-100 reference).

## Several images at once

The library has one worker thread and runs jobs in the order they were submitted. Four 12.2 MP resizes started together, medians:

| Approach | JS thread blocked | Total time | Added peak memory |
| --- | ---: | ---: | ---: |
| Off-thread, one worker (this library) | 0.39 ms | 983 ms | 86 MiB |
| Off-thread, four threads (not offered) | 0.31 ms | 259 ms | 303 MiB |
| Native, on the JS thread | 966 ms | 966 ms | not measured |

One worker keeps peak memory at the level of a single image and leaves the other cores free, but a batch takes as long as its images added together. Calling `resizeFile` in `Promise.all` is safe and does not run the images in parallel. A resize you need urgently waits behind those already queued.

## When it matters less

- For small images the gap narrows. The 0.8 MP native resize took 16 ms on this machine, about one frame. A resize in JavaScript was still well over a frame.
- When nothing on screen depends on JavaScript during the resize, users will not notice a blocked JS thread.
- Other native modules that already work on a background thread have the same main advantage. They were not compared.

## Measuring on a device

Use a release build on a physical device, ideally a slow one, with a real camera photo. In React Native, `requestAnimationFrame` callbacks run on the JS thread, so gaps between them show how long it was blocked:

```ts
async function measureJsStall(work: () => unknown, frameMs = 1000 / 60) {
  const wait = (ms: number) =>
    new Promise<void>((resolve) => setTimeout(resolve, ms));
  let last = performance.now();
  let longestGap = 0;
  let missedFrames = 0;
  let running = true;
  const tick = () => {
    const now = performance.now();
    longestGap = Math.max(longestGap, now - last);
    missedFrames += Math.max(0, Math.round((now - last) / frameMs) - 1);
    last = now;
    if (running) {
      requestAnimationFrame(tick);
    }
  };
  requestAnimationFrame(tick);
  await wait(300);
  const start = performance.now();
  await work();
  const total = performance.now() - start;
  await wait(300);
  running = false;
  return { total, longestGap, missedFrames };
}

const offThread = await measureJsStall(() =>
  resizeFile(photoPath, { maxWidth: 1920, maxHeight: 1920 })
);
const onThread = await measureJsStall(() => resizeOnJsThread(photoPath));
```

`resizeOnJsThread` is the code you want to compare, for example jpeg-js, or synchronous react-native-skia image calls. Pass `1000 / 120` as `frameMs` on a 120 Hz display if callbacks arrive at that rate. Also measure an idle run as a baseline, discard the first runs, repeat at least ten times, alternate the approaches, and compare medians.

To see where the time goes:

- The Perf Monitor in the React Native dev menu shows JS and UI frame rates separately. It needs a development build, so use it for a quick look only.
- React Native DevTools can profile the JS thread in a development build.
- Xcode Instruments (Time Profiler) on iOS and Perfetto or the Android Studio profiler on Android show the UI thread, the JS thread and this library's worker side by side.

## Method

- **Hardware:** a virtual machine with 8 cores of an Intel Xeon (family 6, model 207) and 15.6 GiB of RAM.
- **Software:** Debian 13, Linux 6.12.115+, Node v24.24.0, jpeg-js 0.4.4, Skia milestone 145 (the prebuilt that `yarn test:host` uses). The C++ was compiled with g++ 14.2.0 at `-O2`. Phones use the Skia build that react-native-skia installs, which is a different version and architecture.
- **Inputs:** generated photo-like JPEGs, quality 90, without EXIF. Output is JPEG at quality 90. PNG, WebP and rotated photos were not measured.
- **Iterations:** 12 per approach and size, 12 for the native steps, 7 for dropped frames, and 5 for batches, after 2 warm-up runs each. Peak memory is from 3 fresh processes per approach, without warm-up. Hermes ran 3, 3 and 5 times, from the largest input to the smallest, after 1 warm-up run.
- **Order:** approaches took turns within each iteration of the timing and batch tests.
- **Bindings:** the C++ core and its worker are the library's own code, called through a small Node-API addon instead of JSI. The 0.11 to 0.17 ms call and settle cost is therefore the addon's. JSI on a phone will differ.
- **Noise:** the machine was shared. The load average was 7.6 when the Node run started and 5.4 when it ended.
- **Differences:** the JavaScript version uses a different downscale filter from Skia's and skips EXIF. The approaches do the same job but do not produce identical files.

The scripts are in [`perf/`](../perf). Raw output, with every sample, minimum and maximum, is in [`perf/results/node.json`](../perf/results/node.json) and [`perf/results/hermes.json`](../perf/results/hermes.json).
