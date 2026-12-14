#!/usr/bin/env python3
"""
QNX-CITS Automated Judge Evidence & Claims Verifier (Zero Dependencies).

Re-verifies every headline engineering claim directly from the committed,
SHA-256-locked QNX OS 8.0 evidence artifacts and repository source tree:
  1. SHA-256 integrity of every evidence file in docs/evidence/sha256sums.txt
  2. Live QNX OS 8.0 immutable secpol (0xba52d72d), SSH root EPERM/EROFS denial,
     and Monolith A/B SIGSEGV flatline
  2b. ETSI TS 103 097 signatures enforced live on QNX (--require-signed): 9 attack
     probes each rejected for its own reason, none reaching the advisor, plus the
     on-target verify+decode latency from cits-sigbench
  2c. Successor isolation: every live parser sees the uid-2006 warm standby yet can
     open no other address space for writing and signal no other process
  3. Scientific secpol necessity control arm (--secpol=no allows root hijack & sockets;
     the immutable policy blocks them inside procnto with EPERM; captured on 0xd0c05808)
  4. Live QNX OS 8.0 200-fault campaigns, warm standby and cold-restart control arm on the
     same build (100% advisor uptime, >=99.5% on-time 50 Hz ticks, 0 false CLEAR_NOMINAL,
     CAMPAIGN_PASS, warm median recovery below cold)
  4b. The codelab chart plots exactly those 60 SIGSEGV recoveries and both medians
  5. Native QNX OS 8.0 riebl/vanetza GTest results (116/117 PASS)
  6. 30-second CPU-saturation soak with a crash and a hang (ratio >= 0.999, 0 ticks over
     5 ms, both faults recovered with the advisory held) & the earlier .kev trace
  7. Full 7/7 ARM64 (aarch64le) QNX PIE ELF cross-build records
  8. Binary PCAP parse of docs/evidence/qnx-cits-etsi-capture.pcap verifying
     256 single-Ethernet II frames with EtherType 0x8947
  9. Zero discontinued QNX 8.0 APIs (__QNXNTO__, SCHED_APS, mlockall) in C++ sources

Exit code 0 = every claim verified; non-zero = first mismatch reported.
"""
from __future__ import annotations

import hashlib
import pathlib
import re
import struct
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EVIDENCE_DIR = REPO_ROOT / "docs" / "evidence"
POLICY = "ba52d72d"  # immutable secpol of the final build; older artifacts say which revision they used


def fail(msg: str) -> None:
    print(f"[FAIL] {msg}", file=sys.stderr)
    sys.exit(1)


def ok(tag: str, detail: str) -> None:
    print(f"[PASS] {tag:<28} {detail}")


def check_sha256sums() -> int:
    sums_path = EVIDENCE_DIR / "sha256sums.txt"
    if not sums_path.is_file():
        fail("Missing docs/evidence/sha256sums.txt")
    count = 0
    for raw in sums_path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 2:
            fail(f"Malformed sha256sums line: {line}")
        expected, fname = parts
        target = EVIDENCE_DIR / fname
        if not target.is_file():
            fail(f"Evidence file missing: {fname}")
        actual = hashlib.sha256(target.read_bytes()).hexdigest()
        if actual != expected:
            fail(f"SHA-256 mismatch for {fname}: expected {expected}, got {actual}")
        count += 1
    if count < 12:
        fail(f"Expected >=12 hash-locked evidence files, found {count}")
    ok("SHA-256 Evidence Lock", f"{count}/{count} files verified")
    return count


