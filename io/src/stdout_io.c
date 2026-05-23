#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>

void atender_stdout(int socket_kernel) {

    int pid;
    int size;

    recv(
        socket_kernel,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        socket_kernel,
        &size,
        sizeof(int),
        MSG_WAITALL
    );

    char* buffer = malloc(size + 1);

    recv(
        socket_kernel,
        buffer,
        size,
        MSG_WAITALL
    );

    buffer[size] = '\0';

    printf("[STDOUT]: %s\n", buffer);

    int ok = 1;

    send(socket_kernel, &pid, sizeof(int), 0);

    send(socket_kernel, &ok, sizeof(int), 0);

    free(buffer);
}