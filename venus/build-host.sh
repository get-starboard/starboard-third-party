#!/usr/bin/env bash
# Spike: cross-compile a Venus-only virglrenderer for Android arm64.
# Usage: build-host.sh <tree dir name> (vr-main or vr-android)
set -euo pipefail
SPIKE="$(cd "$(dirname "$0")" && pwd)"
TREE="$1"
NDK="$HOME/Android/Sdk/ndk/30.0.16138531"
OUT="$SPIKE/out-$TREE"
mkdir -p "$OUT"

cat > "$SPIKE/android-arm64-29.cross" <<'EOF'
[constants]
ndk = '/opt/ndk'
toolchain = ndk / 'toolchains/llvm/prebuilt/linux-x86_64'
api = '29'
triple = 'aarch64-linux-android'

[binaries]
c = toolchain / 'bin' / triple + api + '-clang'
cpp = toolchain / 'bin' / triple + api + '-clang++'
ar = toolchain / 'bin/llvm-ar'
strip = toolchain / 'bin/llvm-strip'
pkg-config = '/usr/bin/pkg-config'

[built-in options]
c_args = ['-fPIC', '-DVIRGL_RENDERER_UNSTABLE_APIS=1']
c_link_args = ['-Wl,-z,max-page-size=16384']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF

docker run --rm \
    -v "$SPIKE:/spike" \
    -v "$NDK:/opt/ndk:ro" \
    -u "$(id -u):$(id -g)" \
    -e HOME=/tmp \
    starboard-venus-spike:bookworm \
    bash -euo pipefail -c "
        cd /spike/$TREE
        rm -rf build
        meson setup build \
            --cross-file=/spike/android-arm64-29.cross \
            --buildtype=release \
            --default-library=shared \
            -Dvrend=false \
            -Dvenus=true \
            -Drender-server-mode=process \
            -Drender-server-worker=process \
            -Dvulkan-dload=true \
            -Ddrm-renderers=[] \
            -Dtests=false \
            -Dfuzzer=false \
            -Dtracing=none \
            -Dvideo=false \
            -Dunstable-apis=true
        meson compile -C build
        file build/vtest/virgl_test_server build/server/virgl_render_server build/src/libvirglrenderer.so*
        cp build/vtest/virgl_test_server /spike/out-$TREE/libvenus_vtest.so
        cp build/server/virgl_render_server /spike/out-$TREE/libvenus_render_server.so
        cp \$(readlink -f build/src/libvirglrenderer.so) /spike/out-$TREE/libvirglrenderer.so
    "
ls -l "$OUT"