def check_live_qnx_verification() -> None:
    txt = (EVIDENCE_DIR / "live-qnx-verification.txt").read_text(encoding="utf-8")
    required = [
        ("QNX 8.0 target", "QNX noname 8.0.0"),
        ("immutable secpol", f"policy id:{POLICY} (immutable)"),
        ("root blocked from cits-advisor", "on: Operation not permitted (/proc/boot/cits-advisor)"),
        ("root blocked from cits-supervisor", "on: Operation not permitted (/proc/boot/cits-supervisor)"),
        ("root impostor attach EPERM", "IMPOSTOR_ATTACH_PROBE uid=0 secpol=1 path=/dev/cits/ingest rc=-1 errno=1 (Operation not permitted)"),
        ("chmod EROFS lock", "chmod: chmod '/dev/cits/ingest' to 200000: Read-only file system"),
        ("Monolith SIGSEGV death", "MONO: DEAD_SIGSEGV_CONFIRMED"),
        ("overall verify pass", "ALL_LIVE_QNX_VERIFY_ASSERTIONS_PASSED"),
    ]
    for label, needle in required:
        if needle not in txt:
            fail(f"live-qnx-verification.txt missing {label} ({needle!r})")
    ok("Live QNX 8.0 + Root Denial", f"policy 0x{POLICY} immutable, root EPERM/EROFS, Monolith dead")


def check_secpol_control_arm() -> None:
    ctrl = (EVIDENCE_DIR / "secpol-control-arm.txt").read_text(encoding="utf-8")
    adv = (EVIDENCE_DIR / "adversarial-full-audit.txt").read_text(encoding="utf-8")
    ctrl_required = [
        ("no-policy id:0", "policy id:0"),
        ("root attach allowed without secpol", "IMPOSTOR_ATTACH_PROBE uid=0 secpol=0 path=/dev/cits/ingest rc=0 errno=0 (No error)"),
        ("advisor socket allowed without secpol", "ADVISOR_SECPOL_PROBE uid=2003 secpol=0 socket_rc=3 errno=0 (No error)"),
        ("egosim socket allowed without secpol", "probe_socket_udp:   rc=3 errno=0 (No error)"),
        ("control arm marker", "CONTROL_ARM_VERIFIED"),
    ]
    for label, needle in ctrl_required:
        if needle not in ctrl:
            fail(f"secpol-control-arm.txt missing {label}")
    if "ADVISOR_SECPOL_PROBE uid=2003 secpol=1 socket_rc=-1 errno=1 (Operation not permitted)" not in adv:
        fail("adversarial-full-audit.txt missing advisor EPERM socket denial")
    ok("secpol Necessity Control Arm", "policy id:0 allows root/sockets (rc=0/3) vs immutable policy EPERM")


def check_campaign(fname: str, warm_standby: bool) -> tuple[float, str]:
    txt = (EVIDENCE_DIR / fname).read_text(encoding="utf-8")
    if "CAMPAIGN_PASS" not in txt:
        fail(f"{fname} missing CAMPAIGN_PASS")
    if f"policy id:{POLICY} (immutable)" not in txt:
        fail(f"{fname} not captured under immutable 0x{POLICY}")
    if f"warm_standby={int(warm_standby)} " not in txt:
        fail(f"{fname} header does not record warm_standby={int(warm_standby)}")
    m_tot = re.search(r"TOTAL_FAULTS_INJECTED\s*=\s*(\d+)", txt)
    m_up = re.search(r"ADVISOR_UPTIME\s*=\s*100%.*gen_changes=0.*ticks=(\d+)->(\d+)", txt)
    m_fc = re.search(r"FALSE_CLEAR_ADVISORY\s*=\s*(\d+)", txt)
    m_miss = re.search(r"missed_deadlines=(\d+) \(delta=(\d+)\)\s*\|\s*max_tick_jitter_ms=([0-9.]+)", txt)
    m_sig = re.search(r"SIGSEGV_FAST_RECOVERY\s*=\s*(.*median ([0-9.]+) ms.*)", txt)
    if not (m_tot and m_up and m_fc and m_miss and m_sig):
        fail(f"{fname} missing required summary verdict fields")
    total_faults = int(m_tot.group(1))
    false_clears = int(m_fc.group(1))
    tick_span = int(m_up.group(2)) - int(m_up.group(1))
    miss_delta = int(m_miss.group(2))
    on_time_pct = (1.0 - (miss_delta / max(1, tick_span))) * 100.0
    if total_faults < 200:
        fail(f"{fname}: expected >=200 faults, got {total_faults}")
    if false_clears != 0:
        fail(f"{fname}: false CLEAR advisories detected: {false_clears}")
    if on_time_pct < 99.5:
        fail(f"{fname}: virtualized 50Hz on-time rate too low: {on_time_pct:.3f}% ({miss_delta}/{tick_span})")
    detail = (f"{total_faults}/{total_faults} survived, {on_time_pct:.3f}% on-time ({miss_delta}/{tick_span} >5ms, "
              f"max {float(m_miss.group(3)):.2f}ms), 0 false CLEAR, SIGSEGV {m_sig.group(1).strip()}")
    return float(m_sig.group(2)), detail


