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
| Proof on the target | the first output line reads `Transport: QNX Neutrino MsgSend / MsgReceive / MsgReply` only in the QNX build |

Each EV request is one synchronous `MsgSend()`: the EV process stays reply-blocked until the station has decoded the EXI request, updated its state machine and replied. That gives the strict request/response pairing ISO 15118-2 expects without any extra locking or queues.

## Cross-compile for QNX SDP 8.0

| | |
| --- | --- |
| QNX version | QNX Software Development Platform 8.0 (QNX OS 8.0) |
| Toolchain | QNX `qcc` / `q++` (GCC), targets `gcc_ntoaarch64le` or `gcc_ntox86_64`, CMake 3.22 or later |
| Target | QEMU virtual machine built with `mkqnximage` (aarch64le or x86_64) |

Run these commands in a Linux development environment with an activated QNX SDP 8.0 installation and the matching target components. On Apple Silicon, the Linux x86-64 build environment can run in Docker.

```sh
. "$HOME/qnx800/qnxsdp-env.sh"
./scripts/fetch-everest.sh
cmake -S . -B build-qnx -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-aarch64.cmake
cmake --build build-qnx --parallel
```

For an x86-64 guest, use `-DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.cmake` instead.

## Run in a QNX 8.0 QEMU guest

```sh
mkdir -p .qnx-vm && cd .qnx-vm
mkqnximage --type=qemu --arch=aarch64le --hostname=chargecore --run=-h
ip=$(mkqnximage --getip)
scp ../build-qnx/chargecore root@"$ip":/data/
ssh root@"$ip" /data/chargecore
```

Use `--arch=x86_64` for an x86-64 guest. The default `mkqnximage` image has the password `root` for `root`; it is meant for local testing only. Stop the guest with `mkqnximage --stop`.

The station process needs the QNX `PROCMGR_AID_PUBLIC_CHANNEL` ability so the EV process can attach to its Neutrino channel; `root` has it in the default image. The station accepts requests only from the EV child process it started.

Look for `QNX Neutrino MsgSend / MsgReceive / MsgReply` in the first line and `PASS: session closed; delivered 64 Wh (simulated)` at the end. Guest verification is pending.

## Upstream and license

ChargeCore is a new repository written for the QNX Global Hackathon (November 2026). It is not a fork: the upstream code is fetched at a pinned revision by `scripts/fetch-everest.sh` and built unmodified.

Upstream project: https://github.com/EVerest/EVerest

[EVerest cbv2g](https://github.com/EVerest/EVerest/tree/7d0b4870fa98284f7ea6bff6113a37f35df4501b/lib/everest/cbv2g) provides the EXI encoder, decoder, and V2GTP framing. ChargeCore source is under the Apache License 2.0.
