#!/usr/bin/env bash
set -euo pipefail

# One-command lifecycle & live verification script for QNX-CITS on QNX OS 8.0 KVM QEMU.
# Usage: ./host/scripts/qnx_vm.sh [build-image|up|down|status|verify|restart-monolith]

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VM_DIR="${CITS_VM_DIR:-$HOME/qnx-vm-cits}"
QNX_SDP="${QNX_SDP:-$HOME/qnx800}"
if [ -x "$REPO_DIR/build-host-noasan/cits_peer" ]; then
  PEER_BIN="$REPO_DIR/build-host-noasan/cits_peer"
else
  PEER_BIN="$REPO_DIR/build-host-rel/cits_peer"
fi

SSH_OPTS="-n -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -p 2222"

cmd="${1:-status}"

ensure_sdp() {
  if [ -z "${QNX_HOST:-}" ]; then
    # shellcheck disable=SC1091
    source "$QNX_SDP/qnxsdp-env.sh" >/dev/null
  fi
}

vm_running() {
  [ -f "$VM_DIR/qemu.pid" ] && kill -0 "$(cat "$VM_DIR/qemu.pid")" 2>/dev/null
}

do_build_image() {
  ensure_sdp
  cd "$REPO_DIR"
  cmake --build build-qnx -j "$(nproc)"
  rm -rf build-qnx/stage && mkdir -p build-qnx/stage
  for b in cits-advisor cits-parser cits-supervisor cits-telemetry cits-egosim cits-baseline-monolith; do
    cp "build-qnx/$b" "build-qnx/stage/$b"
    ntox86_64-strip "build-qnx/stage/$b"
  done
  cp "$QNX_TARGET/x86_64/lib/libstdc++.so.6.0.30" build-qnx/stage/libstdc++.so.6
  ntox86_64-strip build-qnx/stage/libstdc++.so.6
  cp "$QNX_TARGET/x86_64/usr/sbin/tracelogger" build-qnx/stage/tracelogger
  ntox86_64-strip build-qnx/stage/tracelogger

  cat secpol/base_system.secpol secpol/cits_rules.secpol > secpol/cits_full.secpol
  secpolcompile -o build-qnx/secpol.bin secpol/cits_full.secpol

  mkdir -p "$VM_DIR/local/snippets"
  cat > "$VM_DIR/local/snippets/ifs_files.custom" << EOF
[perms=0755] cits-advisor=$REPO_DIR/build-qnx/stage/cits-advisor
[perms=0755] cits-parser=$REPO_DIR/build-qnx/stage/cits-parser
[perms=0755] cits-supervisor=$REPO_DIR/build-qnx/stage/cits-supervisor
[perms=0755] cits-telemetry=$REPO_DIR/build-qnx/stage/cits-telemetry
[perms=0755] cits-egosim=$REPO_DIR/build-qnx/stage/cits-egosim
[perms=0755] cits-baseline-monolith=$REPO_DIR/build-qnx/stage/cits-baseline-monolith
[perms=0755] tracelogger=$REPO_DIR/build-qnx/stage/tracelogger
[perms=0755] libstdc++.so.6=$REPO_DIR/build-qnx/stage/libstdc++.so.6
EOF

  # Launch cits-supervisor (and its confined children) directly at QNX boot under kernel boot
  # context so SSH user_root_t NEVER needs settypeid:cits_advisor_t or pathspace privileges!
  cat > "$VM_DIR/local/snippets/post_start.custom" << 'EOF'
echo "---> Starting QNX-CITS immutable secpol stack at boot"
on -T cits_supervisor_t /proc/boot/cits-supervisor --bin-dir /proc/boot --allow-fault-inject > /tmp/sup.log 2>&1 &
sleep 1
on -T cits_ego_sim_t /proc/boot/cits-egosim --speed 2500 --heading 0 --loop >/dev/null 2>&1 &
on -T cits_monolith_t /proc/boot/cits-baseline-monolith --udp-port 8948 --http-port 9101 --allow-fault-inject > /tmp/mono.log 2>&1 &
EOF

  cd "$VM_DIR"
  mkqnximage --type=qemu --arch=x86_64 --data-size=512 \
    --secpol=secure \
    --policy="$REPO_DIR/secpol/cits_full.secpol" \
    --ssh-ident="$HOME/.ssh/id_ed25519.pub" \
    --clean --noprompt
  echo "QNX_IMAGE_BUILT_OK dir=$VM_DIR"
}

