#ifndef CODIO_H
#define CODIO_H

typedef enum {
    IO_STDIN,
    IO_STDOUT,
    IO_SLEEP
} tipo_io;

void iniciar_io(int socket_kernel, tipo_io tipo);

#endif