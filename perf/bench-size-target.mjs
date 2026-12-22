// Fit a 12.2 MP photo in 1080x1080 and its file in 100 to 200 KiB: one
// resizeFile call with minBytes and maxBytes, against a binary search in
// JavaScript that calls resizeFile once per quality.
//
// Usage: node perf/bench-size-target.mjs [output.json]
//
// Both use the current core, so the difference is the search alone. To include
// what the core itself gained, set BASELINE_ADDON to a perf.node built by
// build.sh in a checkout of an older commit: the search in JavaScript then also
// runs on that one.
import { execFileSync } from 'node:child_process';
import {
  mkdirSync,
  readFileSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { environment, summary } from './environment.mjs';

const require = createRequire(import.meta.url);

const MAX_SIDE = 1080;
const MIN_BYTES = 100 * 1024;
const MAX_BYTES = 200 * 1024;
const MIN_QUALITY = 20;
const MAX_QUALITY = 100;
const ROUNDS = 5;
const WARMUP = 2;
const ITERATIONS = 6;

const file = (path) => fileURLToPath(new URL(path, import.meta.url));
const box = { maxWidth: MAX_SIDE, maxHeight: MAX_SIDE };

async function nativeSearch(addon, input, directory) {
  const { path, output, work } = await addon.resizeAsync(
    input,
    {
      ...box,
      minBytes: MIN_BYTES,
      maxBytes: MAX_BYTES,
      minQuality: MIN_QUALITY,
      maxQuality: MAX_QUALITY,
    },
    directory
  );
  return {
    path,
    bytes: output.fileSize,
    quality: output.quality,
    decodes: work.decodes,
    encodes: work.encodes,
  };
}

// The same search as in ImageResize.cpp. An older core does not report what it
// did, but each call decodes once and encodes once.
async function jsSearch(addon, input, directory) {
  let low = MIN_QUALITY;
  let high = MAX_QUALITY;
  let best;
  let calls = 0;
  while (low <= high) {
    const quality = low + Math.floor((high - low) / 2);
    const { path } = await addon.resizeAsync(
      input,
      { ...box, quality },
      directory
    );
    calls++;
    const bytes = statSync(path).size;
    if (bytes > MAX_BYTES) {
      high = quality - 1;
      if (quality === MIN_QUALITY) {
        best = { path, bytes, quality };
      }
      continue;
    }
    best = { path, bytes, quality };
    if (bytes >= MIN_BYTES) {
      break;
    }
    low = quality + 1;
  }
  return { ...best, decodes: calls, encodes: calls };
}

const current = file('./build/perf.node');
const MODES = {
  nativeSearch: { search: nativeSearch, addon: current },
  jsSearch: { search: jsSearch, addon: current },
};
if (process.env.BASELINE_ADDON) {
  MODES.jsSearchBaseline = {
    search: jsSearch,
    addon: resolve(process.env.BASELINE_ADDON),
  };
}

const vm = (name) =>
  Number(
    readFileSync('/proc/self/status', 'utf8').match(
      new RegExp(`${name}:\\s+(\\d+) kB`)
    )[1]
  ) / 1024;

// One mode in its own process. Memory is read after the first search, before
// repeats can add to the peak.
async function child(mode, input, directory) {
  const { search, addon: path } = MODES[mode];
  const addon = require(path);
  const before = vm('VmRSS');
  const result = await search(addon, input, directory);
  const peak = vm('VmHWM');
  const maxRss = process.resourceUsage().maxRSS / 1024;
  const wall = [];
  for (let i = -WARMUP; i < ITERATIONS; i++) {
    const start = performance.now();
    await search(addon, input, directory);
    if (i >= 0) {
      wall.push(performance.now() - start);
    }
  }
  return { result, wall, maxRss, addedPeak: peak - before };
}

// A big-endian TIFF that holds only an orientation, in an APP1 segment.
function withOrientation(jpeg, orientation) {
  const tiff = Buffer.from(
    '4d4d002a00000008000101120003000000010000000000000000',
    'hex'
  );
  tiff.writeUInt16BE(orientation, 18);
  const payload = Buffer.concat([Buffer.from('Exif\0\0', 'latin1'), tiff]);
  const header = Buffer.from([0xff, 0xe1, 0, 0]);
  header.writeUInt16BE(payload.length + 2, 2);
  return Buffer.concat([
    jpeg.subarray(0, 2),
    header,
    payload,
    jpeg.subarray(2),
  ]);
}

// PSNR in dB against `reference`, which is in stored orientation.
function psnr(reference, image, orientation) {
  const { width, height } = reference;
  const rotated = orientation === 6;
  if (
    image.width !== (rotated ? height : width) ||
    image.height !== (rotated ? width : height)
  ) {
    throw new Error(`unexpected output size ${image.width}x${image.height}`);
  }
  let sum = 0;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const from = (y * width + x) * 4;
      const to =
        (rotated ? x * image.width + height - 1 - y : y * image.width + x) * 4;
      for (let c = 0; c < 3; c++) {
        sum += (reference.data[from + c] - image.data[to + c]) ** 2;
      }
    }
  }
  return 10 * Math.log10(255 ** 2 / (sum / (width * height * 3)));
}

