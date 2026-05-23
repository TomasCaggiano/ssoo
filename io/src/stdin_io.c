#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

void atender_stdin(int socket_kernel) {

    int pid;
    int cantidad;

    recv(
        socket_kernel,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        socket_kernel,
        &cantidad,
        sizeof(int),
        MSG_WAITALL
    );

    char* buffer = malloc(cantidad);

    char entrada[1024];

    printf(
        "[STDIN] PID %d - Ingrese texto: ",
        pid
    );

    fgets(
        entrada,
        sizeof(entrada),
        stdin
    );

    entrada[strcspn(entrada, "\n")] = '\0';

    int longitud = strlen(entrada);

    if(longitud >= cantidad) {

        memcpy(
            buffer,
            entrada,
            cantidad
        );

    } else {

        memcpy(
            buffer,
            entrada,
            longitud
        );

        memset(
            buffer + longitud,
            '\0',
            cantidad - longitud
        );
    }

    int ok = 1;

    send(
        socket_kernel,
        &pid,
        sizeof(int),
        0
    );

    send(
        socket_kernel,
        &ok,
        sizeof(int),
        0
    );

    free(buffer);
}