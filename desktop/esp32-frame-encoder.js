"use strict";

const zlib = require("node:zlib");

const FRAME_WIDTH = 480;
const FRAME_HEIGHT = 480;
const MAGIC0 = 0xca;
const MAGIC1 = 0xfe;
const VERSION = 1;
const TYPE_RLE_RGB565 = 1;
const TYPE_RLE_RGB565_DELTA = 2;
const HEADER_BYTES = 24;
const DEFAULT_MIN_ALPHA = 4;
// The desktop pet window is 260x260 and the SVG is intentionally positioned
// low inside that transparent window. After rasterizing to 480x480, this
// stable translation places the original window geometry in the center of the
// AMOLED. It must stay fixed across frames so animation bounds do not change
// the apparent scale.
const DEFAULT_CONTENT_OFFSET_X = 0;
const DEFAULT_CONTENT_OFFSET_Y = -96;

function rgb565FromBgra(bitmap, offset) {
  const b = bitmap[offset];
  const g = bitmap[offset + 1];
  const r = bitmap[offset + 2];
  const a = bitmap[offset + 3];
  if (a === 0) return 0;

  // Electron gives us BGRA pixels. The pet window is transparent, so every
  // source pixel must be composited against the ESP32's black background
  // before RGB565 quantization. Using the source RGB directly for a
  // semi-transparent edge creates coloured halos around the pet.
  const rr = Math.round((r * a) / 255);
  const gg = Math.round((g * a) / 255);
  const bb = Math.round((b * a) / 255);
  return ((rr >> 3) << 11) | ((gg >> 2) << 5) | (bb >> 3);
}

