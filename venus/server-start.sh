#!/usr/bin/env bash
# Spike: (re)start the Venus vtest server in the app sandbox, logging to files/ipc/venus.log.
set -euo pipefail
SERIAL=${SERIAL:?set SERIAL to the phone}
PKG=org.force9.starboard
NLIB=$(adb -s $SERIAL shell pm path $PKG | tr -d '\r' | sed 's|^package:||;s|/base.apk$|/lib/arm64|')
# SERVER_DIR=files/ipc/<dir> runs a server pushed there instead of the APK's.
[ -n "${SERVER_DIR:-}" ] && NLIB=/data/data/$PKG/$SERVER_DIR
adb -s $SERIAL shell "run-as $PKG sh -c '
    cd files/ipc
    for p in \$(ps -A -o PID,NAME | grep -E \"libvenus_(vtest|render)\" | awk \"{print \\\$1}\"); do kill \$p; done
    sleep 0.5; rm -f venus.sock
    LD_LIBRARY_PATH=$NLIB RENDER_SERVER_EXEC_PATH=$NLIB/libvenus_render_server.so TMPDIR=\$PWD \
        VIRGL_LOG_LEVEL=${LOG_LEVEL:-debug} ${SERVER_ENV:-} \
        nohup $NLIB/libvenus_vtest.so --venus --no-virgl --no-fork --socket-path \$PWD/venus.sock \
        < /dev/null > venus.log 2>&1 &
    sleep 1; ls venus.sock && ps -A -o PID,NAME | grep -i venus
'"