// Nearest rank.
function p95(values) {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.ceil(sorted.length * 0.95) - 1];
}

async function main() {
  // Loaded here only: a child must not load the current addon next to an older
  // one.
  const { fixtures } = await import('./fixtures.mjs');
  const jpeg = require('jpeg-js');
  const jsResize = require('./js-resize.cjs');
  const decode = (bytes) =>
    jpeg.decode(bytes, { useTArray: true, maxMemoryUsageInMB: 4096 });

  const landscape = fixtures().find(({ width }) => width === 4032).path;
  const portrait = file('./build/fixtures/4032x3024-orientation-6.jpg');
  const source = readFileSync(landscape);
  writeFileSync(portrait, withOrientation(source, 6));
  const inputs = [
    { name: 'landscape 4032x3024', path: landscape, orientation: 1 },
    { name: 'portrait 3024x4032', path: portrait, orientation: 6 },
  ];
  // Area-averaged from every input pixel by js-resize.cjs, then saved at
  // quality 100: what both searches are compared with.
  const reference = decode(
    jsResize(jpeg, source, MAX_SIDE, MAX_SIDE, 100, () => performance.now())
      .bytes
  );

  const startEnvironment = environment();
  const rows = [];
  for (const input of inputs) {
    const runs = Object.fromEntries(
      Object.keys(MODES).map((mode) => [mode, []])
    );
    // Modes take turns, so background load falls on all of them.
    for (let round = 0; round < ROUNDS; round++) {
      for (const mode of Object.keys(MODES)) {
        const directory = file(`./build/size-target/${mode}/`);
        rmSync(directory, { recursive: true, force: true });
        mkdirSync(directory, { recursive: true });
        const run = JSON.parse(
          execFileSync(
            process.execPath,
            [file(import.meta.url), '--child', mode, input.path, directory],
            { encoding: 'utf8' }
          )
        );
        run.psnr = psnr(
          reference,
          decode(readFileSync(run.result.path)),
          input.orientation
        );
        delete run.result.path;
        runs[mode].push(run);
      }
    }
    for (const [mode, list] of Object.entries(runs)) {
      const wall = list.flatMap((run) => run.wall);
      rows.push({
        input: input.name,
        mode,
        wallMs: { ...summary(wall), p95: p95(wall) },
        addedPeakMiB: summary(list.map((run) => run.addedPeak)),
        maxRssMiB: summary(list.map((run) => run.maxRss)),
        ...list[0].result,
        psnrDb: list[0].psnr,
        runs: list,
      });
    }
  }

  const report = {
    environment: { ...startEnvironment, loadAverageAtEnd: os.loadavg() },
    settings: {
      MAX_SIDE,
      MIN_BYTES,
      MAX_BYTES,
      MIN_QUALITY,
      MAX_QUALITY,
      ROUNDS,
      WARMUP,
      ITERATIONS,
      baselineAddon: Boolean(process.env.BASELINE_ADDON),
    },
    rows,
  };
  const output = process.argv[2] ?? file('./results/size-target.json');
  writeFileSync(output, `${JSON.stringify(report, null, 1)}\n`);

  console.log(JSON.stringify(report.environment, null, 1));
  for (const row of rows) {
    console.log(
      [
        row.input,
        row.mode,
        `median ${row.wallMs.median.toFixed(1)} ms`,
        `p95 ${row.wallMs.p95.toFixed(1)} ms`,
        `added peak ${row.addedPeakMiB.median.toFixed(1)} MiB`,
        `max RSS ${row.maxRssMiB.median.toFixed(1)} MiB`,
        `decodes ${row.decodes}`,
        `encodes ${row.encodes}`,
        `${row.bytes} bytes`,
        `quality ${row.quality}`,
        `PSNR ${row.psnrDb.toFixed(1)} dB`,
      ].join(' | ')
    );
  }
}

if (process.argv[2] === '--child') {
  console.log(JSON.stringify(await child(...process.argv.slice(3))));
} else {
  await main();
}
