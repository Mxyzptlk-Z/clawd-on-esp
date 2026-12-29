let _esp32EyeOffsetX = 0;
let _esp32EyeOffsetY = 0;

// Optional USB mirror for the ESP32-S3 display. It is deliberately opt-in so
// ordinary Clawd launches keep their normal resource footprint. The mirror
// subscribes to the pet BrowserWindow's own composited frames, so SVG/SMIL,
// accessories, particles, mini mode, gravity, and eye tracking stay identical.
let _esp32FrameMirror = null;
let _esp32FrameSinkProcess = null;
let _esp32TouchDragActive = false;
let _esp32ButtonLongActive = false;

function handleEsp32TouchEvent(eventName, direction) {
  const event = typeof eventName === "string" ? eventName : "";
  const normalizedDirection = direction === "left" || direction === "right" ? direction : null;
  if (event === "drag-start" || event === "drag-move") {
    const issued = requestDragReaction(normalizedDirection, { external: true });
    if (issued) _esp32TouchDragActive = true;
    return;
  }
  if (event === "drag-end" && _esp32TouchDragActive) {
    _esp32TouchDragActive = false;
    sendRawToRenderer("end-drag-reaction");
  }
}

function endEsp32TouchDrag() {
  if (!_esp32TouchDragActive) return;
  _esp32TouchDragActive = false;
  sendRawToRenderer("end-drag-reaction");
}

function handleEsp32ButtonEvent(eventName, variant) {
  const event = typeof eventName === "string" ? eventName : "";
  const choice = typeof variant === "string" ? variant : "none";
  if (event === "short") {
    const files = {
      left: ["clawd-react-left.svg", 2500],
      right: ["clawd-react-right.svg", 2500],
      annoyed: ["clawd-react-annoyed.svg", 3500],
    };
    const reaction = files[choice] || files.annoyed;
    requestClickReaction(reaction[0], reaction[1]);
    return;
  }
  if (event === "double") {
    requestClickReaction("clawd-react-double-jump.svg", 3500);
    return;
  }
  if (event === "long-start") {
    const issued = requestDragReaction(null, { external: true });
    if (issued) _esp32ButtonLongActive = true;
    return;
  }
  if (event === "long-end" && _esp32ButtonLongActive) {
    _esp32ButtonLongActive = false;
    sendRawToRenderer("end-drag-reaction");
  }
}

function endEsp32ButtonLong() {
  if (!_esp32ButtonLongActive) return;
  _esp32ButtonLongActive = false;
  sendRawToRenderer("end-drag-reaction");
}

function resolveEsp32FrameSink() {
  const candidates = [];
  if (app && app.isPackaged && process.resourcesPath) {
    candidates.push(path.join(process.resourcesPath, "esp32-frame-sink"));
    candidates.push(path.join(process.resourcesPath, "esp32-frame-sink.exe"));
  }
  candidates.push(path.join(__dirname, "..", ".clawd-on-esp", "esp32-frame-sink"));
  candidates.push(path.join(__dirname, "..", ".clawd-on-esp", "esp32-frame-sink.exe"));
  for (const candidate of candidates) {
    try {
      if (fs.existsSync(candidate)) return { command: candidate, args: [] };
    } catch {}
  }

  const script = path.join(__dirname, "..", "tools", "esp32_serial_frame_sink.py");
  const python = process.env.CLAWD_ESP32_PYTHON
    || (process.platform === "win32" ? "python" : "python3");
  return { command: python, args: [script] };
}

function loadEsp32MirrorConfig() {
  const configPath = process.env.CLAWD_ESP32_CONFIG
    || path.join(app.getPath("home"), ".clawd-on-esp", "config.json");
  try {
    const parsed = JSON.parse(fs.readFileSync(configPath, "utf8"));
    return parsed && typeof parsed === "object" ? parsed : {};
  } catch {
    return {};
  }
}