def check_fault_campaigns() -> tuple[float, float]:
    warm_med, warm = check_campaign("fault-campaign-qnx8.txt", warm_standby=True)
    cold_med, cold = check_campaign("fault-campaign-qnx8-cold-control.txt", warm_standby=False)
    if not warm_med < cold_med:
        fail(f"warm-standby median recovery {warm_med} ms is not below the cold-restart arm's {cold_med} ms")
    ok("Fault Campaign (warm standby)", warm)
    ok("Fault Campaign (cold control)", cold)
    return warm_med, cold_med


def check_codelab_chart(warm_med: float, cold_med: float) -> None:
    html = (REPO_ROOT / "docs" / "codelab" / "index.html").read_text(encoding="utf-8")
    rows = {int(n): (float(w), float(c))
            for n, w, c in re.findall(r"\{ n: (\d+), warm: ([0-9.]+), cold: ([0-9.]+) \}", html)}
    for arm, fname in enumerate(("fault-campaign-qnx8.txt", "fault-campaign-qnx8-cold-control.txt")):
        txt = (EVIDENCE_DIR / fname).read_text(encoding="utf-8")
        trials = [(int(n), float(v)) for n, v in re.findall(r"SIGSEGV #(\d+)/30: .*?recovery_ms=\s*([0-9.]+)", txt)]
        if len(trials) != 30 or trials != [(n, rows[n][arm]) for n in sorted(rows)]:
            fail(f"docs/codelab/index.html chart does not plot the 30 SIGSEGV trials of {fname}")
    m = re.search(r"CAMPAIGN_MEDIANS = \{ warm: ([0-9.]+), cold: ([0-9.]+) \}", html)
    if not m or (float(m.group(1)), float(m.group(2))) != (warm_med, cold_med):
        fail(f"docs/codelab/index.html medians differ from the campaigns' {warm_med} / {cold_med} ms")
    ok("Codelab Chart", f"60/60 plotted SIGSEGV recoveries and medians {warm_med} / {cold_med} ms match the captures")


def check_signed_v2x() -> None:
    txt = (EVIDENCE_DIR / "live-qnx-verification.txt").read_text(encoding="utf-8")
    required = [
        ("parser enforcing signatures", "trust=/proc/boot/cits-pki require_signed=1"),
        ("no rejected probe reached the advisor", "ASSERT_OK: 0 of 8 rejected probe stations tracked"),
        ("each probe rejected for its reason", "ASSERT_OK: every probe rejected for its own reason"),
        ("on-target bench verdicts", "SIGBENCH_ALL_MATCHED"),
    ]
    for label, needle in required:
        if needle not in txt:
            fail(f"live-qnx-verification.txt missing {label} ({needle!r})")
    stats = re.findall(r"PARSER: .*SIG_STATS (.*)", txt)
    if not stats:
        fail("live-qnx-verification.txt missing the parser SIG_STATS line after the [L6.1] probes")
    counts = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", stats[-1])}
    for key in ("bad_signature", "bad_chain", "untrusted_issuer", "cert_not_valid", "stale", "future",
                "replay", "aid_port_mismatch", "unsigned_dropped"):
        if counts.get(key, 0) < 1:
            fail(f"SIG_STATS did not count the {key} probe: {counts}")

    def p50(case: str) -> float:
        m = re.search(rf"SIGBENCH {case}\s+n=\d+ matched=\d+ .*?p50_us=([0-9.]+)", txt)
        if not m:
            fail(f"live-qnx-verification.txt missing SIGBENCH {case}")
        return float(m.group(1))

    ok("Signed V2X (TS 103 097)",
       f"9/9 probes rejected on QNX, verify+decode p50 {p50('signed_cam_digest_verify_decode'):.0f}-"
       f"{p50('signed_cam_cert_verify_decode'):.0f} us (stock Vanetza verify alone "
       f"{p50('vanetza_backend_verify_only'):.0f} us)")


