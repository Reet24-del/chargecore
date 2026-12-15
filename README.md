# ChargeCore

ChargeCore demonstrates a simulated AC charging session using EVerest’s upstream ISO 15118-2 EXI and V2GTP codec. Separate EV and charging-station processes exchange encoded requests and replies. The QNX build uses Neutrino message passing. The host test uses a local POSIX socket pair.

The demo establishes a session, starts power delivery, reads a simulated meter twice, stops power delivery, and closes the session. It also checks that the station rejects a meter request before charging starts and rejects an unknown session ID. A successful run reports 64 simulated Wh.

This is a porting demo for one EVerest component. It exercises selected ISO 15118-2 messages in a scripted session and uses simulated energy readings throughout.

## Build and run on macOS or Linux

You'll need Git, CMake 3.22 or later, and a C/C++ compiler.

```sh
./scripts/fetch-everest.sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/chargecore
```

The fetch script checks out the [pinned EVerest revision](https://github.com/EVerest/EVerest/tree/7d0b4870fa98284f7ea6bff6113a37f35df4501b/lib/everest/cbv2g). If you already have that checkout, pass `-DEVEREST_SOURCE_DIR=/path/to/everest` during configuration.

## Where QNX 8.0 is used

| What | Where |
| --- | --- |
| QNX transport between the EV and station processes | `src/ipc.c`, the `#ifdef __QNXNTO__` branch |
| Station channel and receive loop | `ipc_run()` calls `ChannelCreate()`, `serve()` calls `MsgReceive()`, `MsgReply()` and `MsgError()` |
| EV side of the channel | the forked child calls `ConnectAttach(..., _NTO_SIDE_CHANNEL, 0)`, then `ipc_exchange()` calls `MsgSend()` for each ISO 15118-2 request |
| Sender check | `serve()` reads `struct _msg_info` and rejects any sender whose `pid` is not the EV child with `EPERM` |
| QNX build | `cmake/qnx-aarch64.cmake` and `cmake/qnx-x86_64.cmake` (QNX `qcc`/`q++`), `_QNX_SOURCE` in `CMakeLists.txt` |
| QNX system image | `scripts/qnx-image.sh` (`mkqnximage`) and the startup snippet `qnx/post_start.custom` |
| Proof on the target | the first output line reads `Transport: QNX Neutrino MsgSend / MsgReceive / MsgReply` only in the QNX build |

Each EV request is one synchronous `MsgSend()`: the EV process stays reply-blocked until the station has decoded the EXI request, updated its state machine and replied. That gives the strict request/response pairing ISO 15118-2 expects without any extra locking or queues.

## Cross-compile for QNX SDP 8.0

| | |
| --- | --- |
| QNX version | QNX Software Development Platform 8.0 (QNX OS 8.0) |
| Toolchain | QNX `qcc` / `q++` (GCC 12.2), targets `gcc_ntox86_64` or `gcc_ntoaarch64le`, CMake 3.22 or later |
| Target | QNX 8.0 x86_64 QEMU virtual machine built with `mkqnximage` |

Run these commands in a Linux development environment with an activated QNX SDP 8.0 installation. On Apple Silicon, QNX's [docker-mac](https://gitlab.com/qnx/projects/docker-mac) x86-64 build container works.

```sh
. "$HOME/qnx800/qnxsdp-env.sh"
./scripts/fetch-everest.sh
cmake -S . -B build-qnx-x86_64 -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.cmake
cmake --build build-qnx-x86_64 --parallel
```

For AArch64, use `cmake/qnx-aarch64.cmake`. It builds cleanly with the base SDP, but booting an AArch64 QEMU image also needs the `startup-qemu-virt` board file, which the base SDP 8.0 install does not include.

## Run in a QNX 8.0 QEMU guest

Two scripts reproduce the guest run. The first needs the QNX SDP; the second needs only QEMU.

```sh
. "$HOME/qnx800/qnxsdp-env.sh"
./scripts/qnx-image.sh x86_64   # cross-compile, then build .qnx-vm-x86_64 with mkqnximage
./scripts/qnx-boot.sh           # boot it in qemu-system-x86_64 and check the result
```

`qnx-image.sh` adds the binary to the image filesystem as `/proc/boot/chargecore` (`local/snippets/ifs_files.custom`) and installs [`qnx/post_start.custom`](qnx/post_start.custom), which runs it at the end of QNX startup. `qnx-boot.sh` starts QEMU with the same arguments as `mkqnximage`'s `runimage`, but with no network card, because `runimage`'s bridge networking needs host setup that macOS does not have. It captures the serial console in `.qnx-vm-x86_64/guest-console.txt` and exits with status 0 only if the guest prints `PASS`. If QEMU isn't installed on the host, run it in a container:

```sh
docker build -t chargecore-qemu -f qnx/Dockerfile.qemu qnx
docker run --rm -v "$PWD":"$PWD" -w "$PWD" chargecore-qemu scripts/qnx-boot.sh
```

The station process needs the QNX `PROCMGR_AID_PUBLIC_CHANNEL` ability so the EV process can attach to its Neutrino channel; `root` has it in the default image. The station accepts requests only from the EV child process it started.

## Verified on QNX 8.0

On 14 December 2026, ChargeCore was built with QNX SDP 8.0 and run in a QNX 8.0 x86_64 QEMU guest (QEMU 6.2, booted from an Apple Silicon Mac through Docker). The full serial console, from BIOS to the end of the run, is in [`qnx/guest-run-qemu-x86_64.txt`](qnx/guest-run-qemu-x86_64.txt). The ChargeCore part:

```text
=== ChargeCore guest run: begin ===
QNX chargecore 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
user: uid=0(root) gid=0(root) groups=0(root)
ChargeCore | Transport: QNX Neutrino MsgSend / MsgReceive / MsgReply
EVerest cbv2g | ISO 15118-2 message subset | Simulated AC charging
SessionSetup            EXI/V2GTP 29 bytes out, 36 bytes back
ChargingStatus          EXI/V2GTP 21 bytes out, 40 bytes back
  Rejected metering before power delivery
PowerDelivery (start)   EXI/V2GTP 24 bytes out, 25 bytes back
ChargingStatus          EXI/V2GTP 21 bytes out, 40 bytes back
  Rejected an unknown session ID
ChargingStatus          EXI/V2GTP 21 bytes out, 58 bytes back
  Simulated meter: 32 Wh
ChargingStatus          EXI/V2GTP 21 bytes out, 58 bytes back
  Simulated meter: 64 Wh
PowerDelivery (stop)    EXI/V2GTP 24 bytes out, 25 bytes back
SessionStop             EXI/V2GTP 22 bytes out, 22 bytes back
PASS: session closed; delivered 64 Wh (simulated)
ChargeCore exit code: 0
=== ChargeCore guest run: end ===
```

The `uname -a` line comes from the QNX kernel, and the `Transport` line is only compiled into the QNX build.
## Codelab

[Build a request/response protocol on QNX 8.0 message passing in 30 minutes](docs/codelab-qnx-message-passing.md) walks through `src/ipc.c` step by step: `ChannelCreate()`, `ConnectAttach()`, `MsgSend()`, `MsgReceive()`/`MsgReply()`, the `_msg_info` sender check and `MsgError()`. It ends with a small service of your own, [`examples/counter.c`](examples/counter.c), on the same transport.

## Upstream and license

ChargeCore is a new repository written for the QNX Global Hackathon (November 2026). It is not a fork: the upstream code is fetched at a pinned revision by `scripts/fetch-everest.sh` and built unmodified.

Upstream project: https://github.com/EVerest/EVerest

[EVerest cbv2g](https://github.com/EVerest/EVerest/tree/7d0b4870fa98284f7ea6bff6113a37f35df4501b/lib/everest/cbv2g) provides the EXI encoder, decoder, and V2GTP framing. ChargeCore source is under the Apache License 2.0.
