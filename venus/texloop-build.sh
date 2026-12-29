#!/usr/bin/env bash
# Spike: build texloop and put it in the app's ipc folder (/tmp/sb/texloop in the guest).
set -euo pipefail
cd ~/scratch/venus-spike/probe
docker run --rm -u "$(id -u)" -v "$PWD":/w:Z -w /w --platform linux/arm64 starboard-build-deps:bookworm aarch64-linux-gnu-gcc -O2 -Wall -o texloop texloop.c -lEGL -lGL
adb -s "$SERIAL" push texloop /data/local/tmp/texloop >/dev/null
adb -s "$SERIAL" shell "run-as org.force9.starboard sh -c 'cp /data/local/tmp/texloop files/ipc/texloop; chmod 700 files/ipc/texloop'"
