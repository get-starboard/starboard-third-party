#!/usr/bin/env bash
# Spike: run a shell command in the Pixel's rootfs with the Venus path's environment.
# Usage: guest-run.sh '<command>'   (SERIAL overrides the device)
set -euo pipefail
SERIAL=${SERIAL:?set SERIAL to the phone}
PKG=org.force9.starboard
A() { adb -s "$SERIAL" "$@"; }
NLIB=$(A shell pm path $PKG | tr -d '\r' | sed 's|^package:||;s|/base.apk$|/lib/arm64|')
CMD="$1"
# The command goes through a file: three levels of shell quoting otherwise.
printf '%s\n' \
    'export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin' \
    'export HOME=/tmp XDG_RUNTIME_DIR=/tmp' \
    'export LD_LIBRARY_PATH=/opt/sb-mesa/lib' \
    'export __EGL_VENDOR_LIBRARY_DIRS=/opt/sb-mesa/share/glvnd/egl_vendor.d' \
    'export VK_DRIVER_FILES=/opt/sb-mesa/share/vulkan/icd.d/virtio_icd.aarch64.json' \
    'export VTEST_SOCKET_NAME=/tmp/sb/venus.sock' \
    'export GALLIUM_DRIVER=zink MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless' \
    "${EXTRA_ENV:-}" \
    "$CMD" > /tmp/claude-guest-cmd.sh
A push /tmp/claude-guest-cmd.sh /data/local/tmp/venus-cmd.sh > /dev/null
rm -f /tmp/claude-guest-cmd.sh
A shell "run-as $PKG sh -c '
    FILES=\$(pwd)/files; ROOTFS=\$FILES/rootfs; IPC=\$FILES/ipc
    cp /data/local/tmp/venus-cmd.sh \$IPC/venus-cmd.sh
    export PROOT_LOADER=$NLIB/libproot_loader.so PROOT_TMP_DIR=\$IPC
    $NLIB/libproot.so --rootfs=\$ROOTFS --bind=$NLIB:/opt/sb --bind=\$IPC:/tmp/sb \
        --bind=/proc:/proc --bind=/dev:/dev --bind=/sys:/sys --cwd=/tmp \
        /bin/sh /tmp/sb/venus-cmd.sh
'"
