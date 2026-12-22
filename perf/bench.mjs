// Usage: node perf/bench.mjs [output.json]
import { execFileSync } from 'node:child_process';
import { mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import { fileURLToPath } from 'node:url';
import { environment, median, summary } from './environment.mjs';
import { fixtures } from './fixtures.mjs';

const require = createRequire(import.meta.url);
const native = require('./build/perf.node');
const jpeg = require('jpeg-js');
const jsResize = require('./js-resize.cjs');

const QUALITY = 90;
const WARMUP = 2;
const ITERATIONS = 12;
const FRAME_ITERATIONS = 7;
const BATCH = 4;
const BATCH_ITERATIONS = 5;
const RSS_ITERATIONS = 3;
const FRAME = 1000 / 60;

const outDirectory = fileURLToPath(new URL('./build/out/', import.meta.url));
const ms = (from, to) => Number(to - from) / 1e6;
const clock = () => process.hrtime.bigint();
const sleep = (time) => new Promise((resolve) => setTimeout(resolve, time));
const optionsFor = (input) => ({
  maxWidth: input.maxWidth,
  maxHeight: input.maxHeight,
  quality: QUALITY,
});

// Each mode returns { wall, blocked }: wall from the call to the result being
// available to the caller, blocked the part of it spent on the JS thread.
async function viaPromise(resize, input) {
  const start = clock();
  const promise = resize(input.path, optionsFor(input), outDirectory);
  const returned = clock();
  const result = await promise;
  const end = clock();
  return {
    wall: ms(start, end),
    blocked: ms(start, returned) + ms(result.settleStart, end),
    call: ms(start, returned),
    settle: ms(result.settleStart, end),
    path: result.path,
  };
}

const MODES = {
  offThread: (input) => viaPromise(native.resizeAsync, input),
  nativeOnJsThread: async (input) => {
    const start = clock();
    const result = native.resizeSync(
      input.path,
      optionsFor(input),
      outDirectory
    );
    const wall = ms(start, clock());
    return { wall, blocked: wall, path: result.path };
  },
  jpegJsOnJsThread: async (input) => {
    const start = clock();
    const result = jsResize(
      jpeg,
      readFileSync(input.path),
      input.maxWidth,
      input.maxHeight,
      QUALITY,
      () => performance.now()
    );
    const path = `${outDirectory}js.jpg`;
    writeFileSync(path, result.bytes);
    const wall = ms(start, clock());
    return { wall, blocked: wall, path };
  },
};

function resetOutput() {
  rmSync(outDirectory, { recursive: true, force: true });
  mkdirSync(outDirectory, { recursive: true });
}

async function single(inputs) {
  const rows = [];
  for (const input of inputs) {
    const samples = Object.fromEntries(
      Object.keys(MODES).map((mode) => [mode, []])
    );
    // Modes take turns, so background load falls on all of them.
    for (let i = -WARMUP; i < ITERATIONS; i++) {
      for (const [mode, run] of Object.entries(MODES)) {
        const sample = await run(input);
        delete sample.path;
        if (i >= 0) {
          samples[mode].push(sample);
        }
        await sleep(5);
      }
      resetOutput();
    }
    for (const [mode, list] of Object.entries(samples)) {
      const row = { input: input.name, mode };
      for (const key of Object.keys(list[0])) {
        row[key] = summary(list.map((sample) => sample[key]));
      }
      rows.push({ ...row, samples: list });
    }
  }
  return rows;
}

// A 60 Hz ticker on the JS thread stands in for per-frame JavaScript work.
// A tick that runs late by one or more whole periods missed those frames.
async function frames(input) {
  const rows = [];
  const modes = { idle: () => sleep(200), ...MODES };
  for (const [mode, run] of Object.entries(modes)) {
    const samples = [];
    for (let i = -WARMUP; i < FRAME_ITERATIONS; i++) {
      let missed = 0;
      let longestGap = 0;
      let last = performance.now();
      let due = last + FRAME;
      let timer;
      const tick = () => {
        const now = performance.now();
        longestGap = Math.max(longestGap, now - last);
        last = now;
        const late = Math.max(0, Math.floor((now - due) / FRAME));
        missed += late;
        due += (late + 1) * FRAME;
        timer = setTimeout(tick, Math.max(0, due - performance.now()));
      };
      timer = setTimeout(tick, FRAME);
      await sleep(100);
      await run(input);
      await sleep(100);
      clearTimeout(timer);
      if (i >= 0) {
        samples.push({ missed, longestGap });
      }
    }
    resetOutput();
    rows.push({
      input: input.name,
      mode,
      missedFrames: summary(samples.map((sample) => sample.missed)),
      longestGap: summary(samples.map((sample) => sample.longestGap)),
      samples,
    });
  }
  return rows;
}

const BATCHES = {
  // What the package does: one worker, submission order.
  offThreadSerial: (input) =>
    Promise.all(Array.from({ length: BATCH }, () => MODES.offThread(input))),
  // Not in the package: one thread per resize.
  offThreadParallel: (input) =>
    Promise.all(
      Array.from({ length: BATCH }, () =>
        viaPromise(native.resizeOwnThread, input)
      )
    ),
  nativeOnJsThread: async (input) => {
    const list = [];
    for (let i = 0; i < BATCH; i++) {
      list.push(await MODES.nativeOnJsThread(input));
    }
    return list;
  },
};

async function batches(input) {
  const samples = Object.fromEntries(
    Object.keys(BATCHES).map((mode) => [mode, []])
  );
  for (let i = -WARMUP; i < BATCH_ITERATIONS; i++) {
    for (const [mode, run] of Object.entries(BATCHES)) {
      const start = clock();
      const list = await run(input);
      const wall = ms(start, clock());
      if (i >= 0) {
        const blocked = list.reduce((sum, item) => sum + item.blocked, 0);
        samples[mode].push({ wall, blocked });
      }
    }
    resetOutput();
  }
  return Object.entries(samples).map(([mode, list]) => ({
    input: input.name,
    images: BATCH,
    mode,
    wall: summary(list.map((sample) => sample.wall)),
    blocked: summary(list.map((sample) => sample.blocked)),
    samples: list,
  }));
}

function stages(inputs) {
  return inputs.map((input) => {
    const samples = [];
    for (let i = -WARMUP; i < ITERATIONS; i++) {
      const sample = native.stages(input.path, optionsFor(input), outDirectory);
      if (i >= 0) {
        samples.push(sample);
      }
    }
    const row = { input: input.name };
    for (const key of ['read', 'decode', 'scale', 'encode']) {
      row[key] = summary(samples.map((sample) => sample[key]));
    }
    for (const key of [
      'inputBytes',
      'decodedBytes',
      'scaledBytes',
      'encodedBytes',
    ]) {
      row[key] = samples[0][key];
    }
    return { ...row, samples };
  });
}

// Peak resident memory added by one job, each in a fresh process.
const PEAK_JOBS = {
  offThread: MODES.offThread,
  jpegJsOnJsThread: MODES.jpegJsOnJsThread,
  offThreadSerial: BATCHES.offThreadSerial,
  offThreadParallel: BATCHES.offThreadParallel,
};

const vm = (name) =>
  Number(
    readFileSync('/proc/self/status', 'utf8').match(
      new RegExp(`${name}:\\s+(\\d+) kB`)
    )[1]
  ) / 1024;

function peakMemory(input) {
  return Object.keys(PEAK_JOBS).map((mode) => {
    const samples = Array.from({ length: RSS_ITERATIONS }, () =>
      JSON.parse(
        execFileSync(process.execPath, [
          fileURLToPath(import.meta.url),
          '--peak',
          mode,
        ])
      )
    );
    return {
      input: input.name,
      mode,
      addedPeakMiB: summary(
        samples.map((sample) => sample.peak - sample.before)
      ),
      samples,
    };
  });
}

const inputs = fixtures();
resetOutput();

if (process.argv[2] === '--peak') {
  const before = vm('VmRSS');
  await PEAK_JOBS[process.argv[3]](inputs[0]);
  console.log(JSON.stringify({ before, peak: vm('VmHWM') }));
} else {
  const report = {
    environment: {
      ...environment(),
      skiaMilestone: native.skiaMilestone,
      addonCompiler: `g++ ${native.compiler} -O2`,
      jpegJs: require('jpeg-js/package.json').version,
    },
    settings: {
      QUALITY,
      WARMUP,
      ITERATIONS,
      FRAME_ITERATIONS,
      BATCH_ITERATIONS,
      RSS_ITERATIONS,
      frameMs: FRAME,
      units: 'milliseconds, unless named otherwise',
    },
    inputs: inputs.map(({ path, ...input }) => input),
    single: await single(inputs),
    frames: await frames(inputs[0]),
    batches: await batches(inputs[0]),
    stages: stages(inputs),
    peakMemory: peakMemory(inputs[0]),
  };
  report.environment.loadAverageAtEnd = os.loadavg();

  const file =
    process.argv[2] ??
    fileURLToPath(new URL('./results/node.json', import.meta.url));
  writeFileSync(file, `${JSON.stringify(report, null, 1)}\n`);

  const f = (value) => value.toFixed(value < 1 ? 3 : 1);
  console.log(JSON.stringify(report.environment, null, 1));
  console.log(JSON.stringify(report.inputs));
  for (const section of [
    'single',
    'frames',
    'batches',
    'stages',
    'peakMemory',
  ]) {
    console.log(`\n${section}`);
    for (const { samples, ...row } of report[section]) {
      console.log(
        Object.entries(row)
          .map(([key, value]) =>
            value?.median === undefined
              ? value
              : `${key} ${f(value.median)} [${f(value.min)}..${f(value.max)}]`
          )
          .join(' | ')
      );
    }
  }
}
