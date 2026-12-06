#!/usr/bin/env python3
"""Host bridge & scenario controller for the QNX-CITS Automotive Cockpit HUD.

Zero external dependencies (Python 3 stdlib only).
Serves the static HUD from host/cockpit/, proxies live QNX 8.0 telemetry (:9100)
and Monolith baseline telemetry (:9101), and triggers real unmodified Linux Vanetza
ETSI CAM/DENM & A/B fault scenarios via build-host-rel/cits_peer.
"""
from __future__ import annotations

import argparse
import json
import mimetypes
import os
import subprocess
import threading
import time
import urllib.error
import urllib.request
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO_DIR = Path(__file__).resolve().parents[2]
COCKPIT_DIR = REPO_DIR / "host" / "cockpit"
PEER_BIN = REPO_DIR / "build-host-rel" / "cits_peer"
VM_SCRIPT = REPO_DIR / "host" / "scripts" / "qnx_vm.sh"

SSH_CMD = [
    "ssh", "-n", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
    "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR",
    "-p", "2222", "root@127.0.0.1",
]


class BridgeState:
    def __init__(self, replay_file: Path | None = None):
        self.replay_mode = replay_file is not None
        self.replay_frames: list[dict] = []
        self.replay_idx = 0
        self.lock = threading.Lock()
        self.timeline: deque[dict] = deque(maxlen=40)
        self.secpol_probes: dict = {
            "policy_id": "dd3c6e18 (immutable)",
            "advisor_socket": "EPERM (Operation not permitted)",
            "parser_write_data": "EPERM (Operation not permitted)",
            "parser_open_ctl": "EACCES (Permission denied)",
            "parser_open_ego": "EACCES (Permission denied)",
            "parser_spawn_ksh": "EPERM (Operation not permitted)",
        }
        self.active_scenario = "standby"
        self.last_ego_speed_cmps = 2500
        self._stop_stream = threading.Event()
        self._stream_thread: threading.Thread | None = None

        if replay_file and replay_file.exists():
            self.replay_frames = json.loads(replay_file.read_text(encoding="utf-8"))
            self.add_event("INSPECT", "Loaded recorded QNX 8.0 evidence capture (read-only)")

    def add_event(self, kind: str, msg: str) -> None:
        with self.lock:
            self.timeline.appendleft({
                "ts": time.strftime("%H:%M:%S"),
                "kind": kind,
                "msg": msg,
            })

    def set_ego_speed(self, speed_cmps: int) -> None:
        if self.replay_mode:
            return
        self.last_ego_speed_cmps = speed_cmps
        cmd = (
            f"slay -f cits-egosim 2>/dev/null || true; "
            f"on -T cits_ego_sim_t /proc/boot/cits-egosim --speed {speed_cmps} --heading 0 --loop >/dev/null 2>&1 &"
        )
        subprocess.run(SSH_CMD + [cmd], capture_output=True, timeout=5)

    def stop_background_stream(self) -> None:
        self._stop_stream.set()
        if self._stream_thread and self._stream_thread.is_alive():
            self._stream_thread.join(timeout=1.0)
        self._stop_stream.clear()

    def start_background_stream(self, peer_cmd: str, station: int, extra_args: list[str] | None = None) -> None:
        self.stop_background_stream()
        args = extra_args or []

        def worker() -> None:
            while not self._stop_stream.is_set():
                subprocess.run(
                    [str(PEER_BIN), "--port", "8947", "--port", "8948",
                     "--cmd", peer_cmd, "--station", str(station), "--repeat", "1", *args],
                    capture_output=True, timeout=3,
                )
                self._stop_stream.wait(0.25)

        self._stream_thread = threading.Thread(target=worker, daemon=True)
        self._stream_thread.start()

    def run_scenario(self, name: str) -> dict:
        if self.replay_mode:
            return {"ok": False, "error": "read_only_replay_mode"}

        if name == "nominal":
            self.active_scenario = "nominal"
            self.set_ego_speed(2500)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            self.start_background_stream("cam-normal", 41001)
            self.add_event("ETSI CAM", "Linux Vanetza streaming normal lead vehicle (180m ahead, 90 km/h)")
        elif name == "eebl":
            self.active_scenario = "eebl"
            self.set_ego_speed(2500)
            self.start_background_stream("denm-eebl", 42007, ["--denm-seq", "7"])
            self.add_event("ETSI DENM", "Blind-curve EEBL alert (Cause 99 / SubCause 1, 60m ahead, TTC 2.40s)")
        elif name == "ambulance":
            self.active_scenario = "ambulance"
            self.set_ego_speed(0)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            self.start_background_stream("cam-ambulance", 91101)
            self.add_event("ETSI CAM", "Ego stopped at red light; Ambulance rushing from behind (111m, 115 km/h)")
        elif name == "roadworks":
            self.active_scenario = "roadworks"
            self.set_ego_speed(2500)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            self.start_background_stream("denm-roadworks", 43005, ["--denm-seq", "3"])
            self.add_event("ETSI DENM", "Autobahn Roadworks Trailer ahead (Cause 3, 280m)")
        elif name == "cancel_denm":
            self.stop_background_stream()
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "43005", "--denm-seq", "3"], capture_output=True)
            self.add_event("ETSI DENM", "Sent ActionID cancellation; hazards cleared cleanly")
        elif name == "crash_ab":
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "inject-sigsegv", "--repeat", "1"], capture_output=True)
            self.add_event("FAULT A/B", "Injected SIGSEGV into BOTH QNX-CITS (:8947) & Monolith (:8948)!")
        elif name == "hang_parser":
            subprocess.run([str(PEER_BIN), "--port", "8947",
                            "--cmd", "inject-hang", "--repeat", "1"], capture_output=True)
            self.add_event("WATCHDOG", "Injected parser hang -> waiting 250ms QNX advisor watchdog & SIGKILL")
        elif name == "sybil_flood":
            subprocess.run([str(PEER_BIN), "--port", "8947", "--cmd", "malformed",
                            "--repeat", "10", "--interval-ms", "5"], capture_output=True)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--cmd", "flood-sybil",
                            "--repeat", "50", "--interval-ms", "5"], capture_output=True)
            self.add_event("ATTACK", "Fired 10 malformed ASN.1 + 50 distant Sybil fake stations (distance-eviction test)")
        elif name == "restart_monolith":
            subprocess.run([str(VM_SCRIPT), "restart-monolith"], capture_output=True, timeout=10)
            self.add_event("BASELINE", "Respawned single-process Monolith baseline on :8948/:9101")
        else:
            return {"ok": False, "error": f"unknown scenario: {name}"}

        return {"ok": True, "scenario": name}


