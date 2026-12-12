#!/bin/bash
# Soundeet blackout scenario: scans 6 engine-room points over UDP
QNX=${QNX:-192.168.122.10}
declare -A v=([10]=20 [11]=20 [12]=20 [13]=20 [14]=20 [15]=20)
scan() { for ((k=0;k<$1;k++)); do for s in 10 11 12 13 14 15; do echo "$s ${v[$s]}" > /dev/udp/$QNX/5005; done; sleep 0.5; done; }
say() { echo "[$(date +%T)] $*"; }
say "normal running"; scan 4
say "BLACKOUT: main bus voltage lost (10)"; v[10]=90; scan 1
say "consequences: LO press 11, JCW temp 12, FO press 13, steering 14"; v[11]=85; v[12]=80; v[13]=88; v[14]=95; scan 6
say "bilge level high (15), not caused by the blackout"; v[15]=75; scan 6
say "power restored"; v[10]=20; scan 2
say "plant recovering"; v[11]=20; v[12]=20; v[13]=20; v[14]=20; scan 6
say "bilge pumped out"; v[15]=20; scan 2
say "scenario done"
