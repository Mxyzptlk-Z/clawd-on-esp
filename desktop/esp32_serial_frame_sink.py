#!/usr/bin/env python3
"""Forward Clawd frame packets over USB first, with WLAN fallback.

The desktop sends one framed byte stream to this process over stdin.  The
process chooses one device transport at a time.  In ``auto`` mode USB is
preferred whenever the ESP32-S3 CDC port is present.  When USB disappears, a
TCP connection to the board's WLAN control port is used until USB returns.
"""
from __future__ import annotations

import argparse
import os
import re
import socket
import sys
import threading
import time
from typing import Any

import serial
from serial.tools import list_ports

HEADER = 24
MAGIC = b"\xca\xfe"
MAX_PAYLOAD = 1024 * 1024
ACK_PREFIX = "@FRAME_ACK|"
TRANSPORT_PREFIX = "@FRAME_TRANSPORT|"
TOUCH_PREFIX = "@TOUCH|"
BUTTON_PREFIX = "@BUTTON|"
ACK_TIMEOUT_SECONDS = 1.5
MAX_RETRIES = 2
WRITE_CHUNK_BYTES = 262144
WRITE_CHUNK_PAUSE_SECONDS = 0.0
RECONNECT_INTERVAL_SECONDS = 0.75
USB_PROBE_INTERVAL_SECONDS = 0.75
AUTO_PORT = "auto"
TRANSPORT_USB = "usb"
TRANSPORT_WLAN = "wlan"
TRANSPORT_AUTO = "auto"


def resolve_serial_port(requested: str) -> str | None:
    """Resolve an explicit port or find the ESP32-S3 USB CDC port."""
    if requested and requested.lower() != AUTO_PORT:
        return requested
    candidates = []
    for port in list_ports.comports():
        device = port.device or ""
        description = (port.description or "").lower()
        hwid = (port.hwid or "").lower()
        is_esp32 = (
            (port.vid == 0x303A and port.pid == 0x1001)
            or "esp32" in description
            or "303a:1001" in hwid
        )
        is_usb_serial = device.startswith(
            ("/dev/cu.usbmodem", "/dev/ttyACM", "/dev/cu.usbserial", "/dev/ttyUSB")
        )
        if is_esp32:
            candidates.insert(0, device)
        elif is_usb_serial:
            candidates.append(device)
    return candidates[0] if candidates else None


def read_exact(size: int) -> bytes:
    out = bytearray()
    while len(out) < size:
        chunk = sys.stdin.buffer.read(size - len(out))
        if not chunk:
            return b""
        out.extend(chunk)
    return bytes(out)


def packet_sequence(packet: bytes) -> int:
    return int.from_bytes(packet[4:8], "little") if len(packet) >= HEADER else 0


