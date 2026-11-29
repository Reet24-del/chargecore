#ifndef CHARGECORE_IPC_H
#define CHARGECORE_IPC_H

#include <stdint.h>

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

#endif
