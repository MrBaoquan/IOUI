#!/usr/bin/env python3
"""科美伦三自由度平台仿真器（联调/无真机测试用）。

默认按协议角色运行：
  - 在 9601 监听，接收游戏端 A0/A1
  - 主动连接游戏端 9600，按 10Hz 发送 B0

用法:
  python kml_platform_sim.py
  python kml_platform_sim.py --cmd-port 19601 --status-port 19600
  python kml_platform_sim.py --status-mode server   # 平台反向监听 9600

注意: 这是仿真器，不是协议真值。A0 的 pitch/roll -> 三缸换算使用
      一组名义几何（前后臂 300mm、后缸半距 250mm），仅用于产生可见反馈。
"""

from __future__ import annotations

import argparse
import math
import socket
import threading
import time

HOME_MM = 50.0
TRAVEL_LIMIT_MM = 100.0


class PlatformPlant:
    def __init__(self, speed_mm_s: float = 40.0, front_arm_mm: float = 300.0,
                 rear_arm_mm: float = 300.0, half_track_mm: float = 250.0):
        self.speed = max(1.0, speed_mm_s)
        self.front_arm = front_arm_mm
        self.rear_arm = rear_arm_mm
        self.half_track = half_track_mm
        self.heights = [HOME_MM, HOME_MM, HOME_MM]
        self.targets = [HOME_MM, HOME_MM, HOME_MM]
        self.lock = threading.Lock()
        self.last_a0 = None
        self.last_a1 = None

    def set_a0(self, pitch_deg: float, roll_deg: float, z_mm: float) -> None:
        pitch = math.radians(max(-10.0, min(10.0, pitch_deg)))
        roll = math.radians(max(-10.0, min(10.0, roll_deg)))
        z = max(-50.0, min(50.0, z_mm))
        front = HOME_MM + z + math.tan(pitch) * self.front_arm
        rear_left = HOME_MM + z - math.tan(pitch) * self.rear_arm - math.tan(roll) * self.half_track
        rear_right = HOME_MM + z - math.tan(pitch) * self.rear_arm + math.tan(roll) * self.half_track
        with self.lock:
            self.targets = [front, rear_left, rear_right]
            self.last_a0 = (pitch_deg, roll_deg, z_mm)
            self.last_a1 = None

    def set_a1(self, h1: float, h2: float, h3: float) -> None:
        with self.lock:
            self.targets = [h1, h2, h3]
            self.last_a1 = (h1, h2, h3)
            self.last_a0 = None

    def step(self, dt_s: float) -> list[float]:
        max_delta = self.speed * dt_s
        with self.lock:
            for index in range(3):
                current = self.heights[index]
                target = max(0.0, min(TRAVEL_LIMIT_MM, self.targets[index]))
                delta = max(-max_delta, min(max_delta, target - current))
                self.heights[index] = current + delta
            return list(self.heights)


def _read_lines(conn: socket.socket, stop: threading.Event, on_line):
    buffer = b""
    conn.settimeout(0.2)
    while not stop.is_set():
        try:
            data = conn.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            break
        if not data:
            break
        buffer += data
        while b"\n" in buffer:
            raw, buffer = buffer.split(b"\n", 1)
            line = raw.rstrip(b"\r").decode("ascii", "replace")
            if line:
                on_line(line)


def _parse_numbers(line: str, expected: int):
    parts = line.split(",")
    if len(parts) != expected + 1:
        return None
    values = []
    for token in parts[1:]:
        token = token.strip()
        if not token or token.startswith("+"):
            return None
        try:
            values.append(float(token))
        except ValueError:
            return None
    return values


def command_server(plant: PlatformPlant, host: str, port: int, stop: threading.Event):
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((host, port))
    server.listen(4)
    server.settimeout(0.5)
    print(f"[sim] command listening on {host}:{port}")

    while not stop.is_set():
        try:
            conn, addr = server.accept()
        except socket.timeout:
            continue
        except OSError:
            break
        print(f"[sim] command peer {addr}")
        try:
            _read_lines(conn, stop, lambda line: _handle_command(plant, line))
        finally:
            conn.close()
            print("[sim] command peer closed")
    server.close()


def _handle_command(plant: PlatformPlant, line: str):
    upper = line.upper()
    if upper.startswith(":A0,"):
        values = _parse_numbers(line, 3)
        if values:
            print(f"[sim] A0 pitch={values[0]:.2f} roll={values[1]:.2f} z={values[2]:.1f}")
            plant.set_a0(values[0], values[1], values[2])
        else:
            print(f"[sim] bad A0: {line}")
    elif upper.startswith(":A1,"):
        values = _parse_numbers(line, 3)
        if values:
            print(f"[sim] A1 h={values[0]:.1f},{values[1]:.1f},{values[2]:.1f}")
            plant.set_a1(values[0], values[1], values[2])
        else:
            print(f"[sim] bad A1: {line}")
    else:
        print(f"[sim] ignore: {line}")


def status_client(plant: PlatformPlant, host: str, port: int, stop: threading.Event):
    print(f"[sim] status will connect to {host}:{port}")
    while not stop.is_set():
        try:
            conn = socket.create_connection((host, port), timeout=1.0)
        except OSError:
            time.sleep(0.5)
            continue
        print(f"[sim] status peer connected {host}:{port}")
        conn.settimeout(1.0)
        last = time.monotonic()
        try:
            while not stop.is_set():
                now = time.monotonic()
                heights = plant.step(now - last)
                last = now
                conn.sendall(f":B0,{heights[0]:.1f},{heights[1]:.1f},{heights[2]:.1f}\r\n".encode("ascii"))
                time.sleep(0.1)
        except OSError:
            pass
        finally:
            conn.close()
            print("[sim] status peer disconnected")


def status_server(plant: PlatformPlant, host: str, port: int, stop: threading.Event):
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((host, port))
    server.listen(4)
    server.settimeout(0.5)
    print(f"[sim] status listening on {host}:{port}")
    while not stop.is_set():
        try:
            conn, addr = server.accept()
        except socket.timeout:
            continue
        except OSError:
            break
        print(f"[sim] status peer {addr}")
        conn.settimeout(0.5)
        last = time.monotonic()
        try:
            while not stop.is_set():
                now = time.monotonic()
                heights = plant.step(now - last)
                last = now
                conn.sendall(f":B0,{heights[0]:.1f},{heights[1]:.1f},{heights[2]:.1f}\r\n".encode("ascii"))
                time.sleep(0.1)
        except OSError:
            pass
        finally:
            conn.close()
            print("[sim] status peer closed")
    server.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--cmd-port", type=int, default=9601)
    parser.add_argument("--status-host", default="127.0.0.1")
    parser.add_argument("--status-port", type=int, default=9600)
    parser.add_argument("--status-mode", choices=["client", "server"], default="client",
                        help="client=仿真器连接游戏端 9600（协议默认）；server=仿真器监听 9600")
    parser.add_argument("--speed-mm-s", type=float, default=40.0)
    args = parser.parse_args()

    stop = threading.Event()
    plant = PlatformPlant(speed_mm_s=args.speed_mm_s)
    threads = [
        threading.Thread(target=command_server, args=(plant, args.host, args.cmd_port, stop), daemon=True),
        threading.Thread(
            target=status_client if args.status_mode == "client" else status_server,
            args=(plant, args.status_host, args.status_port, stop),
            daemon=True,
        ),
    ]
    for thread in threads:
        thread.start()

    try:
        while True:
            time.sleep(0.5)
    except KeyboardInterrupt:
        print("\n[sim] stop")
        stop.set()


if __name__ == "__main__":
    main()
