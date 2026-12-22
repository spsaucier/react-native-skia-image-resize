// The same job in plain JavaScript: jpeg-js decode, an area-average downscale,
// jpeg-js encode. Runs in Node and, bundled by hermes.mjs, in the Hermes shell.
// `now` returns milliseconds. EXIF and file I/O are not included.
function jsResize(jpeg, bytes, maxWidth, maxHeight, quality, now) {
  const start = now();
  const image = jpeg.decode(bytes, {
    useTArray: true,
    maxMemoryUsageInMB: 4096,
  });
  const decoded = now();
  const { width, height, data } = image;
  let outWidth = width;
  let outHeight = height;
  if (width > maxWidth || height > maxHeight) {
    if (maxWidth * height <= maxHeight * width) {
      outWidth = maxWidth;
      outHeight = Math.max(1, Math.floor((height * maxWidth) / width));
    } else {
      outWidth = Math.max(1, Math.floor((width * maxHeight) / height));
      outHeight = maxHeight;
    }
  }
  const out = new Uint8Array(outWidth * outHeight * 4);
  for (let y = 0; y < outHeight; y++) {
    const y0 = Math.floor((y * height) / outHeight);
    const y1 = Math.max(y0 + 1, Math.floor(((y + 1) * height) / outHeight));
    for (let x = 0; x < outWidth; x++) {
      const x0 = Math.floor((x * width) / outWidth);
      const x1 = Math.max(x0 + 1, Math.floor(((x + 1) * width) / outWidth));
      let r = 0;
      let g = 0;
      let b = 0;
      for (let sy = y0; sy < y1; sy++) {
        for (let sx = x0; sx < x1; sx++) {
          const i = (sy * width + sx) * 4;
          r += data[i];
          g += data[i + 1];
          b += data[i + 2];
        }
      }
      const n = (y1 - y0) * (x1 - x0);
      const o = (y * outWidth + x) * 4;
      out[o] = r / n;
      out[o + 1] = g / n;
      out[o + 2] = b / n;
      out[o + 3] = 255;
    }
  }
  const scaled = now();
  const encoded = jpeg.encode(
    { width: outWidth, height: outHeight, data: out },
    quality
  );
  const end = now();
  return {
    width: outWidth,
    height: outHeight,
    bytes: encoded.data,
    decode: decoded - start,
    scale: scaled - decoded,
    encode: end - scaled,
    total: end - start,
  };
}

if (typeof module !== 'undefined') {
  module.exports = jsResize;
}