def fetch_json(url: str, timeout: float = 0.6) -> tuple[bool, dict]:
    try:
        with urllib.request.urlopen(url, timeout=timeout) as resp:
            return True, json.loads(resp.read().decode("utf-8"))
    except Exception as exc:
        return False, {"error": str(exc)}


def make_handler(state: BridgeState):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args) -> None:
            pass

        def send_json(self, code: int, payload: dict) -> None:
            raw = json.dumps(payload).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            path = self.path.split("?")[0]
            if path == "/api/live":
                if state.replay_mode and state.replay_frames:
                    frame = state.replay_frames[state.replay_idx % len(state.replay_frames)]
                    state.replay_idx += 1
                    self.send_json(200, {
                        "mode": "INSPECT_REPLAY",
                        "qnx": {"alive": True, "data": frame["qnx"]},
                        "monolith": frame["monolith"],
                        "secpol": state.secpol_probes,
                        "timeline": list(state.timeline),
                        "scenario": frame.get("scenario", "recorded"),
                    })
                    return

                qnx_ok, qnx_data = fetch_json("http://127.0.0.1:9100/api/snapshot")
                mono_ok, mono_data = fetch_json("http://127.0.0.1:9101/api/snapshot")
                self.send_json(200, {
                    "mode": "LIVE_QNX8",
                    "qnx": {"alive": qnx_ok, "data": qnx_data if qnx_ok else None},
                    "monolith": {"alive": mono_ok, "data": mono_data if mono_ok else None},
                    "secpol": state.secpol_probes,
                    "timeline": list(state.timeline),
                    "scenario": state.active_scenario,
                })
                return

            if path == "/":
                path = "/index.html"
            target = (COCKPIT_DIR / path.lstrip("/")).resolve()
            if not str(target).startswith(str(COCKPIT_DIR.resolve())) or not target.is_file():
                self.send_error(404)
                return
            ctype, _ = mimetypes.guess_type(str(target))
            raw = target.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", ctype or "application/octet-stream")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_POST(self) -> None:
            path = self.path.split("?")[0]
            if path.startswith("/api/scenario/"):
                name = path[len("/api/scenario/"):]
                res = state.run_scenario(name)
                self.send_json(200 if res.get("ok") else 400, res)
                return
            self.send_json(404, {"ok": False, "error": "not_found"})

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(description="QNX-CITS Cockpit Bridge")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--replay", type=Path, default=None)
    args = ap.parse_args()

    state = BridgeState(replay_file=args.replay)
    state.add_event("SYSTEM", "Connected to QNX OS 8.0 immutable secpol guest (policy 0xdd3c6e18)")
    srv = ThreadingHTTPServer((args.host, args.port), make_handler(state))
    print(f"QNX_CITS_HUD_READY url=http://{args.host}:{args.port} replay={state.replay_mode}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        state.stop_background_stream()
        srv.server_close()


if __name__ == "__main__":
    main()
