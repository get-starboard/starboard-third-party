# mesa

Starboard's build of [Mesa](https://mesa3d.org) for every video path: the virgl
driver, Zink, Turnip (Mesa's Vulkan driver for Adreno) on the KGSL kernel
driver, Venus (a Vulkan driver that passes calls to a server in the app), PanVK
(a Vulkan driver for Mali), and llvmpipe, the CPU renderer. It installs to `/opt/sb-mesa` in
Starboard's rootfs. LLVM 19 is linked statically into `libgallium`, so it
can't clash with the rootfs's own LLVM.

This is a build of Mesa's release tarball, not a fork. The few patches it needs
are in `patches/`, applied in name order. Each says what it's for.

PanVK is the exception. Mesa's own can't use the kernel driver Android phones have
for Mali (Arm's kbase, `/dev/mali0`), so `panvk.sh` builds it from a second Mesa
commit with the patches of
[zenithblue's port](https://github.com/zenithblue-oss/panvk-kbase-android), all
pinned in `deps.env`, then Starboard's own in `panvk-patches/`. Only that driver and its ICD file come from there; Zink runs on
it as it does on Turnip. It is experimental, and not Vulkan conformant.

## What the tarball holds

Everything Starboard puts at `/opt/sb-mesa`:

- **From Mesa:** `libgallium`, `libEGL_mesa`, `libvulkan_freedreno` (Turnip),
  `libvulkan_virtio` (Venus), `libvulkan_panfrost` (PanVK), their GLVND and Vulkan ICD files, and `share/drirc.d`.
- **From Debian's packages**, pinned in `debs.sha256`: GLVND, the Vulkan loader,
  and the `eglinfo` and `es2_info` tools. GLVND's libraries also have their
  unversioned names, such as `libGL.so`.
- **About the build:** `licenses/`, `SOURCE.txt`, `BUILD-PACKAGES.txt`,
  `VERSION`, and `DRIVERS`: the gallium drivers built, space-separated, which the
  launcher reads to tell a build with llvmpipe.

## Building

`build.sh` runs as root inside `BUILD_IMAGE` from `deps.env`, on arm64:

```
. mesa/deps.env
docker run --rm -v "$PWD:/repo:ro" -v "$PWD/out:/out" "$BUILD_IMAGE" bash /repo/mesa/build.sh /out
```

It installs the build tools, downloads Mesa's tarball and checks its SHA-256,
builds with the options in `build.sh`, and fails if any library needs a newer
glibc than `GLIBC_LIMIT` (the rootfs's) or links LLVM dynamically. It writes
`mesa-<version>-aarch64.tar.xz`, `SHA256SUMS` and the build logs to `out`. On
an x86 machine Docker emulates arm64, which is slow. CI uses an arm64 runner.

## Releases

Tags are `mesa-<mesa version>-sb<n>`. The `mesa` workflow builds every change.
A tag also publishes the tarball and `SHA256SUMS` on its release.

## Moving to a new Mesa

Update `MESA_VERSION`, `MESA_URL` and `MESA_SHA256` in `deps.env` (the SHA-256
is in Mesa's release notes), set `VENUS_PROTOCOL_*` to what its
`subprojects/venus-protocol.wrap` names, and move `APT_SNAPSHOT` to a recent date if newer
build tools are needed. The packages in `debs.sha256` come from that snapshot
too, so their paths must exist in it. Push, let CI pass, test on a device, then tag
`mesa-<version>-sb1`. The build fails on a patch that no longer applies exactly.

PanVK moves on its own: set `PANVK_PATCHES_COMMIT` to a release tag's commit,
`PANVK_MESA_COMMIT` to the base its `patches/mesa-27/README.md` names, and
`PANVK_PATCH_COUNT` to the number of numbered patches there. Drop any patch in
`panvk-patches/` that the new tag already has.

The build tools come from the Debian snapshot in `APT_SNAPSHOT`, not the live
archive, so rebuilding a tag later gives the same tarball. `BUILD-PACKAGES.txt`
in the tarball lists their versions.

## Licence

Mesa is mostly MIT, with some files under other permissive licences; see
https://docs.mesa3d.org/license.html. LLVM is Apache-2.0 with LLVM exceptions.
From Debian: GLVND is MIT-style, with some BSD and Apache-2.0 parts, the Vulkan
loader is Apache-2.0, and the two tools, from mesa-demos, are MIT-style. The texts
are in the tarball's `licenses/`.

PanVK and zenithblue's patches to it are MIT. Arm's kernel interface headers among
them are GPL-2.0 with the Linux syscall note, which lets a program that uses them
have its own licence. `licenses/panvk-notices.txt` has the copyright lines. The rest of
zenithblue's repository, such as its launcher app, has other licences and isn't used.
