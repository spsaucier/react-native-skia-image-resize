# Performance measurements

Scripts and raw results behind [docs/performance.md](../docs/performance.md). This directory is not part of the npm package.

Linux x64 only. From the repository root:

```sh
yarn test:host                 # downloads the Linux Skia build
cd perf
npm install --no-package-lock
bash build.sh                  # builds the Node addon around cpp/resize
node bench.mjs                 # writes results/node.json
node bench-size-target.mjs     # writes results/size-target.json
HERMES=/path/to/hermes node hermes.mjs   # writes results/hermes.json
```

`bench.mjs` prints a summary, saved here as `results/node.txt`. The Hermes shell is `hermes-cli-linux.tar.gz` from the [Hermes v0.13.0 release](https://github.com/facebook/hermes/releases/tag/v0.13.0); that binary reports itself as Hermes release version 0.12.0. Run on an otherwise idle machine, one script at a time.

`bench-size-target.mjs` compares one `resizeFile` call that has `minBytes` and `maxBytes` with a search in JavaScript that calls `resizeFile` once per quality. To measure an older core as well, build the addon in a checkout of that commit (`2255dcd` is the last one that always decodes at full size) and pass its path:

```sh
BASELINE_ADDON=/path/to/old/checkout/perf/build/perf.node node bench-size-target.mjs
```

| File | What it is |
| --- | --- |
| `addon.cpp` | Node-API wrapper around `skiaresize::resizeFile` and `skiaresize::Worker`, plus harness-only functions for timing. |
| `bench.mjs` | JS-thread time, wall time, missed frames, batches, stage costs and peak memory in Node. |
| `bench-size-target.mjs` | Time, peak memory, decodes, encodes and PSNR of a search for a file size, native and in JavaScript. |
| `hermes.mjs` | The plain JavaScript resize in the Hermes shell. |
| `js-resize.cjs` | The plain JavaScript resize: jpeg-js and an area-average downscale. |
| `fixtures.mjs` | Generates the input JPEGs. |
| `results/` | Raw output, every sample included. |
