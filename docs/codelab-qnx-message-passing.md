# Build a Request/Response Protocol on QNX 8.0 Message Passing in 30 Minutes

Many embedded protocols are strict request/response: one side asks, the other answers, one message at a time, in order. ISO 15118-2, the protocol an electric car and a charger speak, is one of them. On most systems you would build that on sockets, add a queue, and add locking so replies can't get out of step.

QNX Neutrino gives you the pairing directly. A client calls `MsgSend()` and stays **reply-blocked** in the kernel until the server has called `MsgReceive()`, done its work and called `MsgReply()`. There is no queue to manage and no reply that can arrive out of order.

In this codelab you'll learn that pattern from ChargeCore, which runs a simulated ISO 15118-2 charging session between two QNX processes using EVerest's upstream EXI codec. Then you'll write a small service of your own on the same code.

**What you'll learn**

- Create a channel with `ChannelCreate()` and attach to it with `ConnectAttach()`
- Send fixed-size messages with `MsgSend()` and serve them with `MsgReceive()` / `MsgReply()`
- Check who sent a message with `struct _msg_info`, and refuse requests with `MsgError()`
- Keep the protocol logic separate from the transport, so the same code also runs on macOS or Linux
- Cross-compile for QNX 8.0 and run in a QEMU guest built with `mkqnximage`

**What you'll need**