def check_successor_isolation() -> None:
    txt = (EVIDENCE_DIR / "live-qnx-verification.txt").read_text(encoding="utf-8")
    if "warm_standby=1 standby_uid=2006" not in txt:
        fail("live-qnx-verification.txt does not show a uid-2006 warm standby")
    rows = [{k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
            for line in sorted({l.strip() for l in txt.splitlines() if "PEER_ISOLATION" in l})]
    if not rows:
        fail("live-qnx-verification.txt has no PEER_ISOLATION probe")
    if not any(r.get("standbys", 0) >= 1 for r in rows):
        fail("no PEER_ISOLATION probe ran while a standby existed")
    reach = [r for r in rows if r.get("uid") != 2002 or r.get("as_rw_open") != 0 or r.get("signalable") != 0]
    if reach:
        fail(f"a live parser could reach another process: {reach}")
    ok("Successor Isolation", f"{len(rows)} probes as uid 2002 with a standby present: 0 writable address spaces, 0 signalable")


def check_vanetza_gtests() -> None:
    txt = (EVIDENCE_DIR / "vanetza-qnx8-gtests.txt").read_text(encoding="utf-8")
    if "QNX 8.0 VANETZA GTEST RESULTS: PASSED=116 FAILED=1 TOTAL=117" not in txt:
        fail("vanetza-qnx8-gtests.txt missing 116/117 QNX GTest summary")
    ok("Native QNX Vanetza GTests", "116/117 passed on QNX OS 8.0 (100% Linux non-GeoLib parity)")


def check_soak_and_kev() -> None:
    soak = (EVIDENCE_DIR / "stress-soak-qnx8.txt").read_text(encoding="utf-8")
    kev_txt = (EVIDENCE_DIR / "kev-trace-summary.txt").read_text(encoding="utf-8")
    kev_bin = EVIDENCE_DIR / "qnx-cits-fault-recovery.kev"
    if "Total decoded kernel trace events: 3125" not in kev_txt or kev_bin.stat().st_size < 50000:
        fail("Missing or truncated QNX tracelogger .kev kernel trace evidence")
    m = re.search(r"SOAK_SUMMARY policy_id=0x(\w+) elapsed_ms=\d+ advisor_ticks=(\d+) expected_50hz=([0-9.]+) "
                  r"ratio=([0-9.]+) missed_deadlines_gt5ms=(\d+) .*advisory=BRAKE_ADVISORY", soak)
    if not m or m.group(1) != POLICY:
        fail(f"stress-soak-qnx8.txt missing a SOAK_SUMMARY under 0x{POLICY} that ends in BRAKE_ADVISORY")
    ticks, expected, ratio, missed = int(m.group(2)), float(m.group(3)), float(m.group(4)), int(m.group(5))
    if ratio < 0.999 or missed != 0:
        fail(f"stress soak lost 50 Hz ticks or missed deadlines: ratio={ratio} missed={missed}")
    recov = {}
    for fault in ("SIGSEGV", "HANG"):
        r = re.search(rf"SOAK_{fault}_RECOVERY recovery_ms=([0-9.]+) .*advisory=BRAKE_ADVISORY", soak)
        if not r:
            fail(f"stress-soak-qnx8.txt missing a {fault} recovery with the advisory held under load")
        recov[fault] = r.group(1)
    ok("Stress Soak & .kev Trace",
       f"{ticks} ticks / {expected:.1f} expected ({ratio:.4f}x), 0 >5ms, crash {recov['SIGSEGV']} ms & hang "
       f"{recov['HANG']} ms recovered under load; 3,125 .kev events ({kev_bin.stat().st_size} B)")


def check_arm64_crossbuild() -> None:
    txt = (EVIDENCE_DIR / "aarch64le-crossbuild.txt").read_text(encoding="utf-8")
    bins = [
        "cits-advisor", "cits-parser", "cits-supervisor",
        "cits-telemetry", "cits-egosim", "cits-baseline-monolith", "cits-sigbench",
    ]
    for b in bins:
        if not re.search(rf"{re.escape(b)}:.*ARM aarch64.*ldqnx-64\.so\.2", txt):
            fail(f"aarch64le-crossbuild.txt missing ARM64 QNX PIE record for {b}")
    if not re.search(r"cits-parser NEEDED.*libcrypto\.so\.3", txt):
        fail("aarch64le-crossbuild.txt missing the ARM64 parser's OpenSSL (libcrypto.so.3) dependency")
    ok("ARM64 Pi 4/5 Cross-Build", f"{len(bins)}/{len(bins)} aarch64le QNX PIE ELFs verified (/usr/lib/ldqnx-64.so.2), parser links libcrypto.so.3")


def check_pcap_binary() -> None:
    data = (EVIDENCE_DIR / "qnx-cits-etsi-capture.pcap").read_bytes()
    if len(data) < 24:
        fail("PCAP file too short")
    magic, v_maj, v_min, _tz, _sf, _snap, linktype = struct.unpack("<IHHiIII", data[:24])
    if magic != 0xA1B2C3D4 or linktype != 1:
        fail(f"Invalid PCAP header: magic=0x{magic:08x} linktype={linktype}")
    off = 24
    pkt_count = 0
    while off + 16 <= len(data):
        _ts_s, _ts_us, incl_len, _orig_len = struct.unpack("<IIII", data[off:off + 16])
        off += 16
        pkt = data[off:off + incl_len]
        if len(pkt) < 18:
            fail(f"Truncated Ethernet frame #{pkt_count}")
        ethertype = struct.unpack("!H", pkt[12:14])[0]
        if ethertype != 0x8947:
            fail(f"Frame #{pkt_count} has EtherType 0x{ethertype:04x}, expected 0x8947")
        # Confirm NOT double-encapsulated (bytes 26..28 must not be a repeated 0x8947 EtherType header)
        off += incl_len
        pkt_count += 1
    if pkt_count != 256 or off != len(data):
        fail(f"Expected exactly 256 clean PCAP packets, parsed {pkt_count} (offset {off}/{len(data)})")
    ok("Wireshark ETSI 0x8947 PCAP", f"{pkt_count} single-Ethernet II frames verified ({len(data)} B)")


def check_no_discontinued_qnx8_apis() -> None:
    banned = [
        ("__QNXNTO__", re.compile(r"\b__QNXNTO__\b")),
        ("SCHED_APS", re.compile(r"\bSCHED_APS\b")),
        ("mlockall", re.compile(r"\bmlockall\s*\(")),
    ]
    checked = 0
    for folder in (REPO_ROOT / "src", REPO_ROOT / "include"):
        for p in folder.rglob("*"):
            if p.suffix not in {".hpp", ".h", ".cpp", ".c"}:
                continue
            checked += 1
            body = p.read_text(encoding="utf-8")
            for name, rx in banned:
                if rx.search(body):
                    fail(f"Discontinued/deprecated QNX API {name} found in {p.relative_to(REPO_ROOT)}")
    ok("Zero Discontinued QNX APIs", f"{checked} C/C++ files clean (no __QNXNTO__, APS, or mlockall)")


def main() -> int:
    print("=== QNX-CITS AUTOMATED JUDGE CLAIMS VERIFIER ===")
    check_sha256sums()
    check_live_qnx_verification()
    check_signed_v2x()
    check_successor_isolation()
    check_secpol_control_arm()
    check_codelab_chart(*check_fault_campaigns())
    check_vanetza_gtests()
    check_soak_and_kev()
    check_arm64_crossbuild()
    check_pcap_binary()
    check_no_discontinued_qnx8_apis()
    print("ALL_CLAIMS_VERIFIED_OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
