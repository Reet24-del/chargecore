#include "ipc.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __QNXNTO__
#include <sys/neutrino.h>

const char *ipc_name(void)
{
    return "QNX Neutrino MsgSend / MsgReceive / MsgReply";
}

int ipc_exchange(int connection, const struct frame *request, struct frame *response)
{
    if (MsgSend(connection, request, sizeof(*request), response, sizeof(*response)) == -1) {
        perror("MsgSend");
        return -1;
    }
    return 0;
}

static int serve(int channel, pid_t vehicle_pid, void *context, station_demo station)
{
    struct frame request;
    struct frame response;

    for (;;) {
        struct _msg_info info;
        const rcvid_t received = MsgReceive(channel, &request, sizeof(request), &info);
        if (received == -1) {
            perror("MsgReceive");
            return -1;
        }
        if (received == 0) {
            continue;
        }
        if (info.pid != vehicle_pid) {
            MsgError(received, EPERM);
            continue;
        }
        if (info.msglen != (int)sizeof(request) || info.srcmsglen != (int)sizeof(request)) {
            MsgError(received, EINVAL);
            return -1;
        }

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
    }
}

#else
#include <sys/socket.h>

const char *ipc_name(void)
{
    return "POSIX socketpair (host test)";
}

static int transfer(int connection, void *read_buffer, const void *write_buffer, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t amount;
        if (read_buffer != NULL) {
            amount = read(connection, (unsigned char *)read_buffer + done, size - done);
        } else {
            amount = write(connection, (const unsigned char *)write_buffer + done, size - done);
        }
        if (amount == -1 && errno == EINTR) {
            continue;
        }
        if (amount <= 0) {
            return -1;
        }
        done += (size_t)amount;
    }
    return 0;
}

int ipc_exchange(int connection, const struct frame *request, struct frame *response)
{
    if (transfer(connection, NULL, request, sizeof(*request)) != 0) {
        return -1;
    }
    return transfer(connection, response, NULL, sizeof(*response));
}

static int serve(int connection, void *context, station_demo station)
{
    struct frame request;
    struct frame response;

    for (;;) {
        if (transfer(connection, &request, NULL, sizeof(request)) != 0) {
            return -1;
        }
        const int result = station(context, &request, &response);
        if (result < 0 || transfer(connection, NULL, &response, sizeof(response)) != 0) {
            return -1;
        }
        if (result > 0) {
            return 0;
        }
    }
}
#endif

int ipc_run(void *context, station_demo station, vehicle_demo vehicle)
{
#ifdef __QNXNTO__
    const pid_t station_pid = getpid();
    const int channel = ChannelCreate(0);
    if (channel == -1) {
        perror("ChannelCreate");
        return -1;
    }
#else
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == -1) {
        perror("socketpair");
        return -1;
    }
    signal(SIGPIPE, SIG_IGN);
#endif

    const pid_t pid = fork();
    if (pid == 0) {
        alarm(10);
#ifdef __QNXNTO__
        const int connection = ConnectAttach(0, station_pid, channel, _NTO_SIDE_CHANNEL, 0);
        if (connection == -1) {
            perror("ConnectAttach");
            _exit(EXIT_FAILURE);
        }
        const int result = vehicle(connection);
        ConnectDetach(connection);
#else
        close(sockets[0]);
        const int result = vehicle(sockets[1]);
        close(sockets[1]);
#endif
        _exit(result == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
    }

    int result = -1;
    if (pid == -1) {
        perror("fork");
    }
#ifdef __QNXNTO__
    if (pid > 0) {
        result = serve(channel, pid, context, station);
    }
    ChannelDestroy(channel);
#else
    close(sockets[1]);
    if (pid > 0) {
        result = serve(sockets[0], context, station);
    }
    close(sockets[0]);
#endif

    if (pid < 0) {
        return -1;
    }
    int status;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited == -1 && errno == EINTR);
    return waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? result : -1;
}
