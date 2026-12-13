#!/bin/bash
# Soundeet test run: builds, deploys to the QNX VM, runs every crash and alarm test,
# prints PASS/FAIL per test and stops everything it started.
#
#   bash tests/run_all.sh          run all tests (about 2 minutes)
#   bash tests/run_all.sh --stop   only stop Soundeet programs running on QNX
#
# Settings (environment): SOUNDEET_QNX (default qnxuser@192.168.122.10),
# QNX_SDP_ENV (default ~/qnx800/qnxsdp-env.sh).
# It refuses to start if Soundeet is already running on QNX, so it never stops
# programs it did not start, unless you ask with --stop.

SOUNDEET_QNX=${SOUNDEET_QNX:-qnxuser@192.168.122.10}
QNX_SDP_ENV=${QNX_SDP_ENV:-$HOME/qnx800/qnxsdp-env.sh}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
W=$(mktemp -d)
PROGS="alarm_core sensor ack supervisor udp_gw sd_pub"
pass=0; fail=0; failed=()

q() { ssh -o BatchMode=yes -o ConnectTimeout=5 "$SOUNDEET_QNX" "$@" 2> >(grep -v '^\*\*' >&2); }

# Lists "pid name" for the Soundeet programs owned by the QNX login user.
LIST='u=$(id -un); for f in /proc/[0-9]*/as; do p=${f#/proc/}; p=${p%/as};
  ls -l $f 2>/dev/null | grep -q " $u " || continue
  set -- $(pidin -p $p -f an 2>/dev/null | tail -n +2); n=${2:-}
  case "$n" in *tmp/supervisor|*tmp/alarm_core|*tmp/sensor|*tmp/udp_gw|*tmp/sd_pub) echo "$p $n";; esac; done'
# Stops them, supervisor first so it cannot restart the others.
STOP="$LIST"' > /tmp/sd_list; for p in $(grep tmp/supervisor /tmp/sd_list | cut -d" " -f1); do kill $p; done
  sleep 0.5; for p in $(cut -d" " -f1 /tmp/sd_list); do kill $p 2>/dev/null; done; sleep 1; rm -f /tmp/sd_list'
START='cd /tmp; nohup /tmp/supervisor > /tmp/sup.log 2>&1 & nohup /tmp/udp_gw > /tmp/gw.log 2>&1 & sleep 1'
CLEAN='rm -f /tmp/soundeet_state /tmp/soundeet_state.tmp; rmdir /tmp/soundeet_state.tmp 2>/dev/null; true'

