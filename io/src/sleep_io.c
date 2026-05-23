#include <unistd.h>
#include <sys/socket.h>

void atender_sleep(int socket_kernel) {

    int pid;
    int milisegundos;

    recv(
        socket_kernel,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        socket_kernel,
        &milisegundos,
        sizeof(int),
        MSG_WAITALL
    );

    usleep(milisegundos * 1000);

    int ok = 1;

    send(socket_kernel, &pid, sizeof(int), 0);

    send(socket_kernel, &ok, sizeof(int), 0);
}