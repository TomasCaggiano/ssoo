#ifndef PROTOCOLIO_H
#define PROTOCOLIO_H

#include <stdint.h>

typedef enum {
    MODULO_KERNELSCHEDULER = 1,
    MODULO_CPU = 2,
    MODULO_MEMORIASTICK = 3,
    MODULO_SWAP = 4,
    MODULO_IO = 5
} modulos;

typedef enum {
    IO_STDIN = 10,
    IO_STDOUT = 11,
    IO_SLEEP = 12
} operaciones_io;

#endif