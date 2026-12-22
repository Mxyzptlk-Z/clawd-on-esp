#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Clawd-ESP32 桥接脚本（WebSocket 只读模式）
============================================

职责：
  连接 Clawd on Desk 的「局域网审批」(LAN Approval) WebSocket 状态广播接口，
  读取 Codex / Claude Code 等 AI 代理的实时状态，
  映射为状态码后通过 USB 串口发送给 ESP32-S3-Touch-AMOLED-2.16 板子。

原理：
  Clawd 在「设置 → 局域网审批 / LAN Approval → Enable mobile preview」开启后，
  会在局域网开一个 WebSocket 服务（默认端口 23334），广播所有 session 状态。
  本脚本用「配对码」自动完成配对换取 token，再连上 WebSocket，
  取「最高优先级」的状态，转成单字符状态码发串口。

配对流程（已通过源码验证）：
  1. 用配对码连接  ws://host:port/ws?pair=<CODE>&proto=2&cid=c_xxx&mode=pwa
  2. 收到 token_rotate 消息，内含 newToken（32 位 hex）
  3. 用 newToken 连接  ws://host:port/ws?token=<newToken>&proto=2&cid=c_xxx
  4. 收到 snapshot / state / session_deleted 消息

依赖：
  pip install pyserial websocket-client

用法（推荐用配对码，token 会自动换取）：
  python bridge.py --pair P59B-A80W --serial COM3

  或直接用已有 token：
  python bridge.py --token <32位hex> --serial COM3

状态码（与固件约定一致）：
  0=idle 1=thinking 2=working 3=juggling 4=error 5=attention 6=notification 7=sleeping
