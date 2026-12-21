# generated9

> This is not wrong, this is **opinionated**.


This is a fork of [9front](https://9front.org/) where I do invest my about-to-expire LLMs usage quotas.

I only accept LLM-generated code, as long as it makes sense.

## Divergences

I try to stay compatible and up to date with upstream.
Meanwhile, this is where we differ now:

- [Diskless QEMU boot](boot/README.md), with the writable checkout served as
  the guest's root filesystem over 9P. Adapted from
  [Russ Cox's Plan 9 tree](https://github.com/rsc/plan9).
- The QEMU root mount supports 32 KiB transfers. On a Linux host,
  `TCP_QUICKACK` cut the time for an 8 KiB write to u9fs from 41 ms to
  60 µs in [`9pbench`](boot/README.md#measure-9p).
- Each CPU keeps one small I/O buffer for reuse. On x86, the scheduler
  wakes idle CPUs for wired processes. In
  [`smpbench wake`](boot/README.md#measure-smp), a one-byte pipe round trip
  between two QEMU/KVM vCPUs went from 10 ms to 9 µs.
- [cowfs](sys/man/4/cowfs), a temporary copy-on-write view of a directory.
- [Multicore vmx](sys/src/cmd/vmx/README), with xAPIC/x2APIC, improved TSC and
  scheduling, VirGL graphics, VirtIO audio and 9P file sharing. Tested with
  [Void Linux, Xfce and Firefox](boot/VOID.md) running inside generated9.
- [vm9](sys/man/1/vmx) boots a disposable generated9 guest from a writable
  view of the host tree over [VirtIO 9P](sys/man/3/virtio9p).
- [Native accelerated 3D](boot/GPU.md): a VirtIO GPU driver with a file
  interface, `libgpu` for VirGL, and TinyGL for a classic OpenGL subset.
  Currently targets QEMU; includes the Utah teapot and `glgears` demos.
- Native [raylib](sys/src/libraylib/README) and
  [raygui](sys/src/libraygui/README), using rio, libdraw and `/dev/audio`,
  plus a [3D model and animation viewer](sys/src/cmd/modelview/README).
- Native [Neverball and Neverputt](sys/src/games/neverball/README), plus
  [Arkanoid, Asteroids and Missile Commander](sys/src/games/raygames/README)
  on raylib. Built with the Plan 9 C toolchain.
- [beat](sys/man/1/beat), a four-voice drum sequencer with a rio grid, text
  patterns and OPL3 playback.
- [Orbit 9](sys/src/games/pinball/README), an original native pinball game
  with fixed-step physics, missions and synthesized sound.
- [QuickJS](sys/src/cmd/quickjs/README.Plan9) for JavaScript and
  [Eigenmath](sys/src/cmd/eigenmath/README.Plan9) for symbolic mathematics,
  both built with the Plan 9 toolchain. [rayjs](sys/src/cmd/rayjs/README)
  connects QuickJS to native raylib; Gemrun is a 3D game written in JavaScript.
- An optional [Go bootstrap and gojq workflow](boot/README.md#go-and-gojq),
  using upstream's existing Plan 9 support without changes to Go or gojq.
- Native [SQLite](sys/src/libsqlite3/README), with a Plan 9 VFS and SQL command.
  Mutable databases require lifetime exclusive-use files and wstat sync barriers;
  tested on ramfs and gefs, not the checkout's u9fs.
- Fixes for amd64 compiler NaN comparisons and register spills, HDA playback
  underruns, alongside graphics batching and reduced display copying.

## Getting started

```sh
git clone --branch gen https://github.com/paolomarrone/generated9.git
cd generated9
./boot/getbin
./boot/qemu              # serial console; quit with Ctrl-a x
./boot/qemu -vga         # graphical rio desktop
./boot/test              # native build and shared filesystem smoke test
```

`getbin` installs the stock 9front kernel. For the new drivers and scheduler
changes, [build and boot the generated9 kernel](boot/README.md#build-and-boot).

See [CREDITS.md](CREDITS.md) for exact source revisions and attribution, and
[LICENSE](LICENSE) for the license of our additions and the locations of the
original component licenses. Original copyright and license notices are retained.
