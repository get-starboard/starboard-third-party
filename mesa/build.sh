#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds Mesa for /opt/sb-mesa: virgl, Zink, llvmpipe, Turnip on KGSL, Venus, and
# PanVK on kbase (panvk.sh). Runs as root inside BUILD_IMAGE (arm64). Writes the install tarball
# and SHA256SUMS to <out-dir>.
# Usage: mesa/build.sh <out-dir>
set -euo pipefail
[[ $# -eq 1 ]] || { echo "usage: $0 <out-dir>" >&2; exit 1; }
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(mkdir -p "$1" && cd "$1" && pwd)
. "$HERE/deps.env"
[[ "$(uname -m)" == aarch64 ]] || { echo "run inside $BUILD_IMAGE on arm64" >&2; exit 1; }

# CI passes the release version from the tag; anything else is marked -dev.
SB_VERSION=${SB_VERSION:-$MESA_VERSION-sb-dev}
[[ "${SB_VERSION%-sb*}" == "$MESA_VERSION" ]] \
    || { echo "version $SB_VERSION doesn't match MESA_VERSION $MESA_VERSION" >&2; exit 1; }

export DEBIAN_FRONTEND=noninteractive
rm -f /etc/apt/sources.list.d/debian.sources
echo "deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/$APT_SNAPSHOT trixie main" \
    > /etc/apt/sources.list
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    build-essential meson ninja-build pkg-config python3-mako python3-yaml python3-packaging \
    bison flex glslang-tools libexpat1-dev zlib1g-dev libzstd-dev libdrm-dev libglvnd-dev \
    libelf-dev ca-certificates curl git xz-utils binutils \
    llvm-19-dev libpolly-19-dev libffi-dev libxml2-dev libz3-dev > /dev/null

# A fixed source path, and a fixed hash seed for Mesa's Python code generators, keep
# the build reproducible.
export PYTHONHASHSEED=0
SRC=/build/mesa-$MESA_VERSION
PREFIX=/opt/sb-mesa
STAGE=/build/stage
rm -rf /build && mkdir -p /build "$STAGE"
# git has no --retry of its own. panvk.sh uses this too.
git_fetch() {
    local dir=$1 try; shift
    for try in 1 2 3 4; do
        git -C "$dir" fetch -q --depth 1 "$@" && return
        [[ $try -eq 4 ]] || sleep $((try * 15))
    done
    return 1
}
export -f git_fetch
bash "$HERE/panvk.sh" "$STAGE" "$PREFIX" "$OUT"
curl -fsSL --retry 3 -o /build/mesa.tar.xz "$MESA_URL"
echo "$MESA_SHA256  /build/mesa.tar.xz" | sha256sum -c --quiet -
tar -C /build -xJf /build/mesa.tar.xz
for p in "$HERE"/patches/*.patch; do patch -d "$SRC" -p1 --quiet --fuzz=0 < "$p"; done
VENUS_PROTOCOL=$SRC/subprojects/venus-protocol-$VENUS_PROTOCOL_VERSION
git init -q "$VENUS_PROTOCOL"
git_fetch "$VENUS_PROTOCOL" "$VENUS_PROTOCOL_REPO" "$VENUS_PROTOCOL_COMMIT"
git -C "$VENUS_PROTOCOL" -c advice.detachedHead=false checkout -q FETCH_HEAD

# softpipe gives SDL's offscreen driver the EGL device it looks for. llvmpipe is the CPU
# path; LLVM is linked into libgallium so it can't clash with the rootfs's own LLVM.
GALLIUM_DRIVERS=virgl,zink,softpipe,llvmpipe
# msm keeps libdrm, which Mesa drops for Turnip on KGSL alone, though virgl's DRM winsys
# needs it. The commas are meson's list syntax.
# shellcheck disable=SC2054
MESON_OPTS=(
    "--prefix=$PREFIX" --libdir=lib --buildtype=release -Db_ndebug=true --wrap-mode=nodownload
    "-Dgallium-drivers=$GALLIUM_DRIVERS" -Dvulkan-drivers=freedreno,virtio -Dfreedreno-kmds=kgsl,msm
    -Dplatforms= -Degl=enabled -Dglx=disabled -Dglvnd=enabled -Dgbm=disabled
    -Dgles1=enabled -Dgles2=enabled -Dllvm=enabled -Dshared-llvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled
    -Dgallium-va=disabled -Dgallium-rusticl=false -Dvideo-codecs= -Dbuild-tests=false
    -Dtools= -Dvulkan-layers=
)
# Logs go to <out-dir>, and a failure prints the end of its log.
step() { local log=$OUT/$1.log; shift; "$@" > "$log" 2>&1 || { tail -40 "$log" >&2; exit 1; }; }
step meson meson setup /build/out "$SRC" "${MESON_OPTS[@]}"
step ninja ninja -C /build/out
DESTDIR=$STAGE step install ninja -C /build/out install
T=$STAGE$PREFIX

# Runtime files only.
rm -rf "$T/include" "$T/lib/pkgconfig"
find "$T/lib" -maxdepth 1 -name '*.so' -type l -delete
strip --strip-unneeded "$T"/lib/*.so*

# GLVND, the Vulkan loader and two test tools, from the pinned Debian packages.
DEBS=/build/debs
mkdir -p "$DEBS/root" "$T/bin" "$T/licenses"
while read -r sha path; do
    deb=$DEBS/$(basename "$path")
    curl -fsSL --retry 3 -o "$deb" "https://snapshot.debian.org/archive/debian/$APT_SNAPSHOT/$path"
    echo "$sha  $deb" | sha256sum -c --quiet -
    dpkg-deb -x "$deb" "$DEBS/root"
done < "$HERE/debs.sha256"
DEB_LIB=$DEBS/root/usr/lib/aarch64-linux-gnu
for lib in libGL.so.1 libGLX.so.0 libGLdispatch.so.0 libEGL.so.1 libGLESv1_CM.so.1 libGLESv2.so.2 libvulkan.so.1; do
    cp -L "$DEB_LIB/$lib" "$T/lib/$lib"
done
# For games that dlopen the unversioned names, which the rootfs lacks or points elsewhere.
for link in libGL.so.1 libEGL.so.1 libGLESv1_CM.so.1 libGLESv2.so.2; do
    ln -s "$link" "$T/lib/${link%.*}"
done
for tool in eglinfo es2_info; do
    cp -L "$DEBS/root/usr/bin/$tool.aarch64-linux-gnu" "$T/bin/$tool"
done
cp "$DEBS/root/usr/share/doc/libgles1/copyright" "$T/licenses/glvnd-copyright"
cp "$DEBS/root/usr/share/doc/libvulkan1/copyright" "$T/licenses/vulkan-loader-copyright"
cp "$DEBS/root/usr/share/doc/mesa-utils-bin/copyright" "$T/licenses/mesa-utils-copyright"

# Nothing may need a newer glibc than the rootfs has.
for f in "$T"/lib/*.so* "$T"/bin/*; do
    v=$(objdump -T "$f" | { grep -o 'GLIBC_[0-9.]*' || true; } | sed 's/GLIBC_//' | sort -V | tail -1)
    [[ -z "$v" || "$(printf '%s\n%s\n' "$v" "$GLIBC_LIMIT" | sort -V | tail -1)" == "$GLIBC_LIMIT" ]] \
        || { echo "$f needs GLIBC_$v, above $GLIBC_LIMIT" >&2; exit 1; }
    if readelf -d "$f" | grep -q 'NEEDED.*libLLVM'; then echo "$f links LLVM dynamically" >&2; exit 1; fi
done

cp "$SRC/docs/license.rst" "$T/licenses/mesa-license.rst"
# The full texts the other files refer to.
cp "$SRC/licenses/MIT" "$SRC/licenses/Apache-2.0" "$T/licenses/"
cp /usr/share/doc/llvm-19-dev/copyright "$T/licenses/llvm-copyright"
echo "$SB_VERSION" > "$T/VERSION"
# The launcher reads this to tell whether the CPU path (llvmpipe) is in this build.
echo "${GALLIUM_DRIVERS//,/ }" > "$T/DRIVERS"
{
    echo "Mesa $MESA_VERSION, built for Starboard as $SB_VERSION"
    echo "source: $MESA_URL"
    echo "sha256: $MESA_SHA256"
    echo "venus-protocol: $VENUS_PROTOCOL_REPO $VENUS_PROTOCOL_COMMIT"
    echo "PanVK: $PANVK_MESA_REPO $PANVK_MESA_COMMIT"
    echo "PanVK patches: $PANVK_PATCHES_REPO $PANVK_PATCHES_COMMIT patches/mesa-27"
    echo "Starboard's PanVK patches: $(cd "$HERE/panvk-patches" && echo *.patch)"
    echo "patches: $(cd "$HERE/patches" && echo *.patch)"
    echo "image: $BUILD_IMAGE"
    echo "apt snapshot: $APT_SNAPSHOT (packages in BUILD-PACKAGES.txt)"
    echo "compiler: $(cc --version | head -1)"
    echo "meson: $(meson --version)"
    echo "options: ${MESON_OPTS[*]}"
    echo "Debian packages: $(sed 's|.*/||; s|_arm64.deb$||' "$HERE/debs.sha256" | paste -sd' ')"
    echo "build script: https://github.com/get-starboard/starboard-third-party/tree/mesa-$SB_VERSION/mesa"
} > "$T/SOURCE.txt"
dpkg-query -W -f='${Package} ${Version}\n' > "$T/BUILD-PACKAGES.txt"

NAME=mesa-$SB_VERSION-aarch64.tar.xz
tar -C "$STAGE" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --mode='u=rwX,go=rX' \
    -cf - "${PREFIX#/}" | xz -9 -T1 > "$OUT/$NAME"
(cd "$OUT" && sha256sum "$NAME" > SHA256SUMS)
echo "mesa $SB_VERSION"
tar -tJvf "$OUT/$NAME" | awk '{print $3, $6}'
cat "$OUT/SHA256SUMS"
