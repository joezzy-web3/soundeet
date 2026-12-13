#!/bin/bash
# Soundeet live dashboard, one command:
#   bash dashboard/start.sh
# Builds the QNX programs, copies them to the VM, starts Soundeet there (supervisor,
# Alarm Core, sensors 1 and 2, UDP gateway), then runs the dashboard at
# http://127.0.0.1:8080. Ctrl-C stops the dashboard and the Soundeet programs it started.
# Run the blackout in another tab to see an incident:  bash sim/blackout.sh
#
# If Soundeet is already running on QNX it does not touch it and only shows it
# (view only). Settings: SOUNDEET_QNX (default qnxuser@192.168.122.10),
# QNX_SDP_ENV (default ~/qnx800/qnxsdp-env.sh), PORT (default 8080).

SOUNDEET_QNX=${SOUNDEET_QNX:-qnxuser@192.168.122.10}
QNX_SDP_ENV=${QNX_SDP_ENV:-$HOME/qnx800/qnxsdp-env.sh}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PROGS="alarm_core sensor ack supervisor udp_gw sd_pub"
export SOUNDEET_QNX
# private settings (web relay key); .env is never committed
if [ -f "$ROOT/.env" ]; then set -a; . "$ROOT/.env"; set +a; fi

q() { ssh -o BatchMode=yes -o ConnectTimeout=5 "$SOUNDEET_QNX" "$@" 2> >(grep -v '^\*\*' >&2); }
LIST='u=$(id -un); for f in /proc/[0-9]*/as; do p=${f#/proc/}; p=${p%/as};
  ls -l $f 2>/dev/null | grep -q " $u " || continue
  set -- $(pidin -p $p -f an 2>/dev/null | tail -n +2); n=${2:-}
  case "$n" in *tmp/supervisor|*tmp/alarm_core|*tmp/sensor|*tmp/udp_gw) echo "$p $n";; esac; done'

command -v node >/dev/null || { echo "node is not installed"; exit 2; }
q true || { echo "cannot reach $SOUNDEET_QNX: is the QNX VM running? (start steps: see README)"; exit 2; }

echo "== build"
source "$QNX_SDP_ENV" >/dev/null || { echo "cannot source $QNX_SDP_ENV"; exit 2; }
cd "$ROOT/core" || exit 2
for p in alarm_core sensor ack supervisor sd_pub; do
  qcc -Vgcc_ntox86_64 -Wall -o $p $p.c || { echo "build failed: $p"; exit 2; }; done
qcc -Vgcc_ntox86_64 -Wall -o udp_gw udp_gw.c -lsocket || { echo "build failed: udp_gw"; exit 2; }

started=""
running=$(q "$LIST")
if [ -n "$running" ]; then
  echo "== Soundeet is already running on QNX; showing it without restarting anything:"
  echo "$running"
  scp -q -o BatchMode=yes sd_pub "$SOUNDEET_QNX:/tmp/" 2> >(grep -v '^\*\*' >&2) && q "chmod +x /tmp/sd_pub"
else
  echo "== deploy and start Soundeet on $SOUNDEET_QNX"
  scp -q -o BatchMode=yes $PROGS "$SOUNDEET_QNX:/tmp/" 2> >(grep -v '^\*\*' >&2) || { echo "copy failed"; exit 2; }
  scp -q -o BatchMode=yes "$ROOT/config/causes.conf" "$SOUNDEET_QNX:/tmp/soundeet_causes.conf" 2> >(grep -v '^\*\*' >&2) || { echo "copy of cause table failed"; exit 2; }
  # $! on QNX gives the pids we start, so we stop exactly those.
  started=$(q "cd /tmp && chmod +x $PROGS || exit 1
    nohup /tmp/supervisor < /dev/null > /tmp/sup.log 2>&1 & s=\$!;
    nohup /tmp/udp_gw < /dev/null > /tmp/gw.log 2>&1 & g=\$!; sleep 1; echo \$s \$g")
  [ -n "$started" ] || { echo "could not start Soundeet on QNX"; exit 2; }
  echo "started supervisor and udp_gw (pids $started); log: /tmp/sup.log on QNX"
fi

stop_qnx() {
  [ -z "$started" ] && return
  set -- $started
  echo "== stopping what this script started on QNX"
  # supervisor first so it cannot restart its children. Then the children it logged in
  # this run's sup.log, each only if that pid is still a Soundeet program; then udp_gw.
  q "kill $1 2>/dev/null; sleep 0.5; $LIST > /tmp/sd_list;
     for p in \$(grep -E 'started .* pid [0-9]+\$' /tmp/sup.log | sed 's/.* pid //'); do
       grep -q \"^\$p \" /tmp/sd_list && kill \$p 2>/dev/null; done;
     grep -q '^$2 ' /tmp/sd_list && kill $2 2>/dev/null; rm -f /tmp/sd_list; sleep 1; true"
  echo "still running on QNX (should be empty):"; q "$LIST"
}
trap 'kill $npid 2>/dev/null; wait $npid 2>/dev/null; stop_qnx; exit 0' INT TERM
node "$ROOT/dashboard/server.js" & npid=$!
wait $npid
stop_qnx