"""

import sys
import os
import json
import time
import base64
import secrets
import argparse
import threading
import socket

try:
    import serial
except ImportError:
    serial = None

try:
    import websocket  # websocket-client
except ImportError:
    print("[bridge] 缺少 websocket-client，请先安装： pip install websocket-client", file=sys.stderr)
    sys.exit(1)


# ============================================================
# 状态映射（对齐 Clawd 官方 STATE_PRIORITY + 16 种状态）
# ============================================================
# 状态码（与固件约定一致）：
#   0=idle 1=thinking 2=working 3=juggling 4=error 5=attention
#   6=notification 7=sleeping 8=roam 9=yawn a=doze b=collapse
#   c=carry d=sweep e=wake f=dizzy
# 优先级（数字越大优先级越高，对齐 Clawd state-priority.js）：
STATE_PRIORITY = [
    ("error", "4", 8),
    ("notification", "6", 7),
    ("sweeping", "d", 6),
    ("attention", "5", 5),
    ("carrying", "c", 4),
    ("juggling", "3", 4),
    ("executing", "2", 3.5),
    ("working", "2", 3),
    ("thinking", "1", 2),
    ("idle", "0", 1),
    ("roam", "8", 1),
    ("dizzy", "f", 0.5),
    ("yawning", "9", 0.3),
    ("dozing", "a", 0.2),
    ("collapsing", "b", 0.1),
    ("waking", "e", 0.05),
    ("sleeping", "7", 0),
]

STATE_TO_CODE = {state: code for state, code, _ in STATE_PRIORITY}
STATE_TO_PRIORITY = {state: prio for state, _, prio in STATE_PRIORITY}

# working 分层（对齐 Clawd workingTiers：3+ session=搬砖，2=耳机，1=打字）
WORK_TIER_ACTIVE_STATES = {"working", "executing", "thinking", "juggling"}
# juggling 分层（对齐 Clawd jugglingTiers：2+ 子代理=杂耍，1=耳机）


# ============================================================
# 设备发送器
# ============================================================
class SerialSender:
    def __init__(self, port, baud=115200):
        self.port = port
        self.baud = baud
        self.ser = None
        self.lock = threading.Lock()

    def _ensure_open(self):
        if serial is None:
            print("[bridge] USB 模式需要 pyserial，请先安装： pip install pyserial", file=sys.stderr)
            return False
        if self.ser is not None and self.ser.is_open:
            return True
        try:
            self.ser = serial.Serial(self.port, self.baud, timeout=1)
            time.sleep(0.5)
            print(f"[bridge] 串口 {self.port} 已打开", file=sys.stderr)
            return True
        except Exception as e:
            print(f"[bridge] 串口 {self.port} 打开失败: {e}", file=sys.stderr)
            return False

    def send(self, code):
        with self.lock:
            if not self._ensure_open():
                return
            try:
                payload = code if code.endswith("\n") else code + "\n"
                self.ser.write(payload.encode("ascii", errors="ignore"))
                self.ser.flush()
            except Exception:
                self.ser = None


class TcpSender:
    """Send the same newline-delimited Clawd protocol over the board WLAN."""

    def __init__(self, host, port=23335):
        self.host = host
        self.port = port
        self.sock = None
        self.lock = threading.Lock()
        self.last_error_at = 0.0

    def _ensure_open(self):
        if self.sock is not None:
            return True
        try:
            self.sock = socket.create_connection((self.host, self.port), timeout=3)
            self.sock.settimeout(3)
            print(f"[bridge] TCP {self.host}:{self.port} 已连接", file=sys.stderr)
            return True
        except Exception as e:
            now = time.time()
            if now - self.last_error_at > 5:
                print(f"[bridge] TCP {self.host}:{self.port} 连接失败: {e}", file=sys.stderr)
                self.last_error_at = now
            self.sock = None
            return False

    def send(self, code):
        with self.lock:
            if not self._ensure_open():
                return
            try:
                payload = (code if code.endswith("\n") else code + "\n").encode("ascii", errors="ignore")
                self.sock.sendall(payload)
            except Exception as e:
                print(f"[bridge] TCP 发送失败，等待重连: {e}", file=sys.stderr)
                try:
                    self.sock.close()
                except Exception:
                    pass
                self.sock = None


# ============================================================
# 状态聚合器
# ============================================================
class StateAggregator:
    """维护所有 session 的状态，取最高优先级作为全局状态，并推导分层。"""

    def __init__(self):
        self.sessions = {}  # sessionId -> state
        self.lock = threading.Lock()
        self.current_payload = None  # 兼容旧固件的状态码载荷
        self.current_visual = None   # 桌面端当前实际显示的视觉资源

    def apply_snapshot(self, sessions_dict):
        with self.lock:
            self.sessions = {}
            for sid, data in sessions_dict.items():
                if isinstance(data, dict) and "state" in data:
                    self.sessions[sid] = data["state"]
            self._recompute()

    def apply_state(self, session_id, data):
        with self.lock:
            if isinstance(data, dict) and "state" in data:
                self.sessions[session_id] = data["state"]
            self._recompute()

    def remove_session(self, session_id):
        with self.lock:
            self.sessions.pop(session_id, None)
            self._recompute()

    def apply_visual(self, visual):
        with self.lock:
            if not isinstance(visual, dict):
                return None
            state = str(visual.get("state") or "idle")
            file_name = str(visual.get("file") or "")
            source = str(visual.get("source") or "")
            payload = {
                "state": state,
                "file": file_name,
                "source": source,
                "workTier": int(visual.get("workTier") or 0),
                "juggleTier": int(visual.get("juggleTier") or 0),
                "mini": bool(visual.get("mini")),
                "eyeX": float(visual.get("eyeX") or 0),
                "eyeY": float(visual.get("eyeY") or 0),
            }
            if payload == self.current_visual:
                return None
            self.current_visual = payload
            return payload

    def visual_command(self, visual):
        if not visual:
            return None
        state = str(visual.get("state") or "idle").replace("|", "")
        file_name = str(visual.get("file") or "").replace("|", "")
        source = str(visual.get("source") or "").replace("|", "")
        wt = str(int(visual.get("workTier") or 0))
        jt = str(int(visual.get("juggleTier") or 0))
        mini = "1" if visual.get("mini") else "0"
        eye_x = f"{float(visual.get('eyeX') or 0):.2f}"
        eye_y = f"{float(visual.get('eyeY') or 0):.2f}"
        return f"V|{state}|{file_name}|{wt}|{jt}|{mini}|{source}|{eye_x}|{eye_y}"

    def _recompute(self):
        """取最高优先级的状态，并推导 working/juggling 分层。"""
        best_state = "idle"
        best_prio = -999
        if self.sessions:
            for state in self.sessions.values():
                prio = STATE_TO_PRIORITY.get(state, -998)
                if prio > best_prio:
                    best_prio = prio
                    best_state = state

        # 推导分层
        tier = ""
        if best_state == "working" or best_state == "executing":
            # working 分层：活跃 session 数（working/executing/thinking/juggling）
            active = sum(1 for s in self.sessions.values() if s in WORK_TIER_ACTIVE_STATES)
            tier = "1" if active <= 1 else ("2" if active == 2 else "3")
        elif best_state == "juggling":
            # juggling 分层：juggling 状态 session 数（近似子代理数）
            juggle_count = sum(1 for s in self.sessions.values() if s == "juggling")
            tier = "1" if juggle_count <= 1 else "2"

        code = STATE_TO_CODE.get(best_state, "0")
        payload = code + tier  # 例如 "2" + "3" = "23"（working 3层）
        if payload != self.current_payload:
            self.current_payload = payload
            print(f"[bridge] 状态切换 → {payload} ({best_state}{'/'+tier if tier else ''})", file=sys.stderr)


# ============================================================
# Clawd 配对（用配对码换取 token）
# ============================================================
def generate_cid():
    """生成合法 cid：c_ + 22 位 base64url 字符。"""
    raw = secrets.token_bytes(16)
    cid = "c_" + base64.urlsafe_b64encode(raw).decode().rstrip("=")[:22]
    return cid


def pair(host, port, pair_code, use_ssl=False, timeout=15):
    """用配对码完成配对，返回 (token, cid)。失败返回 (None, None)。"""
    scheme = "wss" if use_ssl else "ws"
    cid = generate_cid()
    # 配对码：去横线、转大写
    code = pair_code.upper().replace("-", "")
    url = f"{scheme}://{host}:{port}/ws?pair={code}&proto=2&cid={cid}&mode=pwa"

    print(f"[bridge] 开始配对（code={pair_code}）...", file=sys.stderr)
    token = None
    try:
        ws = websocket.create_connection(url, timeout=timeout)
        ws.settimeout(timeout)
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                msg = ws.recv()
            except Exception:
                break
            try:
                obj = json.loads(msg)
            except Exception:
                continue
            if obj.get("type") == "token_rotate" and obj.get("newToken"):
                token = obj["newToken"]
                print(f"[bridge] 配对成功，获得 token", file=sys.stderr)
                break
        ws.close()
    except Exception as e:
        print(f"[bridge] 配对失败: {e}", file=sys.stderr)

    return (token, cid) if token else (None, None)


# ============================================================
# Clawd WebSocket 连接
# ============================================================
def connect_clawd(host, port, token, cid, serial_sender, use_ssl=False):
    scheme = "wss" if use_ssl else "ws"
    url = f"{scheme}://{host}:{port}/ws?token={token}&proto=2&cid={cid}"

    agg = StateAggregator()
    # 用可变容器保存 token，支持 token_rotate 轮换
    token_box = {"token": token}

    def on_message(ws, message):
        try:
            msg = json.loads(message)
        except Exception:
            return
        mtype = msg.get("type")
        visual_sent = False

        # token 轮换：更新 token 供重连使用
        if mtype == "token_rotate" and msg.get("newToken"):
            token_box["token"] = msg["newToken"]
            print("[bridge] token 已轮换", file=sys.stderr)
            return

        if mtype == "snapshot":
            agg.apply_snapshot(msg.get("sessions", {}))
            visual = agg.apply_visual(msg.get("visual"))
            if visual:
                serial_sender.send(agg.visual_command(visual))
                visual_sent = True
        elif mtype == "visual":
            visual = agg.apply_visual(msg.get("visual"))
            if visual:
                serial_sender.send(agg.visual_command(visual))
                visual_sent = True
        elif mtype == "state":
            agg.apply_state(msg.get("sessionId"), msg.get("data"))
        elif mtype == "session_deleted":
            agg.remove_session(msg.get("sessionId"))

        # 状态变化后发送
        if not visual_sent and agg.current_visual is None and agg.current_payload is not None:
            serial_sender.send(agg.current_payload)

    def on_error(ws, error):
        print(f"[bridge] WebSocket 错误: {error}", file=sys.stderr)

    def on_close(ws, close_code, close_msg):
        print(f"[bridge] WebSocket 关闭 (code={close_code})，5 秒后重连...", file=sys.stderr)

    def on_open(ws):
        print("[bridge] 已连接 Clawd WebSocket，开始接收状态...", file=sys.stderr)

    while True:
        # 若 token 已轮换，用新 token 重连
        url = f"{scheme}://{host}:{port}/ws?token={token_box['token']}&proto=2&cid={cid}"
        try:
            ws = websocket.WebSocketApp(
                url,
                on_message=on_message,
                on_error=on_error,
                on_close=on_close,
                on_open=on_open,
            )
            ws.run_forever(ping_interval=30, ping_timeout=10)
        except Exception as e:
            print(f"[bridge] 连接异常: {e}", file=sys.stderr)
        time.sleep(5)


# ============================================================
# 主入口
# ============================================================
def main():
    parser = argparse.ArgumentParser(description="Clawd-ESP32 桥接脚本（WebSocket 只读模式）")
    parser.add_argument("--host", default="127.0.0.1", help="Clawd WebSocket 主机（默认 127.0.0.1）")
    parser.add_argument("--port", type=int, default=23334, help="Clawd WebSocket 端口（默认 23334）")
    parser.add_argument("--pair", default=None, help="Clawd 配对码（如 P59B-A80W），自动换取 token（推荐）")
    parser.add_argument("--token", default=None, help="Clawd 配对 token（32 位 hex，与 --pair 二选一）")
    parser.add_argument("--serial", default=None, help="ESP32 串口。与 --device-host 二选一")
    parser.add_argument("--device-host", default=None, help="ESP32 的 WLAN 地址或 mDNS 名称，例如 clawd-01e8.local")
    parser.add_argument("--device-port", type=int, default=23335, help="ESP32 WLAN 控制端口（默认 23335）")
    parser.add_argument("--baud", type=int, default=115200, help="串口波特率")
    parser.add_argument("--ssl", action="store_true", help="使用 wss（默认 ws）")
    args = parser.parse_args()

    if not args.pair and not args.token:
        print("[bridge] 错误：必须提供 --pair（配对码）或 --token（token）", file=sys.stderr)
        sys.exit(1)

    print("=" * 50, file=sys.stderr)
    print("Clawd-ESP32 桥接脚本（WebSocket 只读模式）", file=sys.stderr)
    print(f"  Clawd: {args.host}:{args.port}", file=sys.stderr)
    print(f"  串口:   {args.serial}", file=sys.stderr)
    print("=" * 50, file=sys.stderr)

    # 优先用配对码换取 token
    cid = None
    token = args.token
    if args.pair:
        token, cid = pair(args.host, args.port, args.pair, use_ssl=args.ssl)
        if not token:
            print("[bridge] 配对失败，退出。请确认 Clawd 的「局域网审批」已开启、配对码有效。", file=sys.stderr)
            sys.exit(1)
    if cid is None:
        cid = generate_cid()

    if args.device_host:
        device_sender = TcpSender(args.device_host, args.device_port)
        print(f"  设备:   tcp://{args.device_host}:{args.device_port}", file=sys.stderr)
    else:
        if not args.serial:
            print("[bridge] 错误：请提供 --device-host（无线）或 --serial（USB）", file=sys.stderr)
            sys.exit(1)
        device_sender = SerialSender(args.serial, args.baud)
        print(f"  设备:   串口 {args.serial}", file=sys.stderr)
    connect_clawd(args.host, args.port, token, cid, device_sender, use_ssl=args.ssl)


if __name__ == "__main__":
    main()
