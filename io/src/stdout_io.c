#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <commons/log.h>

void atender_stdout(int socket_kernel, t_log* logger) {

    int pid;
    int size;

    recv(socket_kernel, &pid,  sizeof(int), MSG_WAITALL);
    recv(socket_kernel, &size, sizeof(int), MSG_WAITALL);

    log_info(logger, "## PID: %d - Inicio de IO", pid);

    char* buffer = malloc(size + 1);
    recv(socket_kernel, buffer, size, MSG_WAITALL);
    buffer[size] = '\0';

    log_info(logger, "## PID: %d - %s", pid, buffer);

    log_info(logger, "## PID: %d - Fin de IO", pid); 

    int ok = 1;
    send(socket_kernel, &pid, sizeof(int), 0);
    send(socket_kernel, &ok,  sizeof(int), 0);

    free(buffer);
}