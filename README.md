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

## Cross-compile for QNX SDP 8.0

Run these commands in a Linux development environment with an activated QNX SDP 8.0 installation and the AArch64 target components. On Apple Silicon, the Linux x86-64 build environment can run in Docker.

```sh
. "$HOME/qnx800/qnxsdp-env.sh"
./scripts/fetch-everest.sh
cmake -S . -B build-qnx -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-aarch64.cmake
cmake --build build-qnx --parallel
```

Build an ARM64 QEMU image with `mkqnximage --type=qemu --arch=aarch64le --hostname=chargecore --build` from an empty directory. Boot the QNX guest, copy `build-qnx/chargecore` into it, and run the executable from the guest shell.

The station process needs the QNX `PROCMGR_AID_PUBLIC_CHANNEL` ability so the EV process can attach to its Neutrino channel. The station accepts requests only from the EV child process it started.

Look for `QNX Neutrino MsgSend / MsgReceive / MsgReply` in the first line and `PASS: session closed; delivered 64 Wh (simulated)` at the end. Guest verification is pending.

## Upstream and license

[EVerest cbv2g](https://github.com/EVerest/EVerest/tree/7d0b4870fa98284f7ea6bff6113a37f35df4501b/lib/everest/cbv2g) provides the EXI encoder, decoder, and V2GTP framing. ChargeCore source is under the Apache License 2.0.
