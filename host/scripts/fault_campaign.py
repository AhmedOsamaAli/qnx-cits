#!/usr/bin/env python3
"""
QNX-CITS Live QNX OS 8.0 200-Fault Statistical Recovery Campaign.

Runs three real fault classes directly against a live QNX OS 8.0 target
under its immutable secpol (the header records the policy id):
  Phase 1: 30 isolated fast-path SIGSEGV crashes (10.3s spacing -> 0ms backoff)
  Phase 2: 10 isolated 250ms Hang watchdog SIGKILL recoveries (10.5s spacing)
  Phase 3: 32 rapid-fire 5-crash storm lockout cycles (160 SIGSEGVs across full
           0/100/250/500 ms backoff ladder + 32x DEGRADED_LOCKED_OUT + 32x 8s auto-heals)

Verifies on every poll, and fails the campaign (exit 1, CAMPAIGN_FAIL) if either breaks:
  - cits-advisor stays alive (advisor_gen == 1, 50 Hz tick_count monotonic)
  - Zero false CLEAR_NOMINAL downgrades while an active ETSI DENM EEBL hazard is held
  - Exact min / median / p95 / p99 / max end-to-end fault-to-first-frame recovery latency
"""
import argparse
import datetime
import json
import math
import statistics
import subprocess
import sys
import time
import urllib.request


def get_snapshot(url: str) -> dict:
    with urllib.request.urlopen(url, timeout=2.0) as resp:
        return json.loads(resp.read().decode("utf-8"))


PKI_ARGS: list[str] = []


def run_peer(peer_bin: str, *args: str) -> None:
    subprocess.run([peer_bin, "--port", "8947", *PKI_ARGS, *args], check=True, stdout=subprocess.DEVNULL)


