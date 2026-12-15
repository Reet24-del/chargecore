/*
 * Codelab exercise: a minimal request/response service on ChargeCore's IPC layer.
 * The client sends numbers; the server replies with the running total. A zero-length
 * request ends the session. On QNX the transport is MsgSend/MsgReceive/MsgReply
 * (src/ipc.c, #ifdef __QNXNTO__); on macOS/Linux it is the POSIX socket pair.
 *
 * Build on the host:
 *   cc -std=c11 -D_POSIX_C_SOURCE=200809L -Isrc examples/counter.c src/ipc.c -o counter
 */
#include "ipc.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct total {
    int64_t sum;
};

static void put_i64(struct frame *frame, int64_t value)
{
    frame->length = sizeof(value);
    memcpy(frame->data, &value, sizeof(value));
}

static int get_i64(const struct frame *frame, int64_t *value)
{
    if (frame->length != sizeof(*value)) {
        return -1;
    }
    memcpy(value, frame->data, sizeof(*value));
    return 0;
}

/* Server side: called once per request. Return 0 to keep serving, 1 to finish after
 * this reply, or -1 to reject the request (the QNX build answers it with MsgError). */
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

/* Client side: runs in the forked child. Each ipc_exchange() blocks until the reply arrives. */
static int client(int connection)
{
    const int64_t values[] = { 5, 10, 27 };
    struct frame request;
    struct frame response;
    int64_t sum = 0;

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        put_i64(&request, values[i]);
        if (ipc_exchange(connection, &request, &response) != 0 || get_i64(&response, &sum) != 0) {
            return -1;
        }
        printf("sent %lld, running total %lld\n", (long long)values[i], (long long)sum);
    }
    request.length = 0;
    if (ipc_exchange(connection, &request, &response) != 0 || get_i64(&response, &sum) != 0) {
        return -1;
    }
    printf("final total %lld\n", (long long)sum);
    return sum == 42 ? 0 : -1;
}

int main(void)
{
    struct total total = { 0 };
    /* Line-buffer stdout: ipc_run() ends the client child with _exit(), which skips stdio flushing. */
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("counter | Transport: %s\n", ipc_name());
    if (ipc_run(&total, server, client) != 0) {
        printf("FAIL\n");
        return 1;
    }
    printf("PASS: server total %lld\n", (long long)total.sum);
    return 0;
}
