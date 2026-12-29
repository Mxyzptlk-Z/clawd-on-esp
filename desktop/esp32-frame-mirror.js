"use strict";

const { imageToPixelBuffer, encodeFramePixels } = require("./esp32-frame-encoder");

const DEFAULT_INTERVAL_MS = 16;

function createEsp32FrameMirror(options = {}) {
  const getWebContents = options.getWebContents || (() => null);
  const getCaptureRect = options.getCaptureRect || (() => null);
  const isReady = options.isReady || (() => true);
  const intervalMs = Number.isFinite(options.intervalMs) ? Math.max(16, options.intervalMs) : DEFAULT_INTERVAL_MS;
  const log = typeof options.log === "function" ? options.log : () => {};
  const debugTiming = process.env.CLAWD_ESP32_DEBUG_TIMING === "1";
  let active = false;
  let running = false;
  let timer = null;
  let seq = 0;
  let nextCaptureAt = 0;
  let captureCount = 0;
  let sink = typeof options.sendFrame === "function" ? options.sendFrame : null;
  const onFrameAck = typeof options.onFrameAck === "function" ? options.onFrameAck : () => {};
  let committedPixels = null;
  let inFlight = null;
  let needsFullFrame = true;

  function setSink(nextSink) {
    sink = typeof nextSink === "function" ? nextSink : null;
  }

  function schedule(delayMs = intervalMs) {
    if (!active || timer) return;
    timer = setTimeout(() => {
      timer = null;
      void captureOne();
    }, Math.max(0, delayMs));
  }

  async function captureOne() {
    if (!active || running || inFlight) return;
    const now = Date.now();
    if (now < nextCaptureAt) {
      schedule(nextCaptureAt - now);
      return;
    }
    const webContents = getWebContents();
    captureCount++;
    if ((captureCount % 30) === 1) log(`[esp32] capture attempt=${captureCount} ready=${isReady()} wc=${!!webContents} loading=${webContents && typeof webContents.isLoading === "function" ? webContents.isLoading() : "n/a"}`);
    if (!isReady() || !webContents || typeof webContents.capturePage !== "function") {
      schedule();
      return;
    }
    running = true;
    const startedAt = Date.now();
    try {
      const rect = getCaptureRect();
      const captureStartedAt = Date.now();
      const image = await webContents.capturePage(rect || undefined);
      const captureMs = Date.now() - captureStartedAt;
      if ((captureCount % 30) === 0) log(`[esp32] captured ${captureCount} frames size=${JSON.stringify(image.getSize())}`);
      if (!active || !sink || !image) return;
      nextCaptureAt = Date.now() + intervalMs;
      const pixelStartedAt = Date.now();
      const pixels = imageToPixelBuffer(image);
      const pixelMs = Date.now() - pixelStartedAt;
      if (!pixels) return;
      const frameSeq = ++seq;
      const encodeStartedAt = Date.now();
      const packet = encodeFramePixels(pixels, frameSeq, {
        delta: !needsFullFrame,
        previousPixels: committedPixels,
      });
      const encodeMs = Date.now() - encodeStartedAt;
      if (packet && sink) {
        inFlight = { seq: frameSeq, pixels, full: needsFullFrame, sentAt: Date.now() };
        const accepted = sink(packet);
        if (accepted === false) {
          // The serial transport may be between USB disconnect and reconnect.
          // Do not leave the mirror blocked on an ACK for a packet that was
          // never handed to the sink.
          inFlight = null;
          committedPixels = null;
          needsFullFrame = true;
          return;
        }
        if ((captureCount % 30) === 0) log(`[esp32] sent ${needsFullFrame ? "full" : "delta"} frame packet bytes=${packet.length}`);
        if (debugTiming) log(`[esp32-timing] seq=${frameSeq} capture=${captureMs}ms pixels=${pixelMs}ms encode=${encodeMs}ms preSend=${Date.now() - startedAt}ms bytes=${packet.length}`);
      }
    } catch (err) {
      log(`[esp32] frame capture failed: ${err && err.message ? err.message : err}`);
    } finally {
      running = false;
      schedule();
    }
  }

  function handleTransportEvent(state) {
    // USB reconnects can reset the ESP32 framebuffer. Any delta encoded
    // against the old device image is invalid, so the next capture must be a
    // complete frame. Clear in-flight state so capture can resume immediately.
    if (state === "disconnected" || state === "connected") {
      inFlight = null;
      committedPixels = null;
      needsFullFrame = true;
      nextCaptureAt = 0;
      if (active) schedule();
      return true;
    }
    return false;
  }

  function handleFrameAck(frameSeq, status = "ok") {
    if (!inFlight || inFlight.seq !== frameSeq) return false;
    const sent = inFlight;
    inFlight = null;
    if (debugTiming) log(`[esp32-timing] ack seq=${frameSeq} status=${status} wireAndDevice=${sent.sentAt ? Date.now() - sent.sentAt : "n/a"}ms`);
    if (status === "ok") {
      committedPixels = sent.pixels;
      needsFullFrame = false;
    } else {
      needsFullFrame = true;
    }
    onFrameAck(frameSeq, status);
    if (active) schedule(Math.max(0, nextCaptureAt - Date.now()));
    return true;
  }

  function start() {
    active = true;
    nextCaptureAt = 0;
    schedule(0);
    return true;
  }

  function stop() {
    active = false;
    if (timer) {
      clearTimeout(timer);
      timer = null;
    }
  }

  return { start, stop, setSink, handleTransportEvent, handleFrameAck, isActive: () => active, isSubscribed: () => running };
}

module.exports = { createEsp32FrameMirror };
