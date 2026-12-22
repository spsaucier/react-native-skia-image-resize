# Performance measurements

Scripts and raw results behind [docs/performance.md](../docs/performance.md). This directory is not part of the npm package.

Linux x64 only. From the repository root:

```sh
yarn test:host                 # downloads the Linux Skia build
cd perf
npm install --no-package-lock
bash build.sh                  # builds the Node addon around cpp/resize
node bench.mjs                 # writes results/node.json
HERMES=/path/to/hermes node hermes.mjs   # writes results/hermes.json
```

`bench.mjs` prints a summary, saved here as `results/node.txt`. The Hermes shell is `hermes-cli-linux.tar.gz` from the [Hermes v0.13.0 release](https://github.com/facebook/hermes/releases/tag/v0.13.0); that binary reports itself as Hermes release version 0.12.0. Run on an otherwise idle machine, one script at a time.

| File | What it is |
| --- | --- |
| `addon.cpp` | Node-API wrapper around `skiaresize::resizeFile` and `skiaresize::Worker`, plus harness-only functions for timing. |
| `bench.mjs` | JS-thread time, wall time, missed frames, batches, stage costs and peak memory in Node. |
| `hermes.mjs` | The plain JavaScript resize in the Hermes shell. |
| `js-resize.cjs` | The plain JavaScript resize: jpeg-js and an area-average downscale. |
| `fixtures.mjs` | Generates the input JPEGs. |
| `results/` | Raw output, every sample included. |
