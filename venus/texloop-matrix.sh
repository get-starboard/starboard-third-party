#!/usr/bin/env bash
# Spike: run texloop N times per setting, interleaved. Usage: texloop-matrix.sh <n> <log> 'ENV=.. ENV=..' ...
set -uo pipefail
n=$1 log=$2; shift 2
{
echo 'i=0; while [ $i -lt '"$n"' ]; do'
for cfg in "$@"; do echo "echo \"CFG [$cfg]\"; env $cfg /tmp/sb/texloop 2 120 20 | grep -vE '^renderer: zink'"; done
echo 'i=$((i+1)); done'
} > ~/scratch/venus-spike/matrix-cmd.sh
bash ~/scratch/venus-spike/guest-run.sh "$(cat ~/scratch/venus-spike/matrix-cmd.sh)" > "$log" 2>&1
