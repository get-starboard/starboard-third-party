# Venus server (spike)

Backup of the working files for the Venus video path. Nothing here ships or runs in CI.

The server is virglrenderer at `b8fcefb946ad26f0c74e2b2b5ff27f2a0925b4de` plus `patches/`:

- `0001-venus-empty-submit-fence.patch`: PowerVR signals the fence of a submit with no
  batches at once, so memory was reused while the GPU still read it. Sends one empty batch.
- `0002-vtest-opaque-dmabuf-checked.patch`: passes an opaque fd on as a dma-buf when it is one.

`build-host.sh <tree>` builds it for Android, in an image made from `Dockerfile.venus`.
`server-start.sh` starts it on the phone; `SERVER_DIR=files/ipc/<dir>` runs a pushed copy
instead of the app's. `probes/texloop.c` (guest) and `probes/emptyfence.c` (host driver)
reproduce the fence bug.

The scripts expect to run from `~/scratch/venus-spike`, with `SERIAL` set to the phone.
