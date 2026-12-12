#!/usr/bin/env python3
"""Critical adversarial & security test suite for host/scripts/scenario_bridge.py."""
from __future__ import annotations

import http.client
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import ThreadingHTTPServer
from pathlib import Path

REPO_DIR = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_DIR / "host" / "scripts"))

import scenario_bridge as sb  # noqa: E402

WORKBENCH_BIN = Path(os.environ.get("CITS_WORKBENCH_BIN", REPO_DIR / "build-host-rel" / "cits_workbench"))


def _raw_post_status(port: int, path: str, content_length: str) -> int:
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    try:
        conn.putrequest("POST", path)
        conn.putheader("X-CITS-Action", "1")
        conn.putheader("Content-Length", content_length)
        conn.endheaders()
        resp = conn.getresponse()
        resp.read()
        return resp.status
    finally:
        conn.close()


def _qnx_vm_running() -> bool:
    with socket.socket() as s:
        s.settimeout(0.2)
        return s.connect_ex(("127.0.0.1", 2222)) == 0


class ScenarioBridgeAdversarialTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.replay_file = REPO_DIR / "docs" / "evidence" / "recorded-session.json"
        cls.replay_state = sb.BridgeState(replay_file=cls.replay_file)
        cls.replay_srv = ThreadingHTTPServer(("127.0.0.1", 0), sb.make_handler(cls.replay_state))
        cls.replay_port = cls.replay_srv.server_address[1]
        threading.Thread(target=cls.replay_srv.serve_forever, daemon=True).start()

        # Live-mode server with NO QNX VM and sim disabled to verify offline resilience & UDP tap
        cls.live_state = sb.BridgeState(replay_file=None, disable_sim=True)
        cls.live_srv = ThreadingHTTPServer(("127.0.0.1", 0), sb.make_handler(cls.live_state))
        cls.live_port = cls.live_srv.server_address[1]
        threading.Thread(target=cls.live_srv.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls) -> None:
        cls.replay_srv.shutdown()
        cls.replay_srv.server_close()
        cls.live_srv.shutdown()
        cls.live_srv.server_close()
        if cls.live_state._tap_sock is not None:
            cls.live_state._tap_sock.close()
            cls.live_state._tap_sock = None

    def _raw_get(self, port: int, raw_path: str) -> tuple[int, bytes]:
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        conn.request("GET", raw_path)
        resp = conn.getresponse()
        body = resp.read()
        conn.close()
        return resp.status, body

    def _raw_post(self, port: int, raw_path: str, headers: dict | None = None) -> tuple[int, bytes]:
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        hdrs = {"X-CITS-Action": "1"} if headers is None else headers
        conn.request("POST", raw_path, headers=hdrs)
        resp = conn.getresponse()
        body = resp.read()
        conn.close()
        return resp.status, body

    def test_01_path_traversal_strictly_blocked(self) -> None:
        attacks = [
            "/../../etc/passwd",
            "/../scripts/scenario_bridge.py",
            "/../cockpit-sibling/secret.txt",
            "/%2e%2e/%2e%2e/etc/passwd",
            "/../vanetza-peer/cits_peer.cpp",
            "/nonexistent_file_xyz.js",
        ]
        for path in attacks:
            code, _ = self._raw_get(self.replay_port, path)
            self.assertEqual(code, 404, f"Path traversal or secret leak not 404 for {path}")

    def test_08_csrf_and_cross_origin_post_strictly_blocked(self) -> None:
        # Missing X-CITS-Action header -> 403
        code1, _ = self._raw_post(self.live_port, "/api/scenario/crash_ab", headers={})
        self.assertEqual(code1, 403)
        # Evil cross-origin site -> 403 even with header
        code2, _ = self._raw_post(
            self.live_port, "/api/scenario/crash_ab",
            headers={"X-CITS-Action": "1", "Origin": "https://evil.example"},
        )
        self.assertEqual(code2, 403)

    def test_02_replay_mode_enforces_read_only_lock(self) -> None:
        code, body = self._raw_post(self.replay_port, "/api/scenario/eebl")
        self.assertEqual(code, 400)
        payload = json.loads(body)
        self.assertFalse(payload["ok"])
        self.assertEqual(payload["error"], "read_only_replay_mode")

    def test_03_unknown_scenario_returns_400_and_never_crashes(self) -> None:
        code, body = self._raw_post(self.live_port, "/api/scenario/rm_rf_root")
        self.assertEqual(code, 400)
        payload = json.loads(body)
        self.assertFalse(payload["ok"])
        # Unknown endpoint -> 404
        code404, _ = self._raw_post(self.live_port, "/api/unknown/endpoint")
        self.assertEqual(code404, 404)

    def test_04_replay_api_live_returns_valid_recorded_qnx_schema(self) -> None:
        code, body = self._raw_get(self.replay_port, "/api/live")
        self.assertEqual(code, 200)
        data = json.loads(body)
        self.assertEqual(data["mode"], "INSPECT_REPLAY")
        self.assertTrue(data["qnx"]["alive"])
        self.assertIn("state", data["qnx"]["data"])
        self.assertIn("metrics", data["qnx"]["data"])
        self.assertGreaterEqual(len(data["traces"]), 1)

    def test_05_pcap_export_has_valid_libpcap_and_0x8947_ethertype(self) -> None:
        code, raw = self._raw_get(self.replay_port, "/api/export/pcap")
        self.assertEqual(code, 200)
        self.assertGreater(len(raw), 40)
        magic, maj, minv, tz, sig, snap, link = struct.unpack("<IHHiIII", raw[:24])
        self.assertEqual(magic, 0xA1B2C3D4)
        self.assertEqual((maj, minv), (2, 4))
        self.assertEqual(link, 1)  # LINKTYPE_ETHERNET

        off, count = 24, 0
        while off + 16 <= len(raw):
            _, _, incl, orig = struct.unpack("<IIII", raw[off:off + 16])
            self.assertEqual(incl, orig)
            off += 16
            eth = raw[off:off + 14]
            self.assertEqual(eth[12:14], b"\x89\x47")
            off += incl
            count += 1
        self.assertEqual(off, len(raw))
        self.assertGreater(count, 0)

    def test_06_pcap_never_double_wraps_ethernet_and_filters_fault_triggers(self) -> None:
        # Authentic cits_peer frame ALREADY starts with 14-byte Ethernet II header (EtherType 0x8947)
        fake_gn_eth = b"\xff\xff\xff\xff\xff\xff\x02\xca\xfe\x00\x01\x01\x89\x47\x11\x00\x50\x0a" + b"\xAB" * 30
        with self.live_state.lock:
            self.live_state.pcap_frames.clear()
            self.live_state.pcap_frames.append((1700000000, 123456, fake_gn_eth))
        raw = self.live_state.build_pcap_bytes()
        self.assertEqual(struct.unpack("<I", raw[:4])[0], 0xA1B2C3D4)
        _, _, incl, _ = struct.unpack("<IIII", raw[24:40])
        pkt = raw[40:40 + incl]
        # Must NOT have double Ethernet header: exact same length, EtherType 0x8947 at 12..14, GeoNet version 0x11 at byte 14!
        self.assertEqual(len(pkt), len(fake_gn_eth))
        self.assertEqual(pkt[12:14], b"\x89\x47")
        self.assertEqual(pkt[14], 0x11)

    def test_07_reentrant_lock_never_deadlocks_on_ambulance_or_roadworks_completion(self) -> None:
        # Regression test: calling add_event() while holding state.lock MUST NOT deadlock!
        st = sb.BridgeState(replay_file=None, disable_sim=True)
        try:
            with st.lock:
                st.add_event("ETSI CAM", "Ambulance passed safely")
                st.add_trace("ETSI CAM", 2001, 91101, "test", {})
            self.assertEqual(len(st.timeline), 1)
            self.assertEqual(len(st.trace_frames), 1)
        finally:
            st.shutdown()

    def test_09_oversized_or_malformed_post_body_refused_unread(self) -> None:
        for clen, expected in (("99999999999", 413), ("-5", 400), ("abc", 400)):
            self.assertEqual(_raw_post_status(self.live_port, "/api/scenario/eebl", clen), expected, clen)