do_down() {
  if [ -f "$VM_DIR/qemu.pid" ]; then
    kill "$(cat "$VM_DIR/qemu.pid")" 2>/dev/null || true
    rm -f "$VM_DIR/qemu.pid"
  fi
  pkill -f "$VM_DIR/output" 2>/dev/null || true
  echo "QNX_VM_STOPPED"
}

do_up() {
  do_down >/dev/null 2>&1 || true
  sleep 1
  KVM_FLAGS="-enable-kvm -cpu host,host-phys-bits-limit=39"
  if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then
    KVM_FLAGS=""
  fi
  # shellcheck disable=SC2086
  qemu-system-x86_64 \
    -daemonize $KVM_FLAGS -smp 4 -m 2G \
    -drive "file=$VM_DIR/output/disk-qemu.vmdk,if=ide,id=drv0" \
    -kernel "$VM_DIR/output/ifs.bin" \
    -object rng-random,filename=/dev/urandom,id=rng0 \
    -device virtio-rng-pci,rng=rng0 \
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=udp:127.0.0.1:8947-:8947,hostfwd=udp:127.0.0.1:8948-:8948,hostfwd=tcp:127.0.0.1:9100-:9100,hostfwd=tcp:127.0.0.1:9101-:9101 \
    -device virtio-net-pci,netdev=net0,mac=52:54:00:91:01:ea \
    -display none \
    -serial "file:$VM_DIR/serial.log" \
    -pidfile "$VM_DIR/qemu.pid"

  for i in $(seq 1 40); do
    if ssh $SSH_OPTS -o ConnectTimeout=2 root@127.0.0.1 "uname -a" 2>/dev/null; then
      break
    fi
    sleep 1
  done

  ssh $SSH_OPTS root@127.0.0.1 '
    for _ in 1 2 3 4 5; do
      [ -e /dev/cits/state ] && break
      sleep 0.5
    done
    cat /tmp/sup.log || true
    secpol -Q
  '
  echo "QNX_CITS_STACK_UP qnx_http=http://127.0.0.1:9100 monolith_http=http://127.0.0.1:9101"
}

do_restart_monolith() {
  ssh $SSH_OPTS root@127.0.0.1 '
    slay -f cits-baseline-monolith 2>/dev/null || true
    on -T cits_monolith_t /proc/boot/cits-baseline-monolith --udp-port 8948 --http-port 9101 --allow-fault-inject > /tmp/mono.log 2>&1 &
    sleep 0.5
  '
  echo "MONOLITH_RESTARTED"
}