- A C compiler on macOS or Linux (steps 1–6)
- For steps 7–8: QNX SDP 8.0 on a Linux x86-64 host (on Apple Silicon, QNX's [docker-mac](https://gitlab.com/qnx/projects/docker-mac) build container), plus `qemu-system-x86_64` or Docker

All the QNX code in this codelab is ChargeCore's `src/ipc.c`, which ran in a QNX 8.0 x86_64 QEMU guest on 14 December 2026. The full serial console of that run is in [`qnx/guest-run-qemu-x86_64.txt`](../qnx/guest-run-qemu-x86_64.txt).

---

## 1. The shape of the code (3 min)

```sh
git clone https://github.com/Reet24-del/chargecore.git
cd chargecore
```

ChargeCore splits the work into two layers:

| File | Job |
| --- | --- |
| `src/ipc.h` | The transport interface: a fixed-size `struct frame`, `ipc_exchange()` for the client, `ipc_run()` to start both sides |
| `src/ipc.c` | The transport. The `#ifdef __QNXNTO__` branch uses Neutrino message passing; the other branch uses a POSIX socket pair for host testing |
| `src/demo.c` | The protocol: the EV (client) and the charging station (server), using EVerest's ISO 15118-2 codec. It never calls a QNX function directly |

The interface is three functions and one struct:

```c
enum { FRAME_CAPACITY = 512 };

struct frame {
    uint32_t length;
    uint8_t data[FRAME_CAPACITY];
};

typedef int (*vehicle_demo)(int connection);
typedef int (*station_demo)(void *context, struct frame *request, struct frame *response);

const char *ipc_name(void);
int ipc_exchange(int connection, const struct frame *request, struct frame *response);
int ipc_run(void *context, station_demo station, vehicle_demo vehicle);
```

The server is a callback, `station_demo`, called once per request. It returns `0` to keep serving, a positive value to stop after this reply, or `-1` to reject the request. The client is a function, `vehicle_demo`, that runs in its own process and calls `ipc_exchange()` once per request.

Messages are fixed-size: every request and every reply is one whole `struct frame` (516 bytes). That keeps the transport trivial. The `length` field says how much of `data` is used. ChargeCore's ISO 15118-2 messages are 21 to 58 bytes.

## 2. The server creates a channel (3 min)

A QNX *channel* is where a server receives messages. `ipc_run()` creates one, then forks the client process (`src/ipc.c`, lines 126–142, host branch abbreviated):

```c
#ifdef __QNXNTO__
    const pid_t station_pid = getpid();
    const int channel = ChannelCreate(0);
    if (channel == -1) {
        perror("ChannelCreate");
        return -1;
    }
#else
    /* host test: socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) */
#endif

    const pid_t pid = fork();
```

The server keeps its own process ID (`station_pid`) because the client needs three things to reach the channel: the node (`0`, this machine), the server's process ID, and the channel ID. A forked child inherits both numbers as ordinary variables. No name service is needed for this parent/child pair.

> **Permission note.** On QNX 8.0 a process needs the `PROCMGR_AID_PUBLIC_CHANNEL` ability for other processes to attach to its channel. `root` has it in the default `mkqnximage` image, which is how ChargeCore runs. A service running as another user would need that ability granted in its security policy.

## 3. The client attaches (3 min)

In the child, `ConnectAttach()` turns (node, pid, channel) into a *connection ID* that `MsgSend()` can use (lines 143–159, QNX branch shown):

```c
    if (pid == 0) {
        alarm(10);
        const int connection = ConnectAttach(0, station_pid, channel, _NTO_SIDE_CHANNEL, 0);
        if (connection == -1) {
            perror("ConnectAttach");
            _exit(EXIT_FAILURE);
        }
        const int result = vehicle(connection);
        ConnectDetach(connection);
        _exit(result == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
    }
```

Two details matter:

- **`_NTO_SIDE_CHANNEL`** puts the connection ID outside the range used for file descriptors, so it can't collide with `stdout` or any file the client opens.
- **`alarm(10)`** is a watchdog. If the server ever stops replying, the client is killed after 10 seconds instead of staying reply-blocked forever.

## 4. Send: one call, one reply (3 min)

The client's whole transport is one function (lines 19–26):

```c
int ipc_exchange(int connection, const struct frame *request, struct frame *response)
{
    if (MsgSend(connection, request, sizeof(*request), response, sizeof(*response)) == -1) {
        perror("MsgSend");
        return -1;
    }
    return 0;
}
```

`MsgSend()` copies the request to the server, blocks the client until the server replies, and writes the reply straight into `response`. While it waits, the client is **REPLY-blocked**: it isn't polling and isn't using CPU. That is what gives a request/response protocol its strict pairing for free. The client cannot send a second request before the first is answered.

If the server answers with `MsgError()` instead of `MsgReply()`, `MsgSend()` returns `-1` and `errno` holds the server's error code.

## 5. Receive, check, reply (6 min)

The server loop is `serve()` (lines 28–65). Read it in four parts.

**Receive.** `MsgReceive()` blocks until a message arrives and fills in `struct _msg_info` with facts the kernel knows about the sender:

```c
        struct _msg_info info;
        const rcvid_t received = MsgReceive(channel, &request, sizeof(request), &info);
        if (received == -1) {
            perror("MsgReceive");
            return -1;
        }
        if (received == 0) {
            continue;
        }
```

The return value is a *receive ID* (`rcvid`), the handle you reply to. A value of `0` means a *pulse*, a small non-blocking notification that needs no reply, so the loop skips it.

**Check who's calling.** The kernel, not the client, fills in `info.pid`. So the server can trust it:

```c
        if (info.pid != vehicle_pid) {
            MsgError(received, EPERM);
            continue;
        }
```

Any other process that finds the channel gets `EPERM` from its `MsgSend()`, and the server keeps serving the real client.

**Check the size.** `info.msglen` is how much was received and `info.srcmsglen` is how much the sender sent. Both must be one whole frame:

```c
        if (info.msglen != (int)sizeof(request) || info.srcmsglen != (int)sizeof(request)) {
            MsgError(received, EINVAL);
            return -1;
        }
```

**Run the protocol and reply.** The transport hands the frame to the protocol callback and sends back whatever it produced:

```c
        const int result = station(context, &request, &response);
        if (result < 0) {
            MsgError(received, EPROTO);
            return -1;
        }
        if (MsgReply(received, 0, &response, sizeof(response)) == -1) {
            perror("MsgReply");
            return -1;
        }
        if (result > 0) {
            return 0;
        }
```

`MsgReply()` unblocks the client and its `MsgSend()` returns with the reply. A protocol error becomes `EPROTO` on the client's side.

Notice what's *not* here: no queue, no mutex, no condition variable. The kernel's send-receive-reply rendezvous does the synchronization.

## 6. Write your own service (6 min)

Now use the same transport for something new. [`examples/counter.c`](../examples/counter.c) is a running-total service: the client sends numbers, the server replies with the total so far, and an empty request ends the session. It doesn't include a single QNX header. It only uses `ipc.h`.

The server callback:

```c
static int server(void *context, struct frame *request, struct frame *response)
{
    struct total *total = context;
    if (request->length == 0) {
        put_i64(response, total->sum);
        return 1;
    }
    int64_t value;
    if (get_i64(request, &value) != 0) {
        return -1;
    }
    total->sum += value;
    put_i64(response, total->sum);
    return 0;
}
```

Returning `1` on the empty request tells `serve()` to stop after this reply. Returning `-1` for a malformed request makes the QNX build answer it with `MsgError(EPROTO)`.

The client sends three numbers, then the empty request:

```c
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        put_i64(&request, values[i]);
        if (ipc_exchange(connection, &request, &response) != 0 || get_i64(&response, &sum) != 0) {
            return -1;
        }
        printf("sent %lld, running total %lld\n", (long long)values[i], (long long)sum);
    }
```

Build and run it on macOS or Linux, where `ipc.c` uses its socket-pair branch:

```sh
cc -std=c11 -D_POSIX_C_SOURCE=200809L -Isrc examples/counter.c src/ipc.c -o counter
./counter
```

Expected output:

```text
counter | Transport: POSIX socketpair (host test)
sent 5, running total 5
sent 10, running total 15
sent 27, running total 42
final total 42
PASS: server total 42
```

> **Gotcha: missing output from the client.** `ipc_run()` ends the client process with `_exit()`, which does not flush `stdio` buffers. When `stdout` is a pipe or a file it is fully buffered, so the client's `printf` lines can vanish. `counter.c` and ChargeCore's `demo.c` both call `setvbuf(stdout, NULL, _IOLBF, 0)` at the top of `main()` to avoid this.

**Try it:** change a reply to include the request count as well as the total, or make the server reject negative numbers by returning `-1`, and see what the client gets back.

## 7. Cross-compile for QNX 8.0 (4 min)

ChargeCore ships CMake toolchain files for QNX's `qcc`. From a shell where QNX SDP 8.0 is activated:

```sh
. "$HOME/qnx800/qnxsdp-env.sh"
./scripts/fetch-everest.sh
cmake -S . -B build-qnx-x86_64 -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.cmake
cmake --build build-qnx-x86_64 --parallel
```

`cmake/qnx-x86_64.cmake` sets `CMAKE_SYSTEM_NAME` to `QNX` and selects `qcc` with the `gcc_ntox86_64` target. `CMakeLists.txt` adds `_QNX_SOURCE` for the QNX build, and `qcc` defines `__QNXNTO__`, which selects the message-passing branch of `ipc.c`.

To build your counter for QNX by hand, the same flags apply:

```sh
qcc -Vgcc_ntox86_64 -std=c11 -D_POSIX_C_SOURCE=200809L -D_QNX_SOURCE -Isrc examples/counter.c src/ipc.c -o counter-qnx
```

> The ChargeCore build above is the one verified on QNX 8.0. The `counter-qnx` command uses the same transport code and flags, but this repository's recorded QNX run covers ChargeCore, not the counter.

## 8. Run it in a QNX 8.0 guest (2 min)

Two scripts build a QEMU image with `mkqnximage` and boot it:

```sh
./scripts/qnx-image.sh x86_64   # cross-compiles, then builds .qnx-vm-x86_64 with ChargeCore in the image
./scripts/qnx-boot.sh           # boots it in qemu-system-x86_64 and checks the serial console for PASS
```

Without QEMU on the host, run the boot step in a container:

```sh
docker build -t chargecore-qemu -f qnx/Dockerfile.qemu qnx
docker run --rm -v "$PWD":"$PWD" -w "$PWD" chargecore-qemu scripts/qnx-boot.sh
```

`qnx-image.sh` puts the binary in the image filesystem as `/proc/boot/chargecore` and installs `qnx/post_start.custom`, which runs it at the end of QNX startup. From the verified run:

```text
QNX chargecore 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
user: uid=0(root) gid=0(root) groups=0(root)
ChargeCore | Transport: QNX Neutrino MsgSend / MsgReceive / MsgReply
EVerest cbv2g | ISO 15118-2 message subset | Simulated AC charging
SessionSetup            EXI/V2GTP 29 bytes out, 36 bytes back
ChargingStatus          EXI/V2GTP 21 bytes out, 40 bytes back
  Rejected metering before power delivery
...
PASS: session closed; delivered 64 Wh (simulated)
```

The first line comes from the QNX kernel, and the `Transport` line is only compiled into the QNX build: that's how you know the message-passing branch ran. Every `EXI/V2GTP` line is one `MsgSend()` / `MsgReceive()` / `MsgReply()` round trip.

To put your counter in the image instead, change the binary named in `.qnx-vm-x86_64/local/snippets/ifs_files.custom` and the command in `qnx/post_start.custom`. (Not part of the recorded run.)

## Where to go next

- **Name the channel.** A parent/child pair can share IDs through `fork()`. Unrelated processes usually find a server by name, with `name_attach()` on the server and `name_open()` on the client.
- **Avoid the copy.** For large messages, `MsgSendv()` and `MsgReplyv()` take I/O vectors, so you can send a header and a payload without packing them into one buffer.
- **Be a file.** If clients should use `open()`, `read()` and `devctl()`, wrap the same receive loop in a resource manager with `resmgr_attach()`.
- **Mind priorities.** A server receiving from clients at different priorities inherits the priority of the client it is serving, which prevents priority inversion. Worth reading about before you build a real-time service.

The full ChargeCore project, including the EVerest ISO 15118-2 protocol layer in `src/demo.c`, is at https://github.com/Reet24-del/chargecore.