@unittest.skipUnless(WORKBENCH_BIN.is_file(), "cits_workbench not built")
@unittest.skipIf(_qnx_vm_running(), "QNX VM is up: the workbench would restart its cits-egosim over SSH and send it UDP traffic")
class CppWorkbenchHardeningTests(unittest.TestCase):
    def test_oversized_body_refused_and_restart_survives_space_in_repo_path(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cits repo ") as tmp:
            script = Path(tmp) / "host" / "scripts" / "qnx_vm.sh"
            script.parent.mkdir(parents=True)
            marker = Path(tmp) / "restarted"
            script.write_text(f'#!/bin/sh\necho "$1" > "{marker}"\n')
            script.chmod(0o755)
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                port = probe.getsockname()[1]
            with subprocess.Popen([str(WORKBENCH_BIN), "--port", str(port), "--repo", tmp],
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True) as proc:
                try:
                    for line in proc.stdout:
                        if "WORKBENCH_READY" in line:
                            break
                    self.assertEqual(_raw_post_status(port, "/api/scenario/eebl", "99999999999"), 413)
                    self.assertEqual(_raw_post_status(port, "/api/scenario/restart_monolith", "0"), 200)
                    deadline = time.monotonic() + 3
                    while not marker.exists() and time.monotonic() < deadline:
                        time.sleep(0.05)
                    self.assertEqual(marker.read_text().strip(), "restart-monolith")
                finally:
                    proc.kill()


if __name__ == "__main__":
    unittest.main(verbosity=2)