do_verify() {
  mkdir -p "$REPO_DIR/docs/evidence"
  if [ "${2:-}" = "--update-evidence" ]; then
    OUT="$REPO_DIR/docs/evidence/live-qnx-verification.txt"
  else
    OUT="/tmp/qnx-cits-verify-latest.txt"
  fi
  if [ ! -x "$PEER_BIN" ]; then
    echo "ERROR: $PEER_BIN missing — build host targets first (cmake --build build-host-noasan --target cits_peer)" >&2
    exit 1
  fi
  {
    echo "=== QNX-CITS LIVE VERIFICATION RUN ($(date -u +%Y-%m-%dT%H:%M:%SZ)) ==="
    ssh $SSH_OPTS root@127.0.0.1 '
      set -e
      echo "[GUEST] uname -a:"
      uname -a
      echo "[GUEST] secpol -Q:"
      secpol -Q
      echo "[GUEST] /dev/cits mounts (all owned 2003:2003 with POSIX ACLs):"
      ls -la /dev/cits/
      echo "[L4.1] Alert-2 Root Escalation Denial — SSH user_root_t MUST be blocked from cits_advisor_t & cits_supervisor_t:"
      if on -T cits_advisor_t /proc/boot/cits-advisor --probe-impostor 2>&1; then
        echo "FAIL: user_root_t unexpectedly transitioned into cits_advisor_t"
        exit 1
      fi
      if on -T cits_supervisor_t /proc/boot/cits-supervisor 2>&1; then
        echo "FAIL: user_root_t unexpectedly transitioned into cits_supervisor_t"
        exit 1
      fi
      echo "[L4.2] Anti-Impostor Attach Probe — root (uid=0) MUST get EPERM on resmgr_attach(/dev/cits/ingest):"
      /proc/boot/cits-advisor --probe-impostor
      echo "[L4.3] Metadata Immutability Probe — chmod /dev/cits/ingest MUST fail with EROFS:"
      if chmod 000 /dev/cits/ingest 2>&1; then
        echo "FAIL: chmod /dev/cits/ingest succeeded"
        exit 1
      fi
      echo "[L4.4] cits_ego_sim_t Breakout Probes (no net, no ingest, no ctl, no disk):"
      on -T cits_ego_sim_t /proc/boot/cits-egosim --probe-breakout
    '

    echo "[L3.1] Normal cruise CAM -> CLEAR_NOMINAL (with live nearest_station kinematics)"
    "$PEER_BIN" --port 8947 --port 8948 --cmd cam-normal --station 41001 --repeat 2
    sleep 0.3
    Q1=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    M1=$(curl -fsS http://127.0.0.1:9101/api/snapshot)
    echo "  QNX : $Q1"
    echo "  MONO: $M1"
    echo "$Q1" | grep -q '"advisory":"CLEAR_NOMINAL"'

    echo "[L3.2] Official ETSI DENM EEBL (Cause 99, SubCause 1, 60m) -> BRAKE_ADVISORY"
    "$PEER_BIN" --port 8947 --port 8948 --cmd denm-eebl --station 42007 --denm-seq 7 --repeat 2
    sleep 0.3
    Q2=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    M2=$(curl -fsS http://127.0.0.1:9101/api/snapshot)
    echo "  QNX : $Q2"
    echo "  MONO: $M2"
    echo "$Q2" | grep -q '"advisory":"BRAKE_ADVISORY"'

    echo "[L5.1] Simultaneous A/B SIGSEGV Crash Injection (same packet to :8947 & :8948)"
    "$PEER_BIN" --port 8947 --port 8948 --cmd inject-sigsegv --repeat 1
    sleep 0.4
    Q3=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    echo "  QNX (SURVIVED + RECOVERED): $Q3"
    python3 - "$Q2" "$Q3" << 'PYEOF'
import json, sys
q2 = json.loads(sys.argv[1])
q3 = json.loads(sys.argv[2])
assert q3["state"]["health"] == "NOMINAL", f"expected NOMINAL, got {q3['state']['health']}"
assert q3["state"]["tick_count"] > q2["state"]["tick_count"], "advisor tick_count did not advance"
assert q3["metrics"]["parser_crashes"] > q2["metrics"]["parser_crashes"], "parser_crashes did not increment"
assert q3["metrics"]["last_recovery_us"] > 0, "last_recovery_us was not measured"
print(f"  ASSERT_OK: advisor_ticks={q2['state']['tick_count']}->{q3['state']['tick_count']} crashes={q3['metrics']['parser_crashes']} recovery_ms={q3['metrics']['last_recovery_us']/1000.0:.2f}")
PYEOF
    if curl -fsS --max-time 2 http://127.0.0.1:9101/api/snapshot >/dev/null 2>&1; then
      echo "  FAIL: MONO UNEXPECTEDLY_ALIVE"
      exit 1
    fi
    if ssh $SSH_OPTS root@127.0.0.1 'pidin -F "%a %n" | grep -q cits-baseline-monolith'; then
      echo "  FAIL: cits-baseline-monolith process still present in pidin"
      exit 1
    fi
    echo "  MONO: DEAD_SIGSEGV_CONFIRMED (HTTP :9101 refused + absent from QNX pidin)"

    echo "[L5.2] DENM ActionID Cancellation + Ambulance Approaching -> EMERGENCY_VEHICLE"
    "$PEER_BIN" --port 8947 --cmd denm-cancel --station 42007 --denm-seq 7 --repeat 1
    "$PEER_BIN" --port 8947 --cmd cam-ambulance --station 91101 --repeat 2
    sleep 0.3
    Q4=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    echo "  QNX : $Q4"
    echo "$Q4" | grep -q '"advisory":"EMERGENCY_VEHICLE"'

    echo "[L5.3] Parser Hang Injection -> 250ms Watchdog -> Supervisor SIGKILL + Respawn"
    "$PEER_BIN" --port 8947 --cmd inject-hang --repeat 1
    sleep 0.7
    Q5=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    echo "  QNX : $Q5"
    python3 - "$Q4" "$Q5" << 'PYEOF'
import json, sys
q4 = json.loads(sys.argv[1])
q5 = json.loads(sys.argv[2])
assert q5["state"]["health"] == "NOMINAL", f"expected NOMINAL after hang recovery, got {q5['state']['health']}"
assert q5["metrics"]["parser_crashes"] > q4["metrics"]["parser_crashes"], "hang SIGKILL crash count did not increment"
assert q5["metrics"]["last_parser_signal"] == 9, f"expected SIGKILL(9), got {q5['metrics']['last_parser_signal']}"
print(f"  ASSERT_OK: hang_kill sig=9 crashes={q5['metrics']['parser_crashes']} recovery_ms={q5['metrics']['last_recovery_us']/1000.0:.2f}")
PYEOF

    echo "[L5.4] Fresh CAM Hard Braking + Malformed Garbage + 40 Distant Sybil Flood"
    "$PEER_BIN" --port 8947 --cmd cam-brake --station 42009 --repeat 2
    "$PEER_BIN" --port 8947 --cmd malformed --repeat 10 --interval-ms 5
    "$PEER_BIN" --port 8947 --cmd flood-sybil --repeat 40 --interval-ms 10
    sleep 0.3
    Q6=$(curl -fsS http://127.0.0.1:9100/api/snapshot)
    echo "  QNX : $Q6"
    echo "$Q6" | grep -q '"advisory":"BRAKE_ADVISORY"'

    echo "[GUEST] Final /dev/cits/metrics & slog2info:"
    ssh $SSH_OPTS root@127.0.0.1 '
      cat /dev/cits/metrics
      slog2info | grep -i cits | tail -n 30 || true
    '
    echo "ALL_LIVE_QNX_VERIFY_ASSERTIONS_PASSED"
  } | tee "$OUT"
  echo "EVIDENCE_SAVED=$OUT"
}

case "$cmd" in
  build-image) do_build_image ;;
  up) do_up ;;
  down) do_down ;;
  restart-monolith) do_restart_monolith ;;
  verify) do_verify "$@" ;;
  status)
    if vm_running; then
      echo "QNX_VM_RUNNING pid=$(cat "$VM_DIR/qemu.pid")"
      curl -s --max-time 2 http://127.0.0.1:9100/api/snapshot | head -c 300; echo ""
    else
      echo "QNX_VM_STOPPED"
    fi
    ;;
  *)
    echo "Usage: $0 [build-image|up|down|status|verify|restart-monolith]"
    exit 1
    ;;
esac
