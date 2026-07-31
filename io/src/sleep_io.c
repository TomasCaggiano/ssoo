#include <unistd.h>
#include <sys/socket.h>
#include <commons/log.h>

void atender_sleep(int socket_kernel, t_log* logger) {

    int pid;
    int milisegundos;

    recv(socket_kernel, &pid,          sizeof(int), MSG_WAITALL);
    recv(socket_kernel, &milisegundos, sizeof(int), MSG_WAITALL);

    log_info(logger, "## PID: %d - Inicio de IO", pid);

    log_info(logger, "## PID: %d - Haciendo sleep por %d milisegundos.", pid, milisegundos);

    usleep(milisegundos * 1000);

    log_info(logger, "## PID: %d - Fin de IO", pid);

    int ok = 1;
    send(socket_kernel, &pid, sizeof(int), 0);
    send(socket_kernel, &ok,  sizeof(int), 0);
}