function startEsp32FrameMirrorIfConfigured() {
  const fileConfig = loadEsp32MirrorConfig();
  const transportMode = process.env.CLAWD_ESP32_TRANSPORT || fileConfig.transport || "auto";
  const serialPath = process.env.CLAWD_ESP32_SERIAL || fileConfig.serial || "auto";
  const wlanHost = process.env.CLAWD_ESP32_HOST || fileConfig.host || "";
  const wlanPort = process.env.CLAWD_ESP32_PORT || String(fileConfig.port || "23335");
  if (!serialPath && transportMode === "usb") return false;
  if (!serialPath && transportMode === "auto" && !wlanHost) return false;
  if (transportMode === "wlan" && !wlanHost) return false;
  if (_esp32FrameMirror) return false;
  try {
    const { spawn } = require("node:child_process");
    const sinkRuntime = resolveEsp32FrameSink();
    const sinkArgs = [
      ...sinkRuntime.args,
      "--serial", serialPath,
      "--baud", process.env.CLAWD_ESP32_BAUD || "8000000",
      "--transport", transportMode,
      "--port", wlanPort,
    ];
    if (wlanHost) sinkArgs.push("--host", wlanHost);
    _esp32FrameSinkProcess = spawn(sinkRuntime.command, sinkArgs, {
      stdio: ["pipe", "pipe", "pipe"],
    });
    _esp32FrameSinkProcess.stderr.on("data", (chunk) => console.warn(String(chunk).trimEnd()));
    let sinkStdoutBuffer = "";
    _esp32FrameSinkProcess.stdout.on("data", (chunk) => {
      sinkStdoutBuffer += String(chunk);
      const lines = sinkStdoutBuffer.split(/\r?\n/);
      sinkStdoutBuffer = lines.pop() || "";
      for (const line of lines) {
        const transportMatch = line.match(/^@FRAME_TRANSPORT\|(connected|disconnected)\|?(.*)$/);
        if (transportMatch && _esp32FrameMirror) {
          _esp32FrameMirror.handleTransportEvent(transportMatch[1]);
          if (transportMatch[1] === "disconnected") {
            endEsp32TouchDrag();
            endEsp32ButtonLong();
          }
          continue;
        }
        const touchMatch = line.match(/^@TOUCH\|(drag-start|drag-move|drag-end)\|(left|right|none)\|(-?\d+)\|(-?\d+)$/);
        if (touchMatch) {
          handleEsp32TouchEvent(touchMatch[1], touchMatch[2]);
          continue;
        }
        const buttonMatch = line.match(/^@BUTTON\|(short|double|long-start|long-end)\|(left|right|annoyed|jump|drag|none)$/);
        if (buttonMatch) {
          handleEsp32ButtonEvent(buttonMatch[1], buttonMatch[2]);
          continue;
        }
        const match = line.match(/^@FRAME_ACK\|(\d+)\|([^|]+)$/);
        if (!match || !_esp32FrameMirror) continue;
        _esp32FrameMirror.handleFrameAck(Number(match[1]), match[2]);
      }
    });
    _esp32FrameSinkProcess.on("exit", (code, signal) => {
      console.warn(`Clawd ESP32 frame sink exited code=${code} signal=${signal || ""}`);
      _esp32FrameSinkProcess = null;
    });
    _esp32FrameMirror = createEsp32FrameMirror({
      getWebContents: () => win && !win.isDestroyed() ? win.webContents : null,
      isReady: () => !!(win && !win.isDestroyed() && win.webContents && !win.webContents.isLoading()),
      getCaptureRect: () => {
        if (!win || win.isDestroyed() || typeof win.getContentSize !== "function") return null;
        const [width, height] = win.getContentSize();
        return Number.isFinite(width) && Number.isFinite(height) && width > 0 && height > 0
          ? { x: 0, y: 0, width, height }
          : null;
      },
      intervalMs: Number(process.env.CLAWD_ESP32_FRAME_INTERVAL_MS) || 33,
      log: (message) => console.warn(message),
      sendFrame: (packet) => {
        if (!_esp32FrameSinkProcess || _esp32FrameSinkProcess.killed || !_esp32FrameSinkProcess.stdin.writable) {
          return false;
        }
        try {
          // Writable.write() returning false means backpressure, not failure.
          // The sink still received the packet into its stdin buffer.
          _esp32FrameSinkProcess.stdin.write(packet);
          return true;
        } catch (err) {
          console.warn("Clawd ESP32 frame send failed:", err && err.message);
          return false;
        }
      },
    });
    _esp32FrameMirror.start();
    if (win && win.webContents && typeof win.webContents.once === "function") {
      win.webContents.once("did-finish-load", () => _esp32FrameMirror && _esp32FrameMirror.start());
    }
    console.log(`Clawd ESP32 frame mirror enabled mode=${transportMode} usb=${serialPath} wlan=${wlanHost || "disabled"} sink=${sinkRuntime.command}`);
    return true;
  } catch (err) {
    console.warn("Clawd ESP32 frame mirror failed to start:", err && err.message);
    return false;
  }
}

function stopEsp32FrameMirror() {
  endEsp32TouchDrag();
  if (_esp32FrameMirror) {
    _esp32FrameMirror.stop();
    _esp32FrameMirror = null;
  }
  if (_esp32FrameSinkProcess) {
    try { _esp32FrameSinkProcess.stdin.end(); } catch {}
    try { _esp32FrameSinkProcess.kill(); } catch {}
    _esp32FrameSinkProcess = null;
  }
}
