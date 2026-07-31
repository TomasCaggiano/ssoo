#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <commons/log.h>

void atender_stdin(int socket_kernel, t_log* logger) {

    int pid;
    int cantidad;

    recv(socket_kernel, &pid,      sizeof(int), MSG_WAITALL);
    recv(socket_kernel, &cantidad, sizeof(int), MSG_WAITALL);

    log_info(logger, "## PID: %d - Inicio de IO", pid);

    log_info(logger, "## PID: %d - Ingrese %d caracteres:", pid, cantidad);

    char* buffer = malloc(cantidad);
    char entrada[1024];

    if (fgets(entrada, sizeof(entrada), stdin) == NULL) {
        entrada[0] = '\0';   // evita leer memoria sin inicializar si stdin no tiene datos
    }
    entrada[strcspn(entrada, "\n")] = '\0';

    int longitud = strlen(entrada);

    if(longitud >= cantidad) {
        memcpy(buffer, entrada, cantidad);
    } else {
        memcpy(buffer, entrada, longitud);
        memset(buffer + longitud, '\0', cantidad - longitud);
    }

    log_info(logger, "## PID: %d - Fin de IO", pid);

    int ok = 1;
    send(socket_kernel, &pid, sizeof(int), 0);
    send(socket_kernel, &ok,  sizeof(int), 0);
    send(socket_kernel, buffer, cantidad, 0);
    free(buffer);
}