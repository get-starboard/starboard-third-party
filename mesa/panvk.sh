#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds PanVK for Arm's Android kernel driver (kbase, /dev/mali0) from its own Mesa commit and
# zenithblue's patches, and installs the driver and its ICD file under <stage>/<prefix>.
# build.sh runs it. Usage: mesa/panvk.sh <stage> <prefix> <log-dir>
set -euo pipefail
[[ $# -eq 3 ]] || { echo "usage: $0 <stage> <prefix> <log-dir>" >&2; exit 1; }
HERE=$(cd "$(dirname "$0")" && pwd)
STAGE=$1 PREFIX=$2 LOGS=$3
. "$HERE/deps.env"

apt-get install -y -qq --no-install-recommends \
    rustc bindgen clang-19 libclang-19-dev libclang-cpp19-dev libclc-19-dev \
    libllvmspirvlib-19-dev spirv-tools > /dev/null

step() { local log=$LOGS/panvk-$1.log; shift; "$@" > "$log" 2>&1 || { tail -40 "$log" >&2; exit 1; }; }

SRC=/build/panvk-mesa
git init -q "$SRC"
git -C "$SRC" fetch -q --depth 1 "$PANVK_MESA_REPO" "$PANVK_MESA_COMMIT"
git -C "$SRC" -c advice.detachedHead=false checkout -q FETCH_HEAD

# Only the patches: the rest of the repository is apps and gigabytes of test logs.
PATCHES=/build/panvk-kbase
git init -q "$PATCHES"
git -C "$PATCHES" sparse-checkout set --no-cone '/patches/mesa-27/0*.patch'
git -C "$PATCHES" fetch -q --depth 1 --filter=blob:none "$PANVK_PATCHES_REPO" "$PANVK_PATCHES_COMMIT"
git -C "$PATCHES" -c advice.detachedHead=false checkout -q FETCH_HEAD
applied=0
for p in "$PATCHES"/patches/mesa-27/0*.patch; do
    git -C "$SRC" apply "$p"
    applied=$((applied + 1))
done
[[ $applied -eq $PANVK_PATCH_COUNT ]] || { echo "applied $applied PanVK patches, not $PANVK_PATCH_COUNT" >&2; exit 1; }
# Starboard's own fixes, on top of zenithblue's.
for p in "$HERE"/panvk-patches/*.patch; do git -C "$SRC" apply "$p"; done
# What the driver reports as its git version: the commit the patches come from.
export MESA_GIT_SHA1_OVERRIDE=${PANVK_PATCHES_COMMIT:0:10}

# The crates Mesa's Valhall shader compiler needs, at the versions and hashes in its wraps.
CRATES=(bitflags-2-rs paste-1-rs rustc-hash-2-rs xml-rs syn-2-rs quote-1-rs proc-macro2-1-rs unicode-ident-1-rs)
(cd "$SRC" && step crates meson subprojects download "${CRATES[@]}")

# MIT asks for every copyright line, and Mesa's license.rst doesn't have this driver's.
LICENSES=$STAGE$PREFIX/licenses
mkdir -p "$LICENSES"
{
    echo "libvulkan_panfrost.so is Mesa commit $PANVK_MESA_COMMIT with the patches in patches/mesa-27 of"
    echo "$PANVK_PATCHES_REPO at commit $PANVK_PATCHES_COMMIT."
    echo "It is under the MIT license (see MIT). It also uses constants and structures from Arm's kernel"
    echo "interface headers, which are GPL-2.0 WITH Linux-syscall-note: the note lets programs use them"
    echo "under their own license. The Rust crates and standard library in it have their own files here."
    echo
    (cd "$SRC" && grep -rhiE 'copyright (\(c\)|©|[0-9]{4})' src/panfrost src/vulkan src/compiler src/util src/poly include/drm-uapi) \
        | sed -E 's|^[[:space:]/*#+]+||; s|[[:space:]]*\*/.*$||; s|[[:space:]]+$||' | LC_ALL=C sort -u
} > "$LICENSES/panvk-notices.txt"
for crate in bitflags paste rustc-hash xml; do
    cat "$SRC/subprojects/$crate"-[0-9]*/LICENSE* > "$LICENSES/rust-$crate-license"
done
cp /usr/share/doc/libstd-rust-dev/copyright "$LICENSES/rust-std-copyright"
cp /usr/share/doc/libclc-19-dev/copyright "$LICENSES/libclc-copyright"

# No window systems: Zink draws offscreen and the interposer reads the frame back.
step meson meson setup /build/panvk-out "$SRC" \
    "--prefix=$PREFIX" --libdir=lib --buildtype=release -Db_ndebug=true --wrap-mode=nodownload \
    -Dgallium-drivers= -Dvulkan-drivers=panfrost -Dpanfrost-kmds=kbase -Dplatforms= \
    -Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dllvm=enabled \
    -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false -Dglx=disabled -Dgbm=disabled \
    -Dlibunwind=disabled -Dvalgrind=disabled -Dbuild-tests=false -Dtools= -Dvulkan-layers= -Dvideo-codecs=
step ninja ninja -C /build/panvk-out
OUT=/build/panvk-stage
DESTDIR=$OUT step install ninja -C /build/panvk-out install

# Its other files would overwrite those of the main build, which is a different Mesa.
install -Dm755 -t "$STAGE$PREFIX/lib" "$OUT$PREFIX/lib/libvulkan_panfrost.so"
install -Dm644 -t "$STAGE$PREFIX/share/vulkan/icd.d" "$OUT$PREFIX"/share/vulkan/icd.d/panfrost_icd.aarch64.json