function crc32(buffer) {
  let crc = 0xffffffff;
  for (const byte of buffer) {
    crc ^= byte;
    for (let i = 0; i < 8; i++) {
      crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function buildPacket({ seq, x, y, width, height, payload, type = TYPE_RLE_RGB565 }) {
  const header = Buffer.alloc(HEADER_BYTES);
  header[0] = MAGIC0;
  header[1] = MAGIC1;
  header[2] = VERSION;
  header[3] = type;
  header.writeUInt32LE(seq >>> 0, 4);
  header.writeUInt16LE(x, 8);
  header.writeUInt16LE(y, 10);
  header.writeUInt16LE(width, 12);
  header.writeUInt16LE(height, 14);
  header.writeUInt32LE(payload.length, 16);
  header.writeUInt32LE(crc32(payload), 20);
  return Buffer.concat([header, payload]);
}

function encodePixels(pixels, x, y, width, height, seq, type = TYPE_RLE_RGB565) {
  if (width <= 0 || height <= 0) return null;
  // A run is four bytes. One contiguous buffer avoids thousands of short-lived
  // Buffer objects when an animated pixel-art frame has many colour changes.
  const payload = Buffer.allocUnsafe(width * height * 4 + 4);
  let payloadLength = 0;
  let last = 0;
  let run = 0;
  const flush = () => {
    while (run > 0) {
      const count = Math.min(run, 0xffff);
      payload.writeUInt16LE(count, payloadLength);
      payload.writeUInt16LE(last, payloadLength + 2);
      payloadLength += 4;
      run -= count;
    }
  };
  for (let row = 0; row < height; row++) {
    const offset = ((y + row) * FRAME_WIDTH + x) * 2;
    for (let col = 0; col < width; col++) {
      const pixelOffset = offset + col * 2;
      const color = pixels[pixelOffset] | (pixels[pixelOffset + 1] << 8);
      if (run > 0 && last === color) {
        run++;
      } else {
        flush();
        last = color;
        run = 1;
      }
    }
  }
  flush();
  return buildPacket({
    seq, x, y, width, height,
    payload: payload.subarray(0, payloadLength),
    type,
  });
}

function findChangedBounds(currentPixels, previousPixels) {
  if (!previousPixels || previousPixels.length !== currentPixels.length) {
    return { x: 0, y: 0, width: FRAME_WIDTH, height: FRAME_HEIGHT };
  }
  let minX = FRAME_WIDTH;
  let minY = FRAME_HEIGHT;
  let maxX = -1;
  let maxY = -1;
  for (let y = 0; y < FRAME_HEIGHT; y++) {
    const rowOffset = y * FRAME_WIDTH * 2;
    for (let x = 0; x < FRAME_WIDTH; x++) {
      const offset = rowOffset + x * 2;
      if (currentPixels[offset] === previousPixels[offset]
        && currentPixels[offset + 1] === previousPixels[offset + 1]) continue;
      if (x < minX) minX = x;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;
    }
  }
  if (maxX < 0) return null;
  return { x: minX, y: minY, width: maxX - minX + 1, height: maxY - minY + 1 };
}

function encodeSparseDeltaPixels(pixels, previousPixels, bounds, seq) {
  // Every changed pixel needs at most four bytes, and every unchanged run needs
  // at most two. This upper bound keeps the encoder allocation-free per run.
  const payload = Buffer.allocUnsafe(bounds.width * bounds.height * 4 + 4);
  let payloadLength = 0;
  let skip = 0;
  let color = 0;
  let run = 0;
  const flushSkip = () => {
    while (skip > 0) {
      const count = Math.min(skip, 0x7fff);
      payload.writeUInt16LE(count | 0x8000, payloadLength);
      payloadLength += 2;
      skip -= count;
    }
  };
  const flushRun = () => {
    if (run <= 0) return;
    flushSkip();
    let remaining = run;
    while (remaining > 0) {
      const count = Math.min(remaining, 0x7fff);
      payload.writeUInt16LE(count, payloadLength);
      payload.writeUInt16LE(color, payloadLength + 2);
      payloadLength += 4;
      remaining -= count;
    }
    run = 0;
  };
  for (let row = 0; row < bounds.height; row++) {
    const rowOffset = (bounds.y + row) * FRAME_WIDTH * 2;
    for (let col = 0; col < bounds.width; col++) {
      const offset = rowOffset + (bounds.x + col) * 2;
      const same = pixels[offset] === previousPixels[offset]
        && pixels[offset + 1] === previousPixels[offset + 1];
      if (same) {
        flushRun();
        skip++;
        continue;
      }
      const nextColor = pixels[offset] | (pixels[offset + 1] << 8);
      if (run > 0 && nextColor !== color) flushRun();
      color = nextColor;
      run++;
    }
  }
  flushRun();
  flushSkip();
  const rawPayload = payload.subarray(0, payloadLength);
  // Deflate is useful for large animated regions with repeated background and
  // colour runs. Keep the original sparse format when compression would add
  // bytes, so tiny changes stay on the lowest-latency path.
  if (rawPayload.length >= 256) {
    const compressed = zlib.deflateRawSync(rawPayload, { level: 1 });
    if (compressed.length + 4 < rawPayload.length) {
      const deflated = Buffer.allocUnsafe(compressed.length + 4);
      deflated.writeUInt32LE(rawPayload.length, 0);
      compressed.copy(deflated, 4);
      return buildPacket({
        seq,
        x: bounds.x,
        y: bounds.y,
        width: bounds.width,
        height: bounds.height,
        payload: deflated,
        type: 3,
      });
    }
  }
  return buildPacket({
    seq,
    x: bounds.x,
    y: bounds.y,
    width: bounds.width,
    height: bounds.height,
    payload: rawPayload,
    type: TYPE_RLE_RGB565_DELTA,
  });
}

function encodeFramePixels(pixels, seq, options = {}) {
  const previousPixels = options.previousPixels || null;
  const delta = options.delta === true && previousPixels;
  const bounds = delta ? findChangedBounds(pixels, previousPixels) : {
    x: 0,
    y: 0,
    width: FRAME_WIDTH,
    height: FRAME_HEIGHT,
  };
  if (!bounds) return null;
  if (delta) return encodeSparseDeltaPixels(pixels, previousPixels, bounds, seq);
  return encodePixels(pixels, bounds.x, bounds.y, bounds.width, bounds.height, seq, TYPE_RLE_RGB565);
}

function imageToPixelBuffer(image, options = {}) {
  if (!image || typeof image.resize !== "function") return null;
  const quality = options.quality || "best";
  const resized = image.resize({ width: FRAME_WIDTH, height: FRAME_HEIGHT, quality });
  const bitmap = resized.toBitmap();
  const size = resized.getSize();
  if (size.width !== FRAME_WIDTH || size.height !== FRAME_HEIGHT || bitmap.length < FRAME_WIDTH * FRAME_HEIGHT * 4) {
    return null;
  }

  const offsetX = Number.isFinite(options.contentOffsetX)
    ? Math.round(options.contentOffsetX)
    : DEFAULT_CONTENT_OFFSET_X;
  const offsetY = Number.isFinite(options.contentOffsetY)
    ? Math.round(options.contentOffsetY)
    : DEFAULT_CONTENT_OFFSET_Y;
  const centeredPixels = Buffer.alloc(FRAME_WIDTH * FRAME_HEIGHT * 2);
  const minAlpha = Number.isFinite(options.minAlpha)
    ? Math.max(0, Math.min(255, Math.round(options.minAlpha)))
    : DEFAULT_MIN_ALPHA;

  // Convert and translate in one pass. The previous implementation first made
  // a full RGB565 buffer and then copied it into a second full buffer, doubling
  // the per-frame work and allocation pressure.
  for (let sourceY = 0; sourceY < FRAME_HEIGHT; sourceY++) {
    const targetY = sourceY + offsetY;
    if (targetY < 0 || targetY >= FRAME_HEIGHT) continue;
    const sourceRow = sourceY * FRAME_WIDTH * 4;
    const targetRow = targetY * FRAME_WIDTH * 2;
    for (let sourceX = 0; sourceX < FRAME_WIDTH; sourceX++) {
      const targetX = sourceX + offsetX;
      if (targetX < 0 || targetX >= FRAME_WIDTH) continue;
      const source = sourceRow + sourceX * 4;
      const alpha = bitmap[source + 3];
      if (alpha <= minAlpha) continue;
      const rr = Math.round((bitmap[source + 2] * alpha) / 255);
      const gg = Math.round((bitmap[source + 1] * alpha) / 255);
      const bb = Math.round((bitmap[source] * alpha) / 255);
      const color = ((rr >> 3) << 11) | ((gg >> 2) << 5) | (bb >> 3);
      const target = targetRow + targetX * 2;
      centeredPixels[target] = color & 0xff;
      centeredPixels[target + 1] = color >>> 8;
    }
  }
  return centeredPixels;
}

function imageToPacket(image, seq, options = {}) {
  const pixels = imageToPixelBuffer(image, options);
  if (!pixels) return null;
  return encodeFramePixels(pixels, seq, options);
}

function isFramePacket(value) {
  return Buffer.isBuffer(value) && value.length >= HEADER_BYTES && value[0] === MAGIC0 && value[1] === MAGIC1;
}

module.exports = {
  FRAME_WIDTH,
  FRAME_HEIGHT,
  HEADER_BYTES,
  DEFAULT_CONTENT_OFFSET_X,
  DEFAULT_CONTENT_OFFSET_Y,
  imageToPacket,
  imageToPixelBuffer,
  encodeFramePixels,
  findChangedBounds,
  isFramePacket,
  crc32,
};
