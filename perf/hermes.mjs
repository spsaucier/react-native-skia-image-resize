// Runs the plain JavaScript resize in the Hermes command-line shell.
// Usage: HERMES=/path/to/hermes node perf/hermes.mjs [output.json]
// The shell comes from https://github.com/facebook/hermes/releases (v0.13.0,
// hermes-cli-linux.tar.gz). It has no file I/O, so the input is embedded.
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import { fileURLToPath } from 'node:url';
import { environment, summary } from './environment.mjs';
import { fixtures } from './fixtures.mjs';

const require = createRequire(import.meta.url);
const hermes = process.env.HERMES;
if (!hermes) {
  throw new Error('Set HERMES to the hermes shell binary');
}
const QUALITY = 90;
const WARMUP = 1;
// Few runs: each takes seconds, and they vary little.
const ITERATIONS = { '12.2 MP': 3, '3.1 MP': 3, '0.8 MP': 5 };

const wrap = (file) =>
  `(function () { var module = { exports: {} };\n${readFileSync(file, 'utf8')}\nreturn module.exports; })()`;
const jpegFile = (name) => require.resolve(`jpeg-js/lib/${name}.js`);

function bundle(input) {
  const hex = readFileSync(input.path).toString('hex');
  return `
var Buffer = { from: function (bytes) { return new Uint8Array(bytes); } };
var jpeg = { decode: ${wrap(jpegFile('decoder'))}, encode: ${wrap(jpegFile('encoder'))} };
var jsResize = ${wrap(require.resolve('./js-resize.cjs'))};
var hex = '${hex}';
var bytes = new Uint8Array(hex.length / 2);
for (var i = 0; i < bytes.length; i++) bytes[i] = parseInt(hex.substr(i * 2, 2), 16);
for (var run = ${-WARMUP}; run < ${ITERATIONS[input.name]}; run++) {
  var result = jsResize(jpeg, bytes, ${input.maxWidth}, ${input.maxHeight}, ${QUALITY}, Date.now);
  result.bytes = result.bytes.length;
  if (run >= 0) print(JSON.stringify(result));
}
`;
}

const report = {
  environment: environment(),
  hermes: execFileSync(hermes, ['--version'], { encoding: 'utf8' })
    .split('\n')
    .map((line) => line.trim())
    .filter((line) => /version/.test(line)),
  jpegJs: require('jpeg-js/package.json').version,
  settings: { QUALITY, WARMUP, ITERATIONS, flags: '-O', units: 'milliseconds' },
  rows: fixtures().map((input) => {
    const script = fileURLToPath(
      new URL(`./build/hermes-${input.width}.bundle`, import.meta.url)
    );
    writeFileSync(script, bundle(input));
    const samples = execFileSync(hermes, ['-O', '-gc-max-heap=3g', script], {
      encoding: 'utf8',
      maxBuffer: 1 << 26,
    })
      .trim()
      .split('\n')
      .map((line) => JSON.parse(line));
    const row = { input: input.name };
    for (const key of ['total', 'decode', 'scale', 'encode']) {
      row[key] = summary(samples.map((sample) => sample[key]));
    }
    console.log(
      input.name,
      ...['total', 'decode', 'scale', 'encode'].map(
        (key) => `${key} ${row[key].median} [${row[key].min}..${row[key].max}]`
      )
    );
    return { ...row, samples };
  }),
};
report.environment.loadAverageAtEnd = os.loadavg();
writeFileSync(
  process.argv[2] ??
    fileURLToPath(new URL('./results/hermes.json', import.meta.url)),
  `${JSON.stringify(report, null, 1)}\n`
);
