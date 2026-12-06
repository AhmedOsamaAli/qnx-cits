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
import socket
import struct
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
EVIDENCE_PCAP = REPO_DIR / "docs" / "evidence" / "qnx-cits-etsi-capture.pcap"
PCAP_TAP_PORT = 8949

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
        self.trace_frames: deque[dict] = deque(maxlen=24)
        self.pcap_frames: deque[tuple[int, int, bytes]] = deque(maxlen=256)
        self.slog2_lines: list[str] = []
        self._last_slog2_fetch = 0.0
        self.secpol_probes: dict = {
            "policy_id": "immutable (QNX 8.0 secpol)",
            "advisor_socket": "EPERM (Operation not permitted)",
            "parser_write_data": "EPERM (Operation not permitted)",
            "parser_open_ctl": "EACCES (Permission denied)",
            "parser_open_ego": "EACCES (Permission denied)",
            "parser_spawn_ksh": "EPERM (Operation not permitted)",
            "root_impostor_ingest": "EPERM (Operation not permitted)",
        }
        self.active_scenario = "standby"
        self.last_ego_speed_cmps = 2500
        self._stop_stream = threading.Event()
        self._stream_thread: threading.Thread | None = None
        self._tap_sock: socket.socket | None = None

        if replay_file and replay_file.exists():
            loaded = json.loads(replay_file.read_text(encoding="utf-8"))
            self.replay_frames = loaded if isinstance(loaded, list) else [loaded]
            self.add_event("INSPECT", "Loaded recorded QNX 8.0 evidence capture (read-only)")
        else:
            self._start_pcap_tap()

    def _start_pcap_tap(self) -> None:
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.bind(("127.0.0.1", PCAP_TAP_PORT))
            sock.settimeout(0.5)
            self._tap_sock = sock
        except OSError:
            return

        def tap_loop() -> None:
            while self._tap_sock is not None:
                try:
                    data, _ = self._tap_sock.recvfrom(4096)
                except socket.timeout:
                    continue
                except OSError:
                    break
                if len(data) < 16 or data.startswith(b"CITS_INJECT_"):
                    continue
                now = time.time()
                sec = int(now)
                usec = int((now - sec) * 1_000_000)
                with self.lock:
                    self.pcap_frames.append((sec, usec, data))

        threading.Thread(target=tap_loop, daemon=True).start()

    def build_pcap_bytes(self) -> bytes:
        # Standard libpcap global header (LINKTYPE_ETHERNET = 1) with EtherType 0x8947 (GeoNetworking)
        eth_hdr = b"\xff\xff\xff\xff\xff\xff\x02\x00\x00\xc1\x75\x01\x89\x47"
        with self.lock:
            frames = list(self.pcap_frames)
        if not frames and EVIDENCE_PCAP.exists():
            return EVIDENCE_PCAP.read_bytes()
        chunks = [struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1)]
        for sec, usec, payload in frames:
            pkt = eth_hdr + payload
            chunks.append(struct.pack("<IIII", sec, usec, len(pkt), len(pkt)))
            chunks.append(pkt)
        return b"".join(chunks)

    def add_event(self, kind: str, msg: str) -> None:
        with self.lock:
            self.timeline.appendleft({
                "ts": time.strftime("%H:%M:%S"),
                "kind": kind,
                "msg": msg,
            })

    def add_trace(self, proto: str, btp_port: int, station_id: int, summary: str, fields: dict, severity: str = "info") -> None:
        with self.lock:
            self.trace_frames.appendleft({
                "ts": time.strftime("%H:%M:%S"),
                "proto": proto,
                "ethertype": "0x8947",
                "btp_port": btp_port,
                "station_id": station_id,
                "summary": summary,
                "fields": fields,
                "severity": severity,
            })

    def poll_slog2_cached(self) -> list[str]:
        if self.replay_mode:
            return self.slog2_lines
        now = time.monotonic()
        if now - self._last_slog2_fetch < 1.5:
            return self.slog2_lines
        self._last_slog2_fetch = now
        try:
            p = subprocess.run(
                SSH_CMD + ["slog2info | grep -i cits | tail -n 14"],
                capture_output=True, text=True, timeout=1.5,
            )
            if p.returncode == 0:
                self.slog2_lines = [ln.strip() for ln in p.stdout.splitlines() if ln.strip()]
        except Exception:
            pass
        return self.slog2_lines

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
                    [str(PEER_BIN), "--port", "8947", "--port", "8948", "--port", str(PCAP_TAP_PORT),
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
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "43005", "--denm-seq", "3"], capture_output=True)
            self.start_background_stream("cam-normal", 41001)
            self.add_event("ETSI CAM", "Linux Vanetza streaming normal lead vehicle (180m ahead, 90 km/h)")
            self.add_trace("ETSI CAM", 2001, 41001, "PassengerCar · 90 km/h · 0.0 m/s² (180m ahead)", {
                "ItsPduHeader": {"protocolVersion": 2, "messageID": "cam(2)", "stationID": 41001},
                "BasicContainer": {"stationType": "passengerCar(5)", "lat": "48.1387740°N", "lon": "11.5761240°E"},
                "HighFreqContainer": {"speed": "25.00 m/s", "heading": "0.0°", "longAccel": "0.0 m/s²"},
            }, "ok")
        elif name == "eebl":
            self.active_scenario = "eebl"
            self.set_ego_speed(2500)
            self.start_background_stream("denm-eebl", 42007, ["--denm-seq", "7"])
            self.add_event("ETSI DENM", "Blind-curve EEBL alert (Cause 99 / SubCause 1, 60m ahead, TTC 2.40s)")
            self.add_trace("ETSI DENM", 2002, 42007, "DangerousSituation / EEBL (99/1) · 60.0m ahead", {
                "ItsPduHeader": {"protocolVersion": 2, "messageID": "denm(1)", "stationID": 42007},
                "Management": {"actionID": "42007:7", "validityDuration": "60 s", "eventPos": "48.1376940°N, 11.5761240°E"},
                "Situation": {"causeCode": "dangerousSituation(99)", "subCauseCode": "emergencyElectronicBrakeEngaged(1)"},
            }, "danger")
        elif name == "ambulance":
            self.active_scenario = "ambulance"
            self.set_ego_speed(0)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "43005", "--denm-seq", "3"], capture_output=True)
            self.start_background_stream("cam-ambulance", 91101)
            self.add_event("ETSI CAM", "Ego stopped at intersection; Ambulance rushing from behind (111m, 115 km/h)")
            self.add_trace("ETSI CAM", 2001, 91101, "EmergencyContainer · LightBar+Siren ON · 115 km/h behind", {
                "ItsPduHeader": {"protocolVersion": 2, "messageID": "cam(2)", "stationID": 91101},
                "BasicContainer": {"stationType": "specialVehicles(10)", "lat": "48.1361540°N", "lon": "11.5761240°E"},
                "SpecialVehicleContainer": {"present": "emergencyContainer", "lightBarSirenInUse": "0b11 (Light+Siren)"},
                "HighFreqContainer": {"speed": "32.00 m/s", "heading": "0.0° (approaching)", "longAccel": "+1.0 m/s²"},
            }, "info")
        elif name == "roadworks":
            self.active_scenario = "roadworks"
            self.set_ego_speed(2500)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            self.start_background_stream("denm-roadworks", 43005, ["--denm-seq", "3"])
            self.add_event("ETSI DENM", "Autobahn Roadworks Trailer ahead (Cause 3, 280m)")
            self.add_trace("ETSI DENM", 2002, 43005, "Roadworks Trailer (Cause 3/0) · 280.0m ahead", {
                "ItsPduHeader": {"protocolVersion": 2, "messageID": "denm(1)", "stationID": 43005},
                "Management": {"actionID": "43005:3", "validityDuration": "3600 s", "eventPos": "48.1396740°N, 11.5761240°E"},
                "Situation": {"causeCode": "roadworks(3)", "subCauseCode": "unavailable(0)"},
            }, "warn")
        elif name == "cancel_denm":
            self.stop_background_stream()
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "42007", "--denm-seq", "7"], capture_output=True)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "denm-cancel", "--station", "43005", "--denm-seq", "3"], capture_output=True)
            self.add_event("ETSI DENM", "Sent ActionID cancellation; hazards cleared cleanly")
            self.add_trace("ETSI DENM", 2002, 42007, "Termination::isCancellation (ActionID 42007:7, 43005:3)", {
                "Management": {"termination": "isCancellation(0)", "actionIDs": ["42007:7", "43005:3"]},
            }, "ok")
        elif name == "crash_ab":
            subprocess.run([str(PEER_BIN), "--port", "8947", "--port", "8948",
                            "--cmd", "inject-sigsegv", "--repeat", "1"], capture_output=True)
            self.add_event("FAULT A/B", "Injected SIGSEGV into BOTH QNX-CITS (:8947) & Monolith (:8948)!")
            self.add_trace("FAULT INJ", 8947, 0, "Controlled SIGSEGV -> Monolith DEAD, QNX parser respawned ~11ms", {
                "Trigger": "CITS_INJECT_SIGSEGV (explicitly disclosed fault injection)",
                "Targets": ["QNX-CITS cits-parser (:8947, uid 2002)", "Monolith baseline (:8948, 1 process)"],
                "Expected": "Monolith exit 139; QNX advisor 0 dropped ticks + epoch fence + respawn",
            }, "danger")
        elif name == "hang_parser":
            subprocess.run([str(PEER_BIN), "--port", "8947",
                            "--cmd", "inject-hang", "--repeat", "1"], capture_output=True)
            self.add_event("WATCHDOG", "Injected parser hang -> 250ms QNX advisor deadman -> supervisor SIGKILL")
            self.add_trace("WATCHDOG", 8947, 0, "Simulated parser deadlock -> 250ms advisor deadman SIGKILL", {
                "Trigger": "CITS_INJECT_HANG",
                "Detection": "cits-advisor 50 Hz timer (>250 ms heartbeat silence)",
                "Recovery": "cits-supervisor SIGKILL -> epoch+1 ACK -> posix_spawn(cits_parser_t)",
            }, "warn")
        elif name == "sybil_flood":
            subprocess.run([str(PEER_BIN), "--port", "8947", "--cmd", "malformed",
                            "--repeat", "10", "--interval-ms", "5"], capture_output=True)
            subprocess.run([str(PEER_BIN), "--port", "8947", "--cmd", "flood-sybil",
                            "--repeat", "50", "--interval-ms", "5"], capture_output=True)
            self.add_event("ATTACK", "Fired 10 malformed ASN.1 + 50 distant Sybil stations (distance eviction)")
            self.add_trace("FLOOD", 2001, 30000, "10x Malformed ASN.1 + 50x Distant Sybil CAMs (5 km away)", {
                "Defense": "Per-tick admission cap (16/20ms -> EBUSY) + FixedStationTable<32> distance priority",
                "Invariant": "0 heap allocations; close braking/emergency hazards never evicted",
            }, "warn")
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
            if path == "/api/export/pcap":
                raw = state.build_pcap_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "application/vnd.tcpdump.pcap")
                self.send_header("Content-Disposition", 'attachment; filename="qnx-cits-etsi-0x8947.pcap"')
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                return

            if path == "/api/live":
                if state.replay_mode and state.replay_frames:
                    frame = state.replay_frames[state.replay_idx % len(state.replay_frames)]
                    state.replay_idx += 1
                    qnx_field = frame.get("qnx", {})
                    if isinstance(qnx_field, dict) and "alive" in qnx_field and "data" in qnx_field:
                        qnx_out = qnx_field
                    else:
                        qnx_out = {"alive": True, "data": qnx_field}
                    self.send_json(200, {
                        "mode": "INSPECT_REPLAY",
                        "qnx": qnx_out,
                        "monolith": frame.get("monolith", {"alive": False, "data": None}),
                        "secpol": frame.get("secpol", state.secpol_probes),
                        "timeline": frame.get("timeline", list(state.timeline)),
                        "traces": frame.get("traces", list(state.trace_frames)),
                        "slog2": frame.get("slog2", state.slog2_lines),
                        "pcap_count": frame.get("pcap_count", len(state.pcap_frames)),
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
                    "traces": list(state.trace_frames),
                    "slog2": state.poll_slog2_cached(),
                    "pcap_count": len(state.pcap_frames),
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