class FrameTransport:
    def __init__(
        self,
        port: str,
        baud: int,
        mode: str = TRANSPORT_USB,
        host: str | None = None,
        tcp_port: int = 23335,
    ) -> None:
        self.requested_port = port
        self.port = port
        self.baud = baud
        self.mode = mode if mode in {TRANSPORT_AUTO, TRANSPORT_USB, TRANSPORT_WLAN} else TRANSPORT_USB
        self.host = host or ""
        self.tcp_port = tcp_port
        self.learned_wlan_host = ""
        self.last_wait_log_at = 0.0
        self.last_wlan_error_at = 0.0
        self.condition = threading.Condition()
        self.resource_lock = threading.Lock()
        self.ser: serial.Serial | None = None
        self.sock: socket.socket | None = None
        self.pending: tuple[bytes, int] | None = None
        self.in_flight: dict[str, Any] | None = None
        self.connected = False
        self.active_transport: str | None = None
        # The first packet after startup or transport switch must be a full
        # frame. Delta packets refer to the framebuffer at the other endpoint.
        self.require_full_frame = True
        self.stopped = False
        self.sender = threading.Thread(target=self._send_loop, name="esp32-frame-sender", daemon=True)
        self.connector = threading.Thread(target=self._connect_loop, name="esp32-frame-connector", daemon=True)
        self.reader = threading.Thread(target=self._read_loop, name="esp32-device-reader", daemon=True)
        self.sender.start()
        self.connector.start()
        self.reader.start()

    def _emit_transport(self, state: str, detail: str = "") -> None:
        # Electron clears its delta base whenever the active device transport
        # changes.  The next captured frame is therefore always complete.
        print(f"{TRANSPORT_PREFIX}{state}|{detail}", flush=True)

    def _set_connected(self, kind: str, resource: Any, detail: str) -> None:
        with self.condition:
            if self.stopped:
                self._close_resource(kind, resource)
                return
            with self.resource_lock:
                if kind == TRANSPORT_USB:
                    self.ser = resource
                    self.sock = None
                else:
                    self.sock = resource
                    self.ser = None
            self.connected = True
            self.active_transport = kind
            self.condition.notify_all()
        print(f"[esp32-sink] connected {kind} {detail}", file=sys.stderr, flush=True)
        self._emit_transport("connected", kind)

    def _close_resource(self, kind: str | None, resource: Any | None = None) -> None:
        if resource is None:
            return
        try:
            resource.close()
        except Exception:
            pass

    def _disconnect(self, reason: str, expected_transport: str | None = None) -> None:
        with self.condition:
            current = self.active_transport
            if expected_transport and current != expected_transport:
                return
            was_connected = self.connected
            self.connected = False
            self.active_transport = None
            # A packet encoded as a delta is only valid against the framebuffer
            # at the transport that just disappeared.
            self.pending = None
            self.in_flight = None
            self.require_full_frame = True
            with self.resource_lock:
                ser = self.ser
                sock = self.sock
                self.ser = None
                self.sock = None
            self.condition.notify_all()
        self._close_resource(TRANSPORT_USB, ser)
        self._close_resource(TRANSPORT_WLAN, sock)
        if was_connected:
            detail = current or "unknown"
            print(f"[esp32-sink] disconnected {detail}: {reason}", file=sys.stderr, flush=True)
            self._emit_transport("disconnected", detail)

    def _open_usb(self) -> tuple[str, Any, str] | None:
        resolved_port = resolve_serial_port(self.requested_port)
        if resolved_port is None:
            return None
        try:
            ser = serial.Serial(resolved_port, self.baud, timeout=0, write_timeout=10)
            self.port = resolved_port
            return TRANSPORT_USB, ser, f"{resolved_port} @ {self.baud}"
        except Exception as exc:
            now = time.monotonic()
            if now - self.last_wait_log_at >= 5.0:
                print(f"[esp32-sink] waiting for {resolved_port}: {exc}", file=sys.stderr, flush=True)
                self.last_wait_log_at = now
            return None

    def _wlan_hosts(self) -> list[str]:
        hosts: list[str] = []
        for candidate in (self.learned_wlan_host, self.host):
            candidate = str(candidate or "").strip()
            if candidate and candidate not in hosts:
                hosts.append(candidate)
        return hosts

    def _open_wlan(self) -> tuple[str, Any, str] | None:
        hosts = self._wlan_hosts()
        if not hosts:
            return None
        last_error: Exception | None = None
        for host in hosts:
            try:
                sock = socket.create_connection((host, self.tcp_port), timeout=2.0)
                sock.settimeout(0.25)
                try:
                    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                except OSError:
                    pass
                if host != self.learned_wlan_host and host != self.host:
                    self.learned_wlan_host = host
                return TRANSPORT_WLAN, sock, f"{host}:{self.tcp_port}"
            except Exception as exc:
                last_error = exc
        now = time.monotonic()
        if now - self.last_wlan_error_at >= 5.0:
            print(
                f"[esp32-sink] waiting for WLAN {','.join(hosts)}:{self.tcp_port}: {last_error}",
                file=sys.stderr,
                flush=True,
            )
            self.last_wlan_error_at = now
        return None

    def _activate_candidate(self, candidate: tuple[str, Any, str]) -> None:
        kind, resource, detail = candidate
        with self.condition:
            old = self.active_transport
        if old:
            self._disconnect(f"switching to {kind}", expected_transport=old)
        self._set_connected(kind, resource, detail)

    def _connect_loop(self) -> None:
        while True:
            with self.condition:
                if self.stopped:
                    return
                active = self.active_transport

            # USB is preferred in auto mode.  Probe for it even while WLAN is
            # active so reconnecting the cable automatically switches back.
            if self.mode in {TRANSPORT_AUTO, TRANSPORT_USB}:
                if active != TRANSPORT_USB:
                    candidate = self._open_usb()
                    if candidate:
                        self._activate_candidate(candidate)
                        time.sleep(RECONNECT_INTERVAL_SECONDS)
                        continue

            with self.condition:
                active = self.active_transport
            if active is None and self.mode in {TRANSPORT_AUTO, TRANSPORT_WLAN}:
                candidate = self._open_wlan()
                if candidate:
                    self._activate_candidate(candidate)
                    time.sleep(RECONNECT_INTERVAL_SECONDS)
                    continue

            time.sleep(USB_PROBE_INTERVAL_SECONDS)

    def submit(self, packet: bytes) -> None:
        seq = packet_sequence(packet)
        is_full = len(packet) >= 4 and packet[3] == 1
        with self.condition:
            if self.require_full_frame and not is_full:
                print(f"@FRAME_ACK|{seq}|reset", flush=True)
                return
            if is_full:
                self.require_full_frame = False
            # The newest capture is always the most useful. A frame already on
            # the wire remains intact until the active device acknowledges it.
            self.pending = (packet, seq)
            self.condition.notify_all()

    def acknowledge(self, seq: int, status: str) -> None:
        with self.condition:
            if self.in_flight is not None and self.in_flight["seq"] == seq:
                self.in_flight["ack"] = status
                self.condition.notify_all()

    def _current_resource(self) -> tuple[str | None, Any | None]:
        with self.resource_lock:
            if self.active_transport == TRANSPORT_USB:
                return TRANSPORT_USB, self.ser
            if self.active_transport == TRANSPORT_WLAN:
                return TRANSPORT_WLAN, self.sock
            return None, None

    def _write_packet(self, packet: bytes, kind: str) -> None:
        with self.resource_lock:
            resource = self.ser if kind == TRANSPORT_USB else self.sock
        if resource is None:
            raise OSError("device transport is not connected")
        if kind == TRANSPORT_USB:
            for offset in range(0, len(packet), WRITE_CHUNK_BYTES):
                resource.write(packet[offset : offset + WRITE_CHUNK_BYTES])
                time.sleep(WRITE_CHUNK_PAUSE_SECONDS)
            resource.flush()
        else:
            resource.sendall(packet)

    def _send_loop(self) -> None:
        while True:
            with self.condition:
                while not self.stopped and (
                    self.in_flight is not None
                    or self.pending is None
                    or not self.connected
                ):
                    self.condition.wait()
                if self.stopped:
                    return
                packet, seq = self.pending
                self.pending = None
                kind = self.active_transport
                self.in_flight = {"packet": packet, "seq": seq, "ack": None, "transport": kind}

            if not kind:
                with self.condition:
                    self.in_flight = None
                continue

            for attempt in range(MAX_RETRIES + 1):
                try:
                    self._write_packet(packet, kind)
                except Exception as exc:
                    self._disconnect(str(exc), expected_transport=kind)
                    break

                with self.condition:
                    deadline = time.monotonic() + ACK_TIMEOUT_SECONDS
                    while (
                        not self.stopped
                        and self.in_flight is not None
                        and self.in_flight["seq"] == seq
                        and self.in_flight["ack"] is None
                    ):
                        remaining = deadline - time.monotonic()
                        if remaining <= 0:
                            break
                        self.condition.wait(timeout=remaining)
                    if self.in_flight is None or self.in_flight.get("seq") != seq:
                        # A transport switch already invalidated this packet.
                        break
                    ack = self.in_flight["ack"]
                    if ack is not None:
                        if ack != "ok":
                            print(
                                f"[esp32-sink] frame seq={seq} acknowledged as {ack}",
                                file=sys.stderr,
                                flush=True,
                            )
                        self.in_flight = None
                        self.condition.notify_all()
                        break

                if attempt < MAX_RETRIES:
                    print(
                        f"[esp32-sink] retrying frame seq={seq} attempt={attempt + 2}",
                        file=sys.stderr,
                        flush=True,
                    )
                else:
                    print(
                        f"[esp32-sink] dropping frame seq={seq} after ACK timeout",
                        file=sys.stderr,
                        flush=True,
                    )
                    print(f"@FRAME_ACK|{seq}|timeout", flush=True)
                    with self.condition:
                        if self.in_flight is not None and self.in_flight.get("seq") == seq:
                            self.in_flight = None
                        self.condition.notify_all()

    def _handle_line_data(self, line_buffer: bytearray, data: bytes) -> None:
        line_buffer.extend(data)
        while True:
            newline = line_buffer.find(b"\n")
            if newline < 0:
                return
            line = bytes(line_buffer[:newline]).rstrip(b"\r")
            del line_buffer[: newline + 1]
            text = line.decode("utf-8", errors="replace")
            wifi_match = re.search(
                r"\[wifi\] connected, IP ([0-9.]+), control tcp://[^:| ]+:(\d+)",
                text,
            )
            if wifi_match:
                learned_host = wifi_match.group(1)
                learned_port = int(wifi_match.group(2))
                with self.condition:
                    self.learned_wlan_host = learned_host
                    self.tcp_port = learned_port
                print(
                    f"[esp32-sink] learned WLAN endpoint {learned_host}:{learned_port}",
                    file=sys.stderr,
                    flush=True,
                )
            if text.startswith(ACK_PREFIX):
                fields = text.split("|", 2)
                if len(fields) == 3:
                    try:
                        ack_seq = int(fields[1])
                        ack_status = fields[2]
                        self.acknowledge(ack_seq, ack_status)
                        print(f"@FRAME_ACK|{ack_seq}|{ack_status}", flush=True)
                        continue
                    except ValueError:
                        pass
            if text.startswith(TOUCH_PREFIX):
                fields = text.split("|")
                if len(fields) == 5 and fields[1] in {"drag-start", "drag-move", "drag-end"} \
                        and fields[2] in {"left", "right", "none"}:
                    try:
                        int(fields[3])
                        int(fields[4])
                    except ValueError:
                        pass
                    else:
                        print(text, flush=True)
                        continue
            if text.startswith(BUTTON_PREFIX):
                fields = text.split("|")
                if len(fields) == 3 and fields[1] in {"short", "double", "long-start", "long-end"} \
                        and fields[2] in {"left", "right", "annoyed", "jump", "drag", "none"}:
                    print(text, flush=True)
                    continue
            if text:
                print(text, file=sys.stderr, flush=True)

    def _read_loop(self) -> None:
        line_buffer = bytearray()
        last_kind: str | None = None
        while True:
            with self.condition:
                if self.stopped:
                    return
            kind, resource = self._current_resource()
            if resource is None:
                time.sleep(0.05)
                continue
            if kind != last_kind:
                line_buffer.clear()
                last_kind = kind
            try:
                if kind == TRANSPORT_USB:
                    # pyserial's timed read waits for the entire requested
                    # length. ACK lines are much shorter than 512 bytes, so
                    # that used to add a fixed 50 ms delay to every frame.
                    waiting = resource.in_waiting
                    if waiting <= 0:
                        time.sleep(0.001)
                        continue
                    data = resource.read(min(waiting, 512))
                    if not data:
                        continue
                else:
                    data = resource.recv(512)
                    if not data:
                        raise OSError("WLAN connection closed")
                self._handle_line_data(line_buffer, data)
            except socket.timeout:
                continue
            except Exception as exc:
                self._disconnect(str(exc), expected_transport=kind)
                line_buffer.clear()
                last_kind = None
                time.sleep(0.05)

    def close(self) -> None:
        with self.condition:
            self.stopped = True
            self.pending = None
            self.in_flight = None
            self.condition.notify_all()
        with self.resource_lock:
            ser = self.ser
            sock = self.sock
            self.ser = None
            self.sock = None
        self._close_resource(TRANSPORT_USB, ser)
        self._close_resource(TRANSPORT_WLAN, sock)
        for thread in (self.sender, self.connector, self.reader):
            thread.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--serial", default=os.environ.get("CLAWD_ESP32_SERIAL", AUTO_PORT))
    parser.add_argument("--baud", type=int, default=int(os.environ.get("CLAWD_ESP32_BAUD", "8000000")))
    parser.add_argument(
        "--transport",
        choices=(TRANSPORT_AUTO, TRANSPORT_USB, TRANSPORT_WLAN),
        default=os.environ.get("CLAWD_ESP32_TRANSPORT", TRANSPORT_USB),
        help="active device link, or auto for USB-preferred WLAN fallback",
    )
    parser.add_argument("--host", default=os.environ.get("CLAWD_ESP32_HOST", ""))
    parser.add_argument("--port", type=int, default=int(os.environ.get("CLAWD_ESP32_PORT", "23335")))
    args = parser.parse_args()

    transport = FrameTransport(
        args.serial,
        args.baud,
        mode=args.transport,
        host=args.host,
        tcp_port=args.port,
    )
    print(
        f"[esp32-sink] mode={args.transport} usb={args.serial} "
        f"wlan={(args.host + ':' + str(args.port)) if args.host else 'disabled'}",
        file=sys.stderr,
        flush=True,
    )
    try:
        while True:
            first = read_exact(2)
            if not first:
                return 0
            if first != MAGIC:
                continue
            rest = read_exact(HEADER - 2)
            if not rest:
                return 0
            header = first + rest
            payload_len = int.from_bytes(header[16:20], "little")
            if payload_len > MAX_PAYLOAD:
                print(f"[esp32-sink] invalid payload length {payload_len}", file=sys.stderr, flush=True)
                continue
            payload = read_exact(payload_len)
            if len(payload) != payload_len:
                return 0
            transport.submit(header + payload)
    except KeyboardInterrupt:
        return 0
    finally:
        transport.close()


if __name__ == "__main__":
    raise SystemExit(main())