ok()   { echo "  PASS  $1"; pass=$((pass+1)); }
bad()  { echo "  FAIL  $1"; fail=$((fail+1)); failed+=("$1"); }
check() { local name=$1; shift; if "$@"; then ok "$name"; else bad "$name"; fi; }
has()  { grep -Eq -- "$2" "$1"; }          # has FILE REGEX
hasnt() { ! grep -Eq -- "$2" "$1"; }
# list_after FILE REGEX: the alarm list printed right after the first line matching REGEX
list_after() { awk -v re="$2" 'f==0 && $0 ~ re {f=1; next}
  f==1 && /^---- alarm list ----$/ {f=2; next} f==2 && /^-{20}$/ {exit} f==2 {print}' "$1"; }
log_from() { q "tail -n +$(( $1 + 1 )) /tmp/sup.log" > "$W/$2"; }   # log_from LINE NAME
lines() { q 'wc -l < /tmp/sup.log' | tr -d ' '; }
# Wait on QNX until REGEX appears in sup.log after line N, then run CMD there.
wait_then() { q "n=$1; t=0; while ! tail -n +\$((n+1)) /tmp/sup.log | grep -Eq '$2'; do
  sleep 0.2; t=\$((t+1)); [ \$t -gt 300 ] && echo TIMEOUT && exit 1; done; $3"; }
blackout() { QNX=${SOUNDEET_QNX#*@} bash "$ROOT/sim/blackout.sh" > "$W/blackout.$1.log" 2>&1; }
udp() { echo "$1" > "/dev/udp/${SOUNDEET_QNX#*@}/5005"; }
cleanup() { q "$STOP; $CLEAN" >/dev/null 2>&1; rm -rf "$W"; }

if [ "${1:-}" = "--stop" ]; then
  q "$LIST"; q "$STOP"; echo "stopped; still running:"; q "$LIST"; exit 0; fi

echo "== build"
source "$QNX_SDP_ENV" >/dev/null || { echo "cannot source $QNX_SDP_ENV"; exit 2; }
cd "$ROOT/core" || exit 2
for p in alarm_core sensor ack supervisor sd_pub; do
  qcc -Vgcc_ntox86_64 -Wall -o $p $p.c || { echo "build failed: $p"; exit 2; }; done
qcc -Vgcc_ntox86_64 -Wall -o udp_gw udp_gw.c -lsocket || { echo "build failed: udp_gw"; exit 2; }

echo "== deploy to $SOUNDEET_QNX"
q true || { echo "cannot reach $SOUNDEET_QNX (is the VM up and has it an address?)"; exit 2; }
running=$(q "$LIST")
if [ -n "$running" ]; then
  echo "Soundeet is already running on QNX, not touching it:"; echo "$running"
  echo "stop it first (bash tests/run_all.sh --stop)"; exit 2; fi
trap cleanup EXIT
scp -q -o BatchMode=yes $PROGS "$SOUNDEET_QNX:/tmp/" 2> >(grep -v '^\*\*' >&2) || { echo "copy failed"; exit 2; }
scp -q -o BatchMode=yes "$ROOT/config/causes.conf" "$SOUNDEET_QNX:/tmp/soundeet_causes.conf" 2> >(grep -v '^\*\*' >&2) || { echo "copy of cause table failed"; exit 2; }
q "cd /tmp && chmod +x $PROGS && $CLEAN"

echo "== phase 1: crash during and after a blackout, silent sensors, acks"
q "$START"
sleep 1; log_from 0 start.log
check "log files fill while running (no buffering)" has "$W/start.log" '^core pid [0-9]+ ready'
check "cause table loaded from config/causes.conf (5 links)" has "$W/start.log" '^cause table: 5 links from /tmp/soundeet_causes.conf'
# Sensor 2 (test pair) must be in alarm before the blackout, to show two incidents.
wait_then 0 'sensor 2: .*-> ACTIVE-UNACK' true >/dev/null
n=$(lines)
blackout 1 & bpid=$!
wait_then "$n" 'sensor 15: .*-> ACTIVE-UNACK' 'kill $(grep -E "^core pid" /tmp/sup.log | tail -1 | cut -d" " -f3)'
wait $bpid; sleep 7
log_from "$n" p1.log
list_after "$W/p1.log" 'sensor 15: normal -> ACTIVE-UNACK' > "$W/before"
list_after "$W/p1.log" '^restored [0-9]+ alarms' > "$W/after"
check "crash mid-blackout: core restarts and restores its alarms" has "$W/p1.log" '^restored [0-9]+ alarms from'
check "crash mid-blackout: alarm list identical after restart" \
  bash -c "[ -s '$W/before' ] && diff -q '$W/before' '$W/after' >/dev/null"
check "first-out per incident: sensor 10 for the blackout" has "$W/after" '^sensor 10  ACTIVE-UNACK +<< FIRST-OUT'
check "first-out per incident: sensor 2 for its test pair" has "$W/after" '^sensor  2  ACTIVE-UNACK +<< FIRST-OUT'
check "suppression: 11-14 suppressed by sensor 10" \
  bash -c "[ \$(grep -Ec '^sensor 1[1-4]  suppressed +\(cause: sensor 10\)' '$W/after') = 4 ]"
check "sensor 15 waiting for ack, no first-out marker" has "$W/after" '^sensor 15  ACTIVE-UNACK *$'
check "no false reboot detection on a crash" hasnt "$W/p1.log" '^reboot since save'
check "silent sensors: 10-15 flagged after the simulator stops" \
  bash -c "[ \$(grep -Ec '^sensor 1[0-5]: NOT REPORTING' '$W/p1.log') = 6 ]"
check "silent sensors: live sensors 1 and 2 never flagged" hasnt "$W/p1.log" '^sensor [12]: NOT REPORTING'

n=$(lines)
q 'kill $(grep -E "^core pid" /tmp/sup.log | tail -1 | cut -d" " -f3)'; sleep 8
log_from "$n" p2.log
list_after "$W/p2.log" '^restored [0-9]+ alarms' > "$W/after2"
check "crash after blackout: 10 and 15 stay cleared-unack" \
  bash -c "grep -Eq '^sensor 10  cleared-unack' '$W/after2' && grep -Eq '^sensor 15  cleared-unack' '$W/after2'"
check "silent sensors: flagged again after a core restart" \
  bash -c "[ \$(grep -Ec '^sensor 1[0-5]: NOT REPORTING' '$W/p2.log') = 6 ]"

n=$(lines); q /tmp/ack >/dev/null; sleep 1; log_from "$n" p3.log
check "operator ack clears 10 and 15" \
  bash -c "grep -Eq '^operator ack sensor 10: cleared-unack -> normal' '$W/p3.log' && grep -Eq '^operator ack sensor 15: cleared-unack -> normal' '$W/p3.log'"

n=$(lines)
blackout 2 & bpid=$!
wait_then "$n" 'sensor 15: .*-> ACTIVE-UNACK' '/tmp/ack' >/dev/null
wait $bpid; log_from "$n" p4.log
check "silent sensor reports again when readings return" has "$W/p4.log" '^sensor 10: reporting again'
check "second blackout gets its own first-out (sensor 10)" has "$W/p4.log" '^sensor 10  ACTIVE-UNACK +<< FIRST-OUT'
list_after "$W/p4.log" '^operator ack sensor 10: ACTIVE-UNACK -> active-acked' > "$W/acked"
check "ack during blackout keeps first-out on sensor 10" has "$W/acked" '^sensor 10  active-acked +<< FIRST-OUT'

n=$(lines)
# block saving: a directory where the core writes its temp file (retry: the core may
# be mid-save, holding that name for a moment)
q 'i=0; until mkdir /tmp/soundeet_state.tmp 2>/dev/null; do i=$((i+1)); [ $i -gt 50 ] && exit 1; sleep 0.05; done
   sleep 1; o=$(/tmp/ack 2>&1); echo "ack-blocked: $o exit=$?"
   sleep 2; rmdir /tmp/soundeet_state.tmp; sleep 1
   o=$(/tmp/ack 2>&1); echo "ack-after: $o exit=$?"; sleep 2' > "$W/p5ack.out"
log_from "$n" p5.log
check "failed save prints a warning" has "$W/p5.log" '^WARNING: alarm list NOT saved'
check "warning clears when saving works again" has "$W/p5.log" '^alarm list saving works again'
check "unsaved reading is not confirmed: sensor holds and resends it" has "$W/p5.log" '^sensor [12]: seq [0-9]+ not saved by the core, holding and resending'
check "held reading confirmed once saving works (no gap in the log)" \
  bash -c "awk '/not saved by the core/{h=NR} /^alarm list saving works again/{w=NR} END{exit !(h && w && h < w)}' '$W/p5.log'"
check "operator ack while saving fails: told it is NOT saved (exit 1)" \
  bash -c "grep -Eq '^ack-blocked: ack applied but NOT saved.*exit=1' '$W/p5ack.out'"
check "operator ack once saving works again: confirmed (exit 0)" \
  bash -c "grep -Eq '^ack-after: ack sent.*exit=0' '$W/p5ack.out'"

echo "== phase 2: reboot (simulated by changing the boot time in the save file)"
n=$(lines)
# raise 10 then 15 directly (no scenario that could clear 10 while we freeze),
# then freeze: sensor 10 active-unacked, 15 active-acked, stop everything at once
udp "10 90"; sleep 0.6; udp "15 90"
wait_then "$n" 'sensor 15: .*-> ACTIVE-UNACK' "/tmp/ack 15; $STOP" >/dev/null
q "printf '\\001\\000\\000\\000\\000\\000\\000\\000' | dd of=/tmp/soundeet_state bs=1 seek=8 count=8 conv=notrunc 2>/dev/null"
q "$START"; sleep 2
udp "10 90"; sleep 1; udp "15 20"; sleep 1; udp "10 20"; sleep 16
log_from 0 r.log
list_after "$W/r.log" '^restored [0-9]+ alarms' > "$W/rafter"
check "reboot detected, active alarms marked unverified" has "$W/r.log" '^reboot since save .* [2-9] active alarms unverified'
check "after reboot: sensor 10 UNVERIFIED-UNACK, still first-out" has "$W/rafter" '^sensor 10  UNVERIFIED-UNACK << FIRST-OUT'
check "after reboot: sensor 15 unverified-acked (ack remembered)" has "$W/rafter" '^sensor 15  unverified-acked'
check "unverified + high reading -> ACTIVE-UNACK" has "$W/r.log" '^sensor 10: UNVERIFIED-UNACK -> ACTIVE-UNACK'
check "unverified-acked + normal reading -> normal" has "$W/r.log" '^sensor 15: unverified-acked -> normal'
check "after reboot: new sensor readings accepted (no false duplicates)" has "$W/r.log" '^sensor [12]: .* -> '

echo "== phase 3: cause table from a config file"
CORE_KILL='kill $(grep -E "^core pid" /tmp/sup.log | tail -1 | cut -d" " -f3)'
# a site that decides bilge level (15) follows the blackout too: one more line in the file
q "/tmp/ack >/dev/null; cp /tmp/soundeet_causes.conf /tmp/causes.keep; echo '15 10' >> /tmp/soundeet_causes.conf"
n=$(lines); q "$CORE_KILL"; sleep 2
blackout 4 & bpid=$!
wait_then "$n" 'sensor 15: .*-> (ACTIVE-UNACK|suppressed)' true >/dev/null; sleep 1
wait $bpid; log_from "$n" c1.log
check "changed cause table is used after a core restart (6 links)" has "$W/c1.log" '^cause table: 6 links from /tmp/soundeet_causes.conf'
check "config change: bilge (15) now held back by the blackout" has "$W/c1.log" '^sensor 15: normal -> suppressed'
# a broken file (a sensor causing itself) is rejected as a whole, with the line and reason
q "/tmp/ack >/dev/null; printf '11 10\\n10 10\\n' > /tmp/soundeet_causes.conf"
n=$(lines); q "$CORE_KILL"; sleep 2; log_from "$n" c2.log
check "bad cause table rejected with line and reason, built-in table used" has "$W/c2.log" '^cause table: /tmp/soundeet_causes.conf line 2: a sensor cannot cause itself; using the built-in table'
q "printf '12 11\\n11 10\\n' > /tmp/soundeet_causes.conf"
n=$(lines); q "$CORE_KILL"; sleep 2; log_from "$n" c3.log
check "cause chains rejected (a cause with its own cause)" has "$W/c3.log" '^cause table: /tmp/soundeet_causes.conf: a cause has a cause of its own'
q "mv /tmp/causes.keep /tmp/soundeet_causes.conf"

echo
echo "== $pass passed, $fail failed"
for f in "${failed[@]}"; do echo "   failed: $f"; done
[ "$fail" = 0 ]