def run_ssh(cmd: str) -> str:
    res = subprocess.run(
        [
            "ssh", "-n", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
            "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR",
            "-p", "2222", "root@127.0.0.1", cmd,
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    return res.stdout.strip()


def percentile(vals: list[float], p: float) -> float:
    s = sorted(vals)
    idx = (len(s) - 1) * p
    lo = math.floor(idx)
    hi = math.ceil(idx)
    if lo == hi:
        return s[lo]
    return s[lo] + (s[hi] - s[lo]) * (idx - lo)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--peer", default="./build-host-noasan/cits_peer")
    ap.add_argument("--pki-dir", default="./build-qnx/pki",
                    help="TS 103 097 test PKI written by qnx_vm.sh build-image ('' sends unsigned frames)")
    ap.add_argument("--url", default="http://127.0.0.1:9100/api/snapshot")
    ap.add_argument("--sigsegv-trials", type=int, default=30)
    ap.add_argument("--hang-trials", type=int, default=10)
    ap.add_argument("--storm-cycles", type=int, default=32)
    ap.add_argument("--out", default="docs/evidence/fault-campaign-qnx8.txt")
    args = ap.parse_args()
    if args.pki_dir:
        PKI_ARGS.extend(["--pki-dir", args.pki_dir])

    lines: list[str] = []

    def emit(msg: str) -> None:
        print(msg, flush=True)
        lines.append(msg)

    t_campaign = time.monotonic()
    planned_total = args.sigsegv_trials + args.hang_trials + (args.storm_cycles * 5)
    uname = run_ssh("uname -a")
    secpol = run_ssh("secpol -Q")
    ts_utc = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    emit(f"=== QNX-CITS LIVE {planned_total}-FAULT STATISTICAL RECOVERY CAMPAIGN ({ts_utc}) ===")
    emit(f"Target : {uname}")
    emit(f"Policy : {secpol}")
    parser_cfg = run_ssh("slog2info | grep 'cits-parser online' | tail -n 1 | sed -E 's/.*cits-parser online //'")
    emit(f"Parser : {parser_cfg or '(no startup line in slog2)'}")
    supervisor_cfg = run_ssh("grep -m1 CITS_SUPERVISOR_READY /tmp/sup.log")
    emit(f"Superv.: {supervisor_cfg or '(no CITS_SUPERVISOR_READY line in /tmp/sup.log)'}")
    emit(f"Traffic: {'ETSI TS 103 097 signed (' + args.pki_dir + ')' if args.pki_dir else 'unsigned test profile'}")
    emit("Method : ISO 26262-style controlled fault injection on patched Vanetza v26.09 (QEMU KVM x86_64)")
    emit("")

    # Establish active ETSI DENM EEBL hazard (60m ahead) -> BRAKE_ADVISORY
    run_peer(args.peer, "--cmd", "denm-eebl", "--station", "42007", "--denm-seq", "7", "--repeat", "2")
    time.sleep(0.25)
    base = get_snapshot(args.url)
    assert base["state"]["health"] == "NOMINAL", f"Expected NOMINAL, got {base['state']['health']}"
    assert base["state"]["advisory"] == "BRAKE_ADVISORY", f"Expected BRAKE_ADVISORY, got {base['state']['advisory']}"
    init_gen = base["state"]["advisor_gen"]
    init_ticks = base["state"]["tick_count"]
    init_miss = base["metrics"]["missed_deadlines"]
    emit(f"[BASELINE] advisor_gen={init_gen} ticks={init_ticks} advisory={base['state']['advisory']} "
         f"parser_pid={base['state']['parser_pid']} epoch={base['state']['active_epoch']} "
         f"miss={init_miss} max_jitter_ms={base['metrics']['max_tick_jitter_us']/1000.0:.2f}")
    emit("")

    false_clears = 0
    gen_changes = 0

    # ------------------------------------------------------------------
    # PHASE 1: Isolated Fast-Path SIGSEGV Crashes (0 ms backoff)
    # ------------------------------------------------------------------
    emit(f"--- PHASE 1: {args.sigsegv_trials}x Isolated Fast-Path SIGSEGV Crashes (10.3s spacing -> 0ms backoff) ---")
    sigsegv_ms: list[float] = []
    for trial in range(1, args.sigsegv_trials + 1):
        if trial > 1:
            time.sleep(10.3)
        # Refresh EEBL validity & verify healthy before fault
        run_peer(args.peer, "--cmd", "denm-eebl", "--station", "42007", "--denm-seq", "7", "--repeat", "1")
        time.sleep(0.10)
        before = get_snapshot(args.url)
        old_pid = before["state"]["parser_pid"]
        old_ep = before["state"]["active_epoch"]
        old_cr = before["metrics"]["parser_crashes"]
        old_ticks = before["state"]["tick_count"]

        run_peer(args.peer, "--cmd", "inject-sigsegv", "--repeat", "1")

        recovered = None
        t_start = time.monotonic()
        while time.monotonic() - t_start < 2.5:
            time.sleep(0.02)
            cur = get_snapshot(args.url)
            if cur["state"]["advisory"] == "CLEAR_NOMINAL":
                false_clears += 1
            if cur["state"]["advisor_gen"] != init_gen:
                gen_changes += 1
            if (cur["state"]["health"] == "NOMINAL"
                    and cur["metrics"]["parser_crashes"] >= old_cr + 1
                    and cur["state"]["parser_pid"] != old_pid
                    and cur["state"]["active_epoch"] > old_ep):
                recovered = cur
                break

        assert recovered is not None, f"SIGSEGV trial {trial} failed to recover within 2.5s"
        assert recovered["state"]["tick_count"] > old_ticks, "Advisor ticks stalled"
        assert recovered["metrics"]["last_parser_signal"] == 11, f"Expected SIGSEGV(11), got {recovered['metrics']['last_parser_signal']}"
        rec_ms = recovered["metrics"]["last_recovery_us"] / 1000.0
        sigsegv_ms.append(rec_ms)
        emit(f"  SIGSEGV #{trial:02d}/{args.sigsegv_trials}: pid {old_pid}->{recovered['state']['parser_pid']} "
             f"epoch {old_ep}->{recovered['state']['active_epoch']} recovery_ms={rec_ms:6.2f} "
             f"advisory={recovered['state']['advisory']} miss={recovered['metrics']['missed_deadlines']} "
             f"max_jitter_ms={recovered['metrics']['max_tick_jitter_us']/1000.0:.2f}")

    emit(f"PHASE 1 SUMMARY: {len(sigsegv_ms)}/{args.sigsegv_trials} SURVIVED | "
         f"min={min(sigsegv_ms):.2f} ms | median={statistics.median(sigsegv_ms):.2f} ms | "
         f"p95={percentile(sigsegv_ms, 0.95):.2f} ms | p99={percentile(sigsegv_ms, 0.99):.2f} ms | "
         f"max={max(sigsegv_ms):.2f} ms | mean={statistics.mean(sigsegv_ms):.2f} ms | false_clears={false_clears}")
    emit("")

    # ------------------------------------------------------------------
    # PHASE 2: Isolated 250ms Watchdog Hang -> SIGKILL Recoveries
    # ------------------------------------------------------------------
    emit(f"--- PHASE 2: {args.hang_trials}x Isolated 250ms Parser Hang -> Supervisor SIGKILL (10.5s spacing) ---")
    hang_ms: list[float] = []
    for trial in range(1, args.hang_trials + 1):
        time.sleep(10.5)
        run_peer(args.peer, "--cmd", "denm-eebl", "--station", "42007", "--denm-seq", "7", "--repeat", "1")
        time.sleep(0.10)
        before = get_snapshot(args.url)
        old_pid = before["state"]["parser_pid"]
        old_ep = before["state"]["active_epoch"]
        old_cr = before["metrics"]["parser_crashes"]

        run_peer(args.peer, "--cmd", "inject-hang", "--repeat", "1")

        recovered = None
        t_start = time.monotonic()
        while time.monotonic() - t_start < 3.5:
            time.sleep(0.025)
            cur = get_snapshot(args.url)
            if cur["state"]["advisory"] == "CLEAR_NOMINAL":
                false_clears += 1
            if cur["state"]["advisor_gen"] != init_gen:
                gen_changes += 1
            if (cur["state"]["health"] == "NOMINAL"
                    and cur["metrics"]["parser_crashes"] >= old_cr + 1
                    and cur["state"]["parser_pid"] != old_pid):
                recovered = cur
                break

        assert recovered is not None, f"Hang trial {trial} failed to recover within 3.5s"
        assert recovered["metrics"]["last_parser_signal"] == 9, f"Expected SIGKILL(9), got {recovered['metrics']['last_parser_signal']}"
        rec_ms = recovered["metrics"]["last_recovery_us"] / 1000.0
        hang_ms.append(rec_ms)
        emit(f"  HANG    #{trial:02d}/{args.hang_trials}: pid {old_pid}->{recovered['state']['parser_pid']} "
             f"epoch {old_ep}->{recovered['state']['active_epoch']} sig=9 post_detect_ms={rec_ms:6.2f} "
             f"advisory={recovered['state']['advisory']} miss={recovered['metrics']['missed_deadlines']}")

    emit(f"PHASE 2 SUMMARY: {len(hang_ms)}/{args.hang_trials} RECOVERED (SIGKILL=9) | "
         f"min={min(hang_ms):.2f} ms | median={statistics.median(hang_ms):.2f} ms | "
         f"max={max(hang_ms):.2f} ms | false_clears={false_clears}")
    emit("")

    # ------------------------------------------------------------------
    # PHASE 3: Rapid-Fire 5-Crash Storm Lockout & 8s Automatic Self-Heal Cycles
    # ------------------------------------------------------------------
    storm_total_faults = args.storm_cycles * 5
    emit(f"--- PHASE 3: {args.storm_cycles}x Rapid-Fire 5-Crash Storm Cycles ({storm_total_faults} SIGSEGVs -> Backoff Ladder + DEGRADED_LOCKED_OUT + 8s Auto-Heal) ---")
    time.sleep(10.5)
    storm_heal_secs: list[float] = []
    storm_burst_faults = 0
    storm_lockouts_ok = 0
    backoff_slot_ms: list[float] = []
    healed = None

    for cyc in range(1, args.storm_cycles + 1):
        # Keep ETSI DENM EEBL hazard fresh before each storm cycle
        run_peer(args.peer, "--cmd", "denm-eebl", "--station", "42007", "--denm-seq", "7", "--repeat", "1")
        time.sleep(0.08)
        saw_lockout = False
        lockout_ticks_start = 0
        cyc_recs: list[str] = []

        for burst in range(1, 6):
            pre = get_snapshot(args.url)
            old_cr = pre["metrics"]["parser_crashes"]
            run_peer(args.peer, "--cmd", "inject-sigsegv", "--repeat", "1")
            storm_burst_faults += 1
            t0 = time.monotonic()
            got_outcome = False
            while time.monotonic() - t0 < 2.5:
                time.sleep(0.025)
                cur = get_snapshot(args.url)
                if cur["state"]["advisory"] == "CLEAR_NOMINAL":
                    false_clears += 1
                if cur["state"]["advisor_gen"] != init_gen:
                    gen_changes += 1
                if cur["state"]["health"] == "DEGRADED_LOCKED_OUT":
                    saw_lockout = True
                    got_outcome = True
                    lockout_ticks_start = cur["state"]["tick_count"]
                    break
                if cur["state"]["health"] == "NOMINAL" and cur["metrics"]["parser_crashes"] >= old_cr + 1:
                    got_outcome = True
                    rm = cur["metrics"]["last_recovery_us"] / 1000.0
                    backoff_slot_ms.append(rm)
                    cyc_recs.append(f"{rm:.1f}")
                    break
            assert got_outcome, f"Storm cycle {cyc} burst {burst} timed out waiting for backoff/lockout"
            if saw_lockout:
                break

        assert saw_lockout, f"Storm cycle {cyc}: expected DEGRADED_LOCKED_OUT on 5th crash"
        storm_lockouts_ok += 1

        t_heal = time.monotonic()
        healed = None
        while time.monotonic() - t_heal < 12.0:
            time.sleep(0.15)
            cur = get_snapshot(args.url)
            if cur["state"]["advisory"] == "CLEAR_NOMINAL":
                false_clears += 1
            if cur["state"]["advisor_gen"] != init_gen:
                gen_changes += 1
            if cur["state"]["health"] == "NOMINAL" and cur["state"]["parser_pid"] > 0:
                healed = cur
                break

        assert healed is not None, f"Storm cycle {cyc}: supervisor did not auto-heal after 8s lockout cooldown"
        heal_sec = time.monotonic() - t_heal
        storm_heal_secs.append(heal_sec)
        ticks_delta = healed["state"]["tick_count"] - lockout_ticks_start
        emit(f"  STORM CYCLE #{cyc:02d}/{args.storm_cycles}: 5/5 crashes (backoff_ms=[{','.join(cyc_recs)}]) -> "
             f"DEGRADED_LOCKED_OUT -> AUTO-HEAL {heal_sec:.2f}s | pid={healed['state']['parser_pid']} "
             f"epoch={healed['state']['active_epoch']} lockout_ticks=+{ticks_delta} "
             f"advisory={healed['state']['advisory']} miss={healed['metrics']['missed_deadlines']}")

    assert healed is not None
    emit(f"PHASE 3 SUMMARY: {storm_lockouts_ok}/{args.storm_cycles} STORM LOCKOUTS & AUTO-HEALS ({storm_burst_faults} SIGSEGVs) | "
         f"cooldown_min={min(storm_heal_secs):.2f}s | cooldown_median={statistics.median(storm_heal_secs):.2f}s | "
         f"cooldown_max={max(storm_heal_secs):.2f}s | false_clears={false_clears}")
    emit("")

    final_ticks = healed["state"]["tick_count"]
    final_miss = healed["metrics"]["missed_deadlines"]
    final_jit = healed["metrics"]["max_tick_jitter_us"] / 1000.0
    total_faults = len(sigsegv_ms) + len(hang_ms) + storm_burst_faults
    emit("=== OVERALL CAMPAIGN VERDICT ===")
    emit(f"TOTAL_FAULTS_INJECTED = {total_faults} ({len(sigsegv_ms)} Isolated SIGSEGV + {len(hang_ms)} Hang SIGKILL + {storm_burst_faults} Storm-Cycle SIGSEGV across {storm_lockouts_ok} Lockouts)")
    advisor_restarted = gen_changes > 0 or healed["state"]["advisor_gen"] != init_gen
    emit(f"ADVISOR_UPTIME        = {'INTERRUPTED' if advisor_restarted else '100%'} (advisor_gen={init_gen}->{healed['state']['advisor_gen']}, gen_changes={gen_changes}, ticks={init_ticks}->{final_ticks})")
    emit(f"FALSE_CLEAR_ADVISORY  = {false_clears} (fail-conservative hold invariant)")
    emit(f"SIGSEGV_FAST_RECOVERY = min {min(sigsegv_ms):.2f} ms | median {statistics.median(sigsegv_ms):.2f} ms | p95 {percentile(sigsegv_ms, 0.95):.2f} ms | p99 {percentile(sigsegv_ms, 0.99):.2f} ms | max {max(sigsegv_ms):.2f} ms")
    emit(f"HANG_SIGKILL_RECOVERY = min {min(hang_ms):.2f} ms | median {statistics.median(hang_ms):.2f} ms | max {max(hang_ms):.2f} ms")
    emit(f"STORM_AUTO_HEAL       = {storm_lockouts_ok}/{args.storm_cycles} cycles | median {statistics.median(storm_heal_secs):.2f} s | max {max(storm_heal_secs):.2f} s")
    emit(f"QNX_50HZ_METRICS      = missed_deadlines={final_miss} (delta={final_miss - init_miss}) | max_tick_jitter_ms={final_jit:.2f}")
    emit(f"DURATION_S            = {time.monotonic() - t_campaign:.0f}")
    failures = ([f"false_clears={false_clears}"] if false_clears else []) + (["advisor restarted"] if advisor_restarted else [])
    emit("CAMPAIGN_FAIL: " + ", ".join(failures) if failures else "CAMPAIGN_PASS")

    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
