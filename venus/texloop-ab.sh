#!/usr/bin/env bash
# Spike: alternate settings, one launch at a time. Stops everything at the first timeout or GPU stall.
# Usage: texloop-ab.sh <pairs> <log> 'ENV=..' 'ENV=..' ...
set -uo pipefail
S=${SERIAL:?set SERIAL to the phone}; pairs=$1 log=$2; shift 2; cd ~/scratch/venus-spike; : > "$log"
stop() {
    echo "STOP: $1" | tee -a "$log"
    timeout 20 adb -s $S shell "run-as org.force9.starboard sh -c 'for p in \$(ps -A -o PID,ARGS | grep -E \"texloop|libvenus_(vtest|render)\" | grep -v grep | awk \"{print \\\$1}\"); do kill -9 \$p; done'"
    exit 3
}
for i in $(seq 1 "$pairs"); do for cfg in "$@"; do
    t=$(adb -s $S shell "date '+%m-%d %H:%M:%S.000'" | tr -d '\r')
    echo "CFG [$cfg]" >> "$log"
    timeout 40 bash guest-run.sh "env $cfg /tmp/sb/texloop 2 60 12" 2>&1 | grep -E 'RESULT|BAD|Alarm|failed' >> "$log"
    tail -1 "$log" | grep -q RESULT || stop "no result"
    n=$(timeout 10 adb -s $S logcat -d -T "$t" 2>/dev/null | grep -v adbd | grep -cE "fence [0-9]+ didn|ANR in")
    [ "${n:-0}" -eq 0 ] || stop "GPU stall or ANR ($n lines)"
    sleep 1
done; done
echo DONE >> "$log"
