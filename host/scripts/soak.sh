#!/usr/bin/env bash
# 30 s CPU-saturation soak on a running QNX-CITS VM: four SCHED_RR 15 spin threads load every
# vCPU while signed EEBL traffic flows, one parser crash and one parser hang are injected, and
# the advisor's 50 Hz tick count is compared with wall time.
# Usage: ./host/scripts/soak.sh [OUT_FILE]   (start the VM with ./host/scripts/qnx_vm.sh up first)
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${1:-$REPO_DIR/docs/evidence/stress-soak-qnx8.txt}"
PEER_BIN="$REPO_DIR/build-host-noasan/cits_peer"
[ -x "$PEER_BIN" ] || PEER_BIN="$REPO_DIR/build-host-rel/cits_peer"
PKI_DIR="${CITS_PKI_DIR:-$REPO_DIR/build-qnx/pki}"
SSH_OPTS="-n -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -p 2222"
URL=http://127.0.0.1:9100/api/snapshot
HOG_SECS=30

peer() { "$PEER_BIN" --pki-dir "$PKI_DIR" --port 8947 "$@" >/dev/null; }
snap() { curl -fsS "$URL"; }

{
  echo "=== QNX-CITS STRESS SOAK: 4 x SCHED_RR 15 CPU HOGS + SIGNED TRAFFIC + FAULTS ($(date -u +%Y-%m-%dT%H:%M:%SZ)) ==="
  ssh $SSH_OPTS root@127.0.0.1 'uname -a; secpol -Q; grep -m1 CITS_SUPERVISOR_READY /tmp/sup.log'
  peer --cmd denm-eebl --station 42007 --denm-seq 7 --repeat 2
  sleep 0.3
  BEFORE=$(snap)
  echo "BEFORE_SOAK: $BEFORE"

  ssh $SSH_OPTS root@127.0.0.1 "on -T cits_ego_sim_t /proc/boot/cits-egosim --cpu-hog 4 $HOG_SECS" > /tmp/cits-hog.txt 2>&1 &
  HOG_PID=$!
  # Traffic for the whole hog window; the faults are 12 s apart so neither pays crash-window backoff.
  FAULTS=()
  START=$SECONDS
  while kill -0 "$HOG_PID" 2>/dev/null; do
    peer --cmd denm-eebl --station 42007 --denm-seq 7 --repeat 1
    t=$((SECONDS - START))
    if [ "${#FAULTS[@]}" -eq 0 ] && [ "$t" -ge 8 ]; then
      peer --cmd inject-sigsegv --repeat 1
      sleep 0.5
      FAULTS+=("$(snap)")
    elif [ "${#FAULTS[@]}" -eq 1 ] && [ "$t" -ge 20 ]; then
      peer --cmd inject-hang --repeat 1
      sleep 0.9
      FAULTS+=("$(snap)")
    fi
    sleep 0.5
  done
  wait "$HOG_PID"
  cat /tmp/cits-hog.txt
  AFTER=$(snap)
  echo "AFTER_SOAK : $AFTER"

  python3 - "$BEFORE" "$AFTER" "${FAULTS[@]}" << 'PYEOF'
import json, sys
b, a = json.loads(sys.argv[1]), json.loads(sys.argv[2])
crash, hang = (json.loads(x) for x in sys.argv[3:5])
# A starved ego-pose feed would read DEGRADED_NO_EGO_POSE (the feed runs at RR 22, above the hogs);
# both allowed states mean the new epoch has delivered a frame, which is what recovery requires.
healthy = {"NOMINAL", "DEGRADED_NO_EGO_POSE"}
for label, s, sig, crashes in (("SIGSEGV", crash, 11, 1), ("HANG", hang, 9, 2)):
    m = s["metrics"]
    assert s["state"]["health"] in healthy, f"{label}: parser not recovered under load: {s['state']['health']}"
    assert m["parser_crashes"] - b["metrics"]["parser_crashes"] == crashes, f"{label}: unexpected fault count {m['parser_crashes']}"
    assert m["last_parser_signal"] == sig, f"{label}: expected signal {sig}, got {m['last_parser_signal']}"
    print(f"SOAK_{label}_RECOVERY recovery_ms={m['last_recovery_us'] / 1000.0:.2f} signal={sig} "
          f"faults={crashes} health_during_load={s['state']['health']} advisory={s['state']['advisory']}")
elapsed_ms = a["state"]["now_mono_ms"] - b["state"]["now_mono_ms"]
ticks = a["state"]["tick_count"] - b["state"]["tick_count"]
expected = elapsed_ms / 20.0
missed = a["metrics"]["missed_deadlines"] - b["metrics"]["missed_deadlines"]
assert a["state"]["advisory"] == "BRAKE_ADVISORY", a["state"]["advisory"]
assert a["state"]["advisor_gen"] == b["state"]["advisor_gen"], "advisor restarted during the soak"
assert a["metrics"]["parser_crashes"] - b["metrics"]["parser_crashes"] == 2, "extra parser faults during the soak"
print(f"SOAK_SUMMARY policy_id=0x{a['state']['policy_id']:08x} elapsed_ms={elapsed_ms} advisor_ticks={ticks} "
      f"expected_50hz={expected:.1f} ratio={ticks / expected:.4f} missed_deadlines_gt5ms={missed} "
      f"max_jitter_us_since_boot={a['metrics']['max_tick_jitter_us']} health={a['state']['health']} "
      f"advisory={a['state']['advisory']}")
PYEOF
} | tee "$OUT"
