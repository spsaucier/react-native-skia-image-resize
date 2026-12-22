// Deterministic synthetic "photos": smooth shapes, hard edges, texture over
// several scales and fine noise, saved as quality 90, 4:2:0 JPEGs without EXIF.
import { existsSync, mkdirSync, statSync } from 'node:fs';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';

const native = createRequire(import.meta.url)('./build/perf.node');
const directory = fileURLToPath(new URL('./build/fixtures/', import.meta.url));

export const SIZES = [
  {
    name: '12.2 MP',
    width: 4032,
    height: 3024,
    maxWidth: 1920,
    maxHeight: 1920,
  },
  {
    name: '3.1 MP',
    width: 2048,
    height: 1536,
    maxWidth: 1024,
    maxHeight: 1024,
  },
  { name: '0.8 MP', width: 1024, height: 768, maxWidth: 512, maxHeight: 512 },
];

function lattice(x, y, seed) {
  let h = (x * 374761393 + y * 668265263 + seed * 1442695041) | 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return ((h ^ (h >>> 16)) >>> 0) / 4294967295;
}

function noise(x, y, seed) {
  const x0 = Math.floor(x);
  const y0 = Math.floor(y);
  const fx = (x - x0) ** 2 * (3 - 2 * (x - x0));
  const fy = (y - y0) ** 2 * (3 - 2 * (y - y0));
  const top = lattice(x0, y0, seed) * (1 - fx) + lattice(x0 + 1, y0, seed) * fx;
  const bottom =
    lattice(x0, y0 + 1, seed) * (1 - fx) + lattice(x0 + 1, y0 + 1, seed) * fx;
  return top * (1 - fy) + bottom * fy;
}

function render(width, height) {
  const pixels = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const u = (x / width) * 4;
      const v = (y / height) * 3;
      let texture = 0;
      for (let octave = 0; octave < 7; octave++) {
        texture +=
          noise(u * 2 ** octave, v * 2 ** octave, octave) / 2 ** octave;
      }
      const ground = v > 1.6 + 0.5 * noise(u * 3, 0, 20);
      const light = ground ? 40 + 70 * texture : 150 + 45 * texture;
      const grain = (lattice(x, y, 40) - 0.5) * (ground ? 44 : 12);
      const i = (y * width + x) * 4;
      pixels[i] = Math.max(
        0,
        Math.min(255, light * (ground ? 1 : 0.8) + grain)
      );
      pixels[i + 1] = Math.max(0, Math.min(255, light * 0.95 + grain));
      pixels[i + 2] = Math.max(
        0,
        Math.min(255, light * (ground ? 0.6 : 1.1) + grain)
      );
      pixels[i + 3] = 255;
    }
  }
  return pixels;
}

export function fixtures() {
  mkdirSync(directory, { recursive: true });
  return SIZES.map((size) => {
    const path = `${directory}${size.width}x${size.height}.jpg`;
    if (!existsSync(path)) {
      native.encodeJpeg(
        render(size.width, size.height),
        size.width,
        size.height,
        90,
        path
      );
    }
    return { ...size, path, fileSize: statSync(path).size };
  });
}